#include "iron_sight.hpp"
#include "addressing.hpp"
#include "functions.hpp"
#include "iw4structs.hpp"
#include "weapon_lookup.hpp"

#include <array>
#include <cstring>

namespace iw4
{
    namespace
    {
        using namespace iron_sight;

        constexpr char ironSightName[] = "Intervention IRON Sight";
        constexpr std::uint32_t originalAcogZ = 0x40580060;
        constexpr std::uint32_t loweredAcogZ = 0x00580060;

        struct PatchState
        {
            std::uint32_t index = 0;
            weapon_complete_def_t* asset = nullptr;
            Model* model = nullptr;
            const std::uint16_t* originalTags = nullptr;
            std::uint16_t tags[hideTagCount]{};
            float* trans = nullptr;
            std::size_t zIndex = 0;
            const char* displayName = nullptr;
            bool committed = false;
        };

        // Unregistered common assets can survive a map transition. Keep their
        // restoration records and backing arrays until they appear again.
        std::array<PatchState, 32> patches{};

        bool bindingsMatch() noexcept
        {
            return signatureMatches(convertStringRva, convertStringSignature, sizeof(convertStringSignature))
                && signatureMatches(updateHideBitsRva, updateHideBitsSignature, sizeof(updateHideBitsSignature))
                && signatureMatches(registerWeaponRva, registerWeaponSignature, sizeof(registerWeaponSignature));
        }

        bool isCheytac(const char* name)
        {
            return name && strnlen_s(name, weapon::nameCapacity) < weapon::nameCapacity
                && std::strncmp(name, "cheytac_", 8) == 0;
        }

        Model* gunModel(const weapon_complete_def_t* asset)
        {
            auto** models = *reinterpret_cast<Model***>(
                static_cast<unsigned char*>(asset->weaponDef) + gunModelsOffset);
            return models ? models[0] : nullptr;
        }

        int findBone(const Model* model, const char* name, std::uint16_t& tag)
        {
            const auto pool = *iw4::ptr<std::uintptr_t>(scriptStringPoolRva);
            if (!pool || !model->boneNames || model->numBones > 192)
                return -1;

            for (unsigned int i = 0; i < model->numBones; ++i)
            {
                const auto id = model->boneNames[i];
                // SL_ConvertToString: pool + 12 * id + 4. IDs come from the
                // loaded model, so none of the serialized fastfile IDs are used.
                const auto* text = reinterpret_cast<const char*>(pool + 12 * id + 4);
                if (id && std::strncmp(text, name, std::strlen(name) + 1) == 0)
                {
                    tag = id;
                    return static_cast<int>(i);
                }
            }
            return -1;
        }

        unsigned char* weaponInfo(std::uint32_t index)
        {
            return iw4::ptr<unsigned char>(weaponInfoRva) + weaponInfoStride * index;
        }

        std::uint32_t registeredIndex(const PatchState& patch)
        {
            if (getWeaponCompleteDef(patch.index) == patch.asset)
                return patch.index;
            const auto last = *iw4::ptr<std::uint32_t>(weapon::lastRegisteredIndexRva);
            if (last < weapon::tableCapacity && signatureMatches(weapon::completeDefRva,
                weapon::completeDefSignature, sizeof(weapon::completeDefSignature)))
            {
                const auto* table = iw4::ptr<weapon_complete_def_t*>(weapon::completeDefTableRva);
                for (std::uint32_t i = 1; i <= last; ++i)
                    if (table[i] == patch.asset && getWeaponCompleteDef(i) == patch.asset)
                        return i;
            }
            return 0;
        }

        void restore(PatchState& patch, std::uint32_t index)
        {
            // The caller first proves this asset is present in the live table.
            // Restore each field only while its value is still ours; another
            // component may have replaced the hide tags or the cached caption.
            if (gunModel(patch.asset) == patch.model && patch.model->trans == patch.trans)
            {
                std::uint32_t bits;
                std::memcpy(&bits, patch.trans + patch.zIndex, sizeof(bits));
                if (bits == loweredAcogZ)
                    std::memcpy(patch.trans + patch.zIndex, &originalAcogZ, sizeof(bits));
            }
            if (patch.asset->hideTags == patch.tags)
                patch.asset->hideTags = patch.originalTags;
            auto** label = reinterpret_cast<const char**>(
                weaponInfo(index) + weaponInfoDisplayNameOffset);
            if (patch.displayName && *label == ironSightName)
                *label = patch.displayName;

            // No engine reference to this tag array remains after restoration.
            patch.asset = nullptr;
            patch.displayName = nullptr;
            patch.committed = false;
        }

