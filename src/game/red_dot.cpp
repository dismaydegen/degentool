#include "red_dot.hpp"
#include "addressing.hpp"
#include "campaign_model.hpp"
#include "functions.hpp"
#include "iron_sight.hpp"
#include "iw4structs.hpp"
#include "weapon_lookup.hpp"

#include <cstring>
#include <iterator>

namespace iw4
{
    namespace
    {
        using iron_sight::Model;
        using namespace red_dot;

        constexpr char gunModelPrefix[] = "viewmodel_cheytac";

        // A sight borrowed from another weapon's base viewmodel. Every
        // attachment is part of that model; the sight is the surfaces skinned
        // only to sightTag and the bones below it.
        struct SightSource
        {
            const char* model;
            const char* copyName;
            const char* sightTag;
            // Child of sightTag that keeps its name so EMP can still hide it.
            // Null when the reticle is drawn on the sight bone itself.
            const char* reticleTag;
            // Intervention bone the copy's root is parented to, and the
            // Intervention parts it replaces (skinned only to these bones).
            const char* attachTag;
            const char* gunHideTags[2];
            // Red dots: the sight bone keeps the source's spacing from its own
            // tag_acog_2 in X and is moved in Z so the reticle's centre sits at
            // the ACOG reticle's height. reticleHeight is that centre above the
            // reticle bone (or the sight bone without one), from the vertex data.
            float reticleHeight;
            // Scopes: fixed sightTag translation relative to attachTag.
            bool fixedMount;
            float mount[3];
        };
        constexpr SightSource sources[] = {
            { "viewmodel_magpul_masada_dust", "viewmodel_cheytac_red_dot",
                "tag_red_dot", "tag_reticle_red_dot",
                "tag_acog_2", { "tag_acog_2", "tag_reticle_acog" }, 0.0f, false, {} },
            // TAR-21 MARS: its reticle bone sits on the scope bone, below the quad.
            { "viewmodel_tavor", "viewmodel_cheytac_tar21_sight",
                "tag_tavor_scope", "tag_reticle_tavor_scope",
                "tag_acog_2", { "tag_acog_2", "tag_reticle_acog" }, 1.6194f, false, {} },
            // ACR holographic (EOTech): the reticle quad is centred on its bone.
            { "viewmodel_magpul_masada_dust", "viewmodel_cheytac_holographic",
                "tag_eotech", "tag_eotech_reticle",
                "tag_acog_2", { "tag_acog_2", "tag_reticle_acog" }, 0.0f, false, {} },
            // F2000: no reticle bone; its lens is centred 0.1978 below the sight bone.
            { "viewmodel_f2000", "viewmodel_cheytac_f2000_red_dot",
                "tag_fn2000_scope", nullptr,
                "tag_acog_2", { "tag_acog_2", "tag_reticle_acog" }, -0.1978f, false, {} },
            // Scopes: rear end and optical axis on the Intervention scope's
            // eyepiece and axis (notes/red-dot-intervention.md).
            { "viewmodel_barrett", "viewmodel_cheytac_barrett_scope",
                "tag_m82_scope", nullptr,
                "tag_cheytac_scope", { "tag_cheytac_scope", nullptr }, 0.0f, true, { -3.6705f, -0.0295f, -2.7535f } },
            { "viewmodel_wa2000", "viewmodel_cheytac_wa2000_scope",
                "tag_wa2000_scope", nullptr,
                "tag_cheytac_scope", { "tag_cheytac_scope", nullptr }, 0.0f, true, { 0.0138f, 0.0f, -0.2152f } },
            { "viewmodel_m14_ebr", "viewmodel_cheytac_m21_ebr_scope",
                "tag_m14ebr_scope", nullptr,
                "tag_cheytac_scope", { "tag_cheytac_scope", nullptr }, 0.0f, true, { -4.4028f, 0.0f, -0.0678f } },
            // AUG HBAR Swarovski: surfaces 0 (body) and 5 (eyepiece lens) of
            // viewmodel_steyr_lmg10, both only on tag_steyr_scope.
            { "viewmodel_steyr_lmg", "viewmodel_cheytac_aug_scope",
                "tag_steyr_scope", nullptr,
                "tag_cheytac_scope", { "tag_cheytac_scope", nullptr }, 0.0f, true, { -0.6431f, 0.0f, -2.0655f } },
        };
        // sources[] holds the ACOG sights in enum order, then the scopes.
        constexpr std::size_t firstScopeSource = static_cast<std::size_t>(InterventionSight::f2000RedDot);
        static_assert(std::size(sources) == firstScopeSource + static_cast<std::size_t>(InterventionScope::augHbar));

