#pragma once

#include "iw4structs.hpp"

#include <cstddef>
#include <cstdint>

namespace iw4::weapon
{
    // Verified against iw4mp 2.0.14 (MCP :13337, 2026-10-02), base 0x140000000.
    // The leaves describe data reads; callers reproduce them without entering
    // the engine from the feature worker.
    inline constexpr std::uintptr_t viewmodelWeaponIndexRva = 0x9C850;
    inline constexpr unsigned char viewmodelWeaponIndexSignature[] = {
        0xF6, 0x81, 0xBC, 0x02, 0x00, 0x00, 0x02, 0x74,
        0x07, 0x8B, 0x81, 0xA8, 0x02, 0x00, 0x00, 0xC3,
        0x8B, 0x81, 0xB4, 0x02, 0x00, 0x00, 0xC3
    };
    inline constexpr std::uintptr_t completeDefRva = 0x9C870;
    inline constexpr unsigned char completeDefSignature[] = {
        0x8B, 0xC1, 0x48, 0x8D, 0x0D, 0xB7, 0x15, 0x4F,
        0x00, 0x48, 0x8B, 0x04, 0xC1, 0xC3
    };
    inline constexpr std::uintptr_t completeDefTableRva = 0x58DE30;
    inline constexpr std::uintptr_t lastRegisteredIndexRva = 0x58DE20;
    inline constexpr std::uint32_t tableCapacity = 0x578;
    inline constexpr std::size_t alternateWeaponOffset = 0x2A8;
    inline constexpr std::size_t primaryWeaponOffset = 0x2B4;
    inline constexpr std::size_t weaponFlagsOffset = 0x2BC;
    inline constexpr unsigned char alternateWeaponMask = 2;
    inline constexpr std::size_t nameCapacity = 128;

    static_assert(sizeof(void*) == 8, "Weapon bindings require the x64 ABI.");
    static_assert(offsetof(weapon_complete_def_t, name) == 0);
    static_assert(offsetof(weapon_complete_def_t, weaponDef) == 8);
    static_assert(offsetof(weapon_complete_def_t, localizedName) == 0x10);
    static_assert(offsetof(weapon_complete_def_t, hideTags) == 0x18);
}