        bool apply(PatchState& patch, weapon_complete_def_t* asset, std::uint32_t index)
        {
            Model* model = gunModel(asset);
            if (!model || !model->name || std::strncmp(model->name, "viewmodel_cheytac", sizeof("viewmodel_cheytac") - 1) != 0
                || !model->trans || !asset->hideTags)
                return false;

            std::uint16_t scopeTag = 0, acogTag = 0;
            if (findBone(model, "tag_cheytac_scope", scopeTag) < 0)
                return false;
            const int acogBone = findBone(model, "tag_acog_2", acogTag);
            if (acogBone < model->numRootBones)
                return false;
            const auto zIndex = 3 * (static_cast<std::size_t>(acogBone) - model->numRootBones) + 2;
            std::uint32_t zBits;
            std::memcpy(&zBits, model->trans + zIndex, sizeof(zBits));
            bool ownedTranslation = false;
            for (const auto& previous : patches)
                ownedTranslation |= previous.asset && previous.trans == model->trans
                    && previous.zIndex == zIndex;
            if (zBits != originalAcogZ && !(zBits == loweredAcogZ && ownedTranslation))
                return false;

            std::uint16_t tags[hideTagCount]{};
            std::size_t count = 0;
            bool hidesScope = false;
            while (count < hideTagCount && asset->hideTags[count])
            {
                tags[count] = asset->hideTags[count];
                hidesScope |= tags[count] == scopeTag;
                ++count;
            }
            if (count == hideTagCount || (!hidesScope && count + 1 >= hideTagCount))
                return false;
            if (!hidesScope)
                tags[count] = scopeTag;

            // All reads/validation finish before either asset write.
            patch.index = index;
            patch.asset = asset;
            patch.model = model;
            patch.originalTags = asset->hideTags;
            patch.trans = model->trans;
            patch.zIndex = zIndex;
            patch.displayName = nullptr;
            patch.committed = false;
            std::memcpy(patch.tags, tags, sizeof(tags));
            asset->hideTags = patch.tags;
            std::memcpy(model->trans + zIndex, &loweredAcogZ, sizeof(loweredAcogZ));
            patch.committed = true;
            return true;
        }
    }

    bool updateIronSightIntervention(bool enabled) noexcept
    {
        if (!baseReady())
            return false;
        __try
        {
            const auto index = enabled ? getViewmodelWeaponIndex() : 0;
            auto* asset = getWeaponCompleteDef(index);
            if (!asset || !isCheytac(asset->name) || !bindingsMatch())
                asset = nullptr;

            PatchState* active = nullptr;
            for (auto& patch : patches)
            {
                if (!patch.asset)
                    continue;
                const auto liveIndex = registeredIndex(patch);
                if (!liveIndex)
                    continue;
                if (patch.asset == asset && patch.committed && asset->hideTags == patch.tags
                    && gunModel(asset) == patch.model && patch.model->trans == patch.trans)
                {
                    patch.index = liveIndex;
                    active = &patch;
                }
                else
                {
                    restore(patch, liveIndex);
                }
            }
            if (!asset)
                return false;
            if (!active)
            {
                for (auto& patch : patches)
                {
                    if (!patch.asset)
                    {
                        if (!apply(patch, asset, index))
                            return false;
                        active = &patch;
                        break;
                    }
                }
                if (!active)
                    return false;
            }

            // Camo/attachment definitions share translation data. Restoring a
            // previous definition above may also have restored this model.
            std::uint32_t bits;
            std::memcpy(&bits, active->trans + active->zIndex, sizeof(bits));
            if (bits == originalAcogZ)
                std::memcpy(active->trans + active->zIndex, &loweredAcogZ, sizeof(bits));
            else if (bits != loweredAcogZ)
            {
                restore(*active, index);
                return false;
            }

            const bool acog = std::strstr(asset->name, "_acog_") != nullptr;
            // CG_RegisterWeapon caches the translated display name here. Keep
            // the localization asset and its shared string buffer intact.
            auto* info = weaponInfo(index);
            if (acog && *reinterpret_cast<std::uint32_t*>(info + weaponInfoRegisteredOffset))
            {
                auto** label = reinterpret_cast<const char**>(info + weaponInfoDisplayNameOffset);
                if (*label && *label != ironSightName)
                {
                    active->displayName = *label;
                    *label = ironSightName;
                }
            }
            return acog;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            // Retry restoration through the live table on the following frame.
            return false;
        }
    }
}
