#pragma once

#include <cstddef>
#include <cstdint>

namespace iw4
{
    // Run once per frame on the engine thread, including while disabled.
    // Returns true when the ACOG-specific cg_gun offsets should be applied.
    bool updateIronSightIntervention(bool enabled) noexcept;
}

namespace iw4::iron_sight
{
    // RVAs/signatures verified against iw4mp 2.0.14 (MCP :13337, 2026-10-02).
    // Asset layout derivation: notes/iron-sight-x64.md.
    inline constexpr std::uintptr_t scriptStringPoolRva = 0x1F5BE20;
    inline constexpr std::uintptr_t weaponInfoRva = 0x6D83A0;
    inline constexpr std::size_t weaponInfoStride = 56;
    inline constexpr std::size_t weaponInfoRegisteredOffset = 28;
    inline constexpr std::size_t weaponInfoDisplayNameOffset = 32;
    inline constexpr std::size_t hideTagCount = 32;
    inline constexpr std::size_t gunModelsOffset = 8;

    inline constexpr std::uintptr_t convertStringRva = 0x2145B0;
    inline constexpr unsigned char convertStringSignature[] = {
        0x85, 0xC9, 0x74, 0x15, 0x48, 0x8B, 0x05, 0x65,
        0x78, 0xD4, 0x01, 0x8D, 0x0C, 0x49, 0xC1, 0xE1,
        0x02, 0x48, 0x83, 0xC0, 0x04, 0x48, 0x03, 0xC1
    };
    inline constexpr std::uintptr_t updateHideBitsRva = 0x9DE80;
    inline constexpr unsigned char updateHideBitsSignature[] = {
        0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x74,
        0x24, 0x10, 0x57, 0x48, 0x83, 0xEC, 0x40, 0x48,
        0x8B, 0xF9, 0x8B, 0xCA, 0xE8, 0xD7, 0xE9, 0xFF,
        0xFF
    };
    inline constexpr std::uintptr_t registerWeaponRva = 0xC49C0;
    inline constexpr unsigned char registerWeaponSignature[] = {
        0x40, 0x55, 0x48, 0x83, 0xEC, 0x50, 0x48, 0x63,
        0xEA, 0x89, 0x2D, 0xD1, 0xAF, 0x4E, 0x00, 0x85,
        0xD2, 0x0F, 0x84, 0x3C, 0x03, 0x00, 0x00
    };

    // Prefix only: no assumptions about fields beyond trans are needed.
    struct Model
    {
        const char* name;
        std::uint8_t numBones;
        std::uint8_t numRootBones;
        unsigned char padding[30];
        const std::uint16_t* boneNames;
        const std::uint8_t* parents;
        const std::int16_t* quats;
        float* trans;
    };
    static_assert(offsetof(Model, boneNames) == 0x28);
    static_assert(offsetof(Model, trans) == 0x40);
}