        // Private copy of a source model header. Only the name, bone names and
        // translations are replaced; geometry stays shared with the asset.
        // Each sight has its own copy, so switching never rewrites a model
        // that a live DObj may still reference with different contents.
        struct Copy
        {
            alignas(16) unsigned char header[xmodelSize];
            std::uint16_t boneNames[maxModelBones];
            float trans[3 * maxModelBones];
            bool keep[maxModelBones];
            bool valid = false;
            const SightSource* source = nullptr;
        };
        Copy copies[std::size(sources)];

        InterventionSight acogSight = InterventionSight::none;
        InterventionScope nativeScope = InterventionScope::none;

        const char* boneText(std::uint16_t id)
        {
            const auto pool = *iw4::ptr<std::uintptr_t>(iron_sight::scriptStringPoolRva);
            // SL_ConvertToString: pool + 12 * id + 4.
            return pool && id ? reinterpret_cast<const char*>(pool + 12 * id + 4) : nullptr;
        }

        int findBone(const Model* model, const char* name)
        {
            if (!model->boneNames || model->numBones > maxModelBones)
                return -1;
            for (int i = 0; i < model->numBones; ++i)
            {
                const char* text = boneText(model->boneNames[i]);
                if (text && std::strncmp(text, name, std::strlen(name) + 1) == 0)
                    return i;
            }
            return -1;
        }

        int parentBone(const Model* model, int bone)
        {
            // parentList stores (bone - parent) for each non-root bone.
            return bone >= model->numRootBones
                ? bone - model->parents[bone - model->numRootBones] : -1;
        }

        const float* boneTrans(const Model* model, int bone)
        {
            return model->trans + 3 * (static_cast<std::size_t>(bone) - model->numRootBones);
        }

        bool isGunModel(const Model* model)
        {
            return model && model->name && model->boneNames && model->parents && model->trans
                && std::strncmp(model->name, gunModelPrefix, sizeof(gunModelPrefix) - 1) == 0;
        }

        bool isCheytac(const char* name)
        {
            return name && strnlen_s(name, weapon::nameCapacity) < weapon::nameCapacity
                && std::strncmp(name, "cheytac_", 8) == 0;
        }

        // The sight replacing this weapon's optic, if any. ACOG variants take
        // a red dot; variants that keep the native scope (not ACOG or thermal)
        // can take another sniper's scope.
        const SightSource* sightFor(const char* weaponName)
        {
            if (!isCheytac(weaponName))
                return nullptr;
            if (std::strstr(weaponName, "_acog"))
                return acogSight == InterventionSight::none ? nullptr
                    : &sources[static_cast<std::size_t>(acogSight) - 1];
            if (std::strstr(weaponName, "_thermal") || nativeScope == InterventionScope::none)
                return nullptr;
            return &sources[firstScopeSource + static_cast<std::size_t>(nativeScope) - 1];
        }

        const SightSource* sightForCurrentWeapon()
        {
            const auto* asset = getWeaponCompleteDef(getViewmodelWeaponIndex());
            return asset ? sightFor(asset->name) : nullptr;
        }

