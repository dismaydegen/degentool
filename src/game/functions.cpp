#include "functions.hpp"
#include "iw4structs.hpp"
#include "offsets.hpp"
#include "addressing.hpp"
#include "weapon_lookup.hpp"

namespace iw4 {
    // x64 has a single calling convention - the __cdecl that used to be on this
    // trampoline described an x86-only convention and is gone.
    template<typename R, typename... A>
    R call(std::uintptr_t addr, A... args)
    {
        return reinterpret_cast<R(*)(A...)>(addr)(args...);
    }

    void* cg()
    {
        // CG is re-derived and [verified] for x64 - see offsets.hpp.
        return reinterpret_cast<void*>(iw4::va(offsets::CG));
    }

    namespace
    {
        // Only called inside the guarded readers below. Index zero is the
        // engine's default weapon; it is not a usable feature target.
        bool registeredWeaponIndex(std::uint32_t index)
        {
            const auto last = *iw4::ptr<const std::uint32_t>(weapon::lastRegisteredIndexRva);
            return last < weapon::tableCapacity && index != 0
                && index < weapon::tableCapacity && index <= last;
        }
    }

    std::uint32_t getViewmodelWeaponIndex()
    {
        if (!signatureMatches(weapon::viewmodelWeaponIndexRva,
            weapon::viewmodelWeaponIndexSignature, sizeof(weapon::viewmodelWeaponIndexSignature)))
        {
            return 0;
        }
        __try
        {
            const auto* ps = iw4::ptr<const unsigned char>(offsets::CG);
            const auto offset = (ps[weapon::weaponFlagsOffset] & weapon::alternateWeaponMask)
                ? weapon::alternateWeaponOffset : weapon::primaryWeaponOffset;
            const auto index = *reinterpret_cast<const std::uint32_t*>(ps + offset);
            return registeredWeaponIndex(index) ? index : 0;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return 0;
        }
    }

    weapon_complete_def_t* getWeaponCompleteDef(std::uint32_t weaponIndex)
    {
        if (!signatureMatches(weapon::completeDefRva,
            weapon::completeDefSignature, sizeof(weapon::completeDefSignature)))
        {
            return nullptr;
        }
        __try
        {
            if (!registeredWeaponIndex(weaponIndex))
            {
                return nullptr;
            }
            auto* asset = iw4::ptr<weapon_complete_def_t*>(weapon::completeDefTableRva)[weaponIndex];
            return asset && asset->name && asset->weaponDef ? asset : nullptr;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return nullptr;
        }
    }

    const char* getWeaponNameRaw(std::uint32_t weaponIndex)
    {
        __try
        {
            const auto* asset = getWeaponCompleteDef(weaponIndex);
            return asset ? asset->name : nullptr;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return nullptr;
        }
    }

    const char* getCurrentWeaponName()
    {
        thread_local char snapshot[weapon::nameCapacity]{};
        snapshot[0] = '\0';
        const auto index = getViewmodelWeaponIndex();
        const auto* name = getWeaponNameRaw(index);
        if (!name)
        {
            return nullptr;
        }
        __try
        {
            for (std::size_t i = 0; i < sizeof(snapshot); ++i)
            {
                snapshot[i] = name[i];
                if (snapshot[i] == '\0')
                {
                    // Detect a changed selection/asset during the copy. The
                    // snapshot never exposes a live fastfile string to strstr.
                    if (i != 0 && getViewmodelWeaponIndex() == index
                        && getWeaponNameRaw(index) == name)
                    {
                        return snapshot;
                    }
                    break;
                }
            }
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
        }
        snapshot[0] = '\0';
        return nullptr;
    }
}