        // Rebuilds the sight's private model. The values only depend on asset
        // data, so rewriting a copy still referenced by a live DObj writes
        // identical bytes.
        const Model* prepareCopy(const SightSource& sight, Copy& copy, const Model* gun, int gunAttach)
        {
            const auto find = reinterpret_cast<FindXAssetHeaderFn>(iw4::va(findXAssetHeaderRva));
            const auto* source = static_cast<const Model*>(find(assetTypeXModel, sight.model));
            if (!source || !source->name || std::strcmp(source->name, sight.model) != 0
                || source->numRootBones != 1 || source->numBones > maxModelBones
                || !source->boneNames || !source->parents || !source->trans)
                return nullptr;

            const int mount = findBone(source, sight.sightTag);
            const int reticle = sight.reticleTag ? findBone(source, sight.reticleTag) : -1;
            if (mount < 1 || parentBone(source, mount) != 0
                || (sight.reticleTag && (reticle < 1 || parentBone(source, reticle) != mount)))
                return nullptr;

            // The copy's root sits on the Intervention's attach bone.
            float placement[3];
            if (sight.fixedMount)
            {
                std::memcpy(placement, sight.mount, sizeof(placement));
            }
            else
            {
                const int acog = findBone(source, "tag_acog_2");
                const int gunReticle = findBone(gun, "tag_reticle_acog");
                if (acog < 1 || parentBone(source, acog) != 0
                    || gunReticle < 1 || parentBone(gun, gunReticle) != gunAttach)
                    return nullptr;
                placement[0] = boneTrans(source, mount)[0] - boneTrans(source, acog)[0];
                placement[1] = 0.0f;
                const float reticleBase = reticle >= 0 ? boneTrans(source, reticle)[2] : 0.0f;
                placement[2] = boneTrans(gun, gunReticle)[2] - (reticleBase + sight.reticleHeight);
            }

            const std::size_t nonRoot = source->numBones - source->numRootBones;
            std::memcpy(copy.trans, source->trans, 3 * sizeof(float) * nonRoot);
            std::memcpy(copy.trans + 3 * (static_cast<std::size_t>(mount) - source->numRootBones),
                placement, sizeof(placement));

            // Rename every other bone to the sight's so no animation channel,
            // hide tag or tag lookup meant for the Intervention resolves here.
            // Parents always precede children, so the sight's subtree is
            // known in one pass.
            for (int i = 0; i < source->numBones; ++i)
            {
                copy.boneNames[i] = source->boneNames[i == reticle ? reticle : mount];
                copy.keep[i] = i == mount || (i > mount && copy.keep[parentBone(source, i)]);
            }

            std::memcpy(copy.header, source, xmodelSize);
            auto* header = reinterpret_cast<Model*>(copy.header);
            header->name = sight.copyName;
            header->boneNames = copy.boneNames;
            header->trans = copy.trans;
            copy.source = &sight;
            copy.valid = true;
            return header;
        }

        bool extendModels(const DObjModel* models, std::uint16_t count, int handle, DObjModel* out) noexcept
        {
            if ((acogSight == InterventionSight::none && nativeScope == InterventionScope::none)
                || handle < viewModelHandleBase
                || handle > viewModelHandleBase + 1 || !models || count < 2 || count >= maxDObjModels)
                return false;
            __try
            {
                const SightSource* sight = sightForCurrentWeapon();
                const auto* gun = static_cast<const Model*>(models[1].model);
                if (!sight || !isGunModel(gun))
                    return false;
                const int gunAttach = findBone(gun, sight->attachTag);
                if (gunAttach < gun->numRootBones)
                    return false;

                std::size_t bones = 0;
                for (std::uint16_t i = 0; i < count; ++i)
                {
                    if (!models[i].model)
                        return false;
                    bones += static_cast<const Model*>(models[i].model)->numBones;
                }
                const auto index = static_cast<std::size_t>(sight - sources);
                const Model* copy = prepareCopy(*sight, copies[index], gun, gunAttach);
                if (!copy || bones + copy->numBones > maxDObjBones)
                    return false;

                std::memcpy(out, models, sizeof(DObjModel) * count);
                out[count] = { copy, gun->boneNames[gunAttach], true };
                return true;
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
                return false;
            }
        }

        // A campaign model replacing the held weapon's gun model outright
        // (models[1], see ChangeViewmodelDobj); no sight is attached to it.
        bool replaceGun(const DObjModel* models, std::uint16_t count, int handle, DObjModel* out) noexcept
        {
            if (handle < viewModelHandleBase || handle > viewModelHandleBase + 1
                || !models || count < 2 || count > maxDObjModels)
                return false;
            __try
            {
                if (!models[0].model || !models[1].model)
                    return false;
                const auto* asset = getWeaponCompleteDef(getViewmodelWeaponIndex());
                const char* gunName = static_cast<const Model*>(models[1].model)->name;
                const campaign_model::Replacement replacement = asset
                    ? campaign_model::replacementFor(asset->name, gunName) : campaign_model::Replacement{};
                if (!replacement.gun && !replacement.hands)
                    return false;
                std::memcpy(out, models, sizeof(DObjModel) * count);
                if (replacement.gun)
                    out[1].model = replacement.gun;
                if (replacement.hands)
                    out[0].model = replacement.hands;
                return true;
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
                return false;
            }
        }

        void setHidden(std::uint32_t* bits, std::size_t bone)
        {
            bits[bone >> 5] |= 0x80000000u >> (bone & 31);
        }

        // Hide everything in the copy except the sight, and the Intervention
        // parts it replaces. Runs after the engine rebuilt the hide mask.
        void hideParts(int hand) noexcept
        {
            __try
            {
                auto* dobj = *reinterpret_cast<unsigned char**>(
                    iw4::va(viewModelDObjRva) + viewModelDObjStride * hand);
                if (!dobj)
                    return;
                const auto count = dobj[dobjNumModelsOffset];
                auto* const* models = *reinterpret_cast<const Model* const**>(dobj + dobjModelsOffset);
                if (!models)
                    return;

                const Model* gun = nullptr;
                const Copy* copy = nullptr;
                std::size_t gunOffset = 0, copyOffset = 0, offset = 0;
                for (unsigned int i = 0; i < count; ++i)
                {
                    for (const auto& candidate : copies)
                    {
                        if (candidate.valid && models[i] == reinterpret_cast<const Model*>(candidate.header))
                        {
                            copy = &candidate;
                            copyOffset = offset;
                        }
                    }
                    if (!gun && isGunModel(models[i]))
                    {
                        gun = models[i];
                        gunOffset = offset;
                    }
                    offset += models[i]->numBones;
                }
                if (!copy || offset > maxDObjBones)
                    return;

                std::uint32_t bits[dobjHidePartWords];
                std::memcpy(bits, dobj + dobjHidePartBitsOffset, sizeof(bits));
                const auto* header = reinterpret_cast<const Model*>(copy->header);
                for (int bone = 0; bone < header->numBones; ++bone)
                    if (!copy->keep[bone])
                        setHidden(bits, copyOffset + bone);
                if (gun)
                {
                    for (const char* tag : copy->source->gunHideTags)
                    {
                        const int bone = tag ? findBone(gun, tag) : -1;
                        if (bone >= 0)
                            setHidden(bits, gunOffset + bone);
                    }
                }
                std::memcpy(dobj + dobjHidePartBitsOffset, bits, sizeof(bits));
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
            }
        }
    }

    namespace red_dot
    {
        bool bindingsMatch() noexcept
        {
            return signatureMatches(clientDObjCreateRva, clientDObjCreateSignature, sizeof(clientDObjCreateSignature))
                && signatureMatches(updateHidePartBitsRva, updateHidePartBitsSignature, sizeof(updateHidePartBitsSignature))
                && signatureMatches(findXAssetHeaderRva, findXAssetHeaderSignature, sizeof(findXAssetHeaderSignature))
                && signatureMatches(iron_sight::convertStringRva, iron_sight::convertStringSignature,
                    sizeof(iron_sight::convertStringSignature));
        }

        void* clientDObjCreateHook(const DObjModel* models, std::uint16_t count, void* tree, int handle)
        {
            DObjModel extended[maxDObjModels];
            if (replaceGun(models, count, handle, extended))
                return clientDObjCreateOriginal(extended, count, tree, handle);
            if (extendModels(models, count, handle, extended))
                return clientDObjCreateOriginal(extended, static_cast<std::uint16_t>(count + 1), tree, handle);
            return clientDObjCreateOriginal(models, count, tree, handle);
        }

        void updateHidePartBitsHook(int localClientNum, int weaponIndex, int hand)
        {
            updateHidePartBitsOriginal(localClientNum, weaponIndex, hand);
            if (hand == 0 || hand == 1)
                hideParts(hand);
        }
    }

    void updateInterventionSights(InterventionSight acog, InterventionScope scope) noexcept
    {
        if (!red_dot::updateHidePartBitsOriginal || !baseReady()
            || static_cast<std::size_t>(acog) > firstScopeSource
            || static_cast<std::size_t>(scope) > std::size(sources) - firstScopeSource)
        {
            acog = InterventionSight::none;
            scope = InterventionScope::none;
        }
        if (acog == acogSight && scope == nativeScope)
            return;
        __try
        {
            const auto index = getViewmodelWeaponIndex();
            const SightSource* before = sightForCurrentWeapon();
            acogSight = acog;
            nativeScope = scope;
            if (sightForCurrentWeapon() == before)
                return;
            // Make the engine rebuild the current viewmodel on its own path.
            // CG_UpdateViewWeaponAnim compares this cached EMP flag with the
            // live state, restores it and calls ChangeViewmodelDobj, keeping
            // the animation tree because the weapon itself did not change.
            auto* info = iw4::ptr<unsigned char>(iron_sight::weaponInfoRva) + iron_sight::weaponInfoStride * index;
            if (*reinterpret_cast<std::uint32_t*>(info + iron_sight::weaponInfoRegisteredOffset))
                info[weaponInfoEmpJammedOffset] ^= 1;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            acogSight = acog;
            nativeScope = scope;
        }
    }
}
