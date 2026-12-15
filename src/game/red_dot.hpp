#pragma once

#include <cstddef>
#include <cstdint>

namespace iw4
{
    // Sight shown in place of the Intervention ACOG.
    enum class InterventionSight
    {
        none,
        acrRedDot,
        tar21,  // TAR-21 MARS red dot sight
        acrHolographic,
        f2000RedDot,
    };

    // Scope shown in place of the Intervention's native scope.
    enum class InterventionScope
    {
        none,
        barrett,
        wa2000,
        m21Ebr,
        augHbar,  // AUG HBAR's integrated Swarovski scope
    };

    // Run once per frame on the engine thread, including while disabled.
    // Rebuilds the local viewmodel when the settings change. Client-only: the
    // sight is added to this client's first-person DObj and nothing else.
    // `acog` applies to ACOG variants; `scope` replaces the native scope on
    // variants that keep it (not ACOG or thermal).
    void updateInterventionSights(InterventionSight acog, InterventionScope scope) noexcept;
}

namespace iw4::red_dot
{
    // RVAs/signatures verified against iw4mp 2.0.14 (MCP :13337, 2026-10-04).
    // Derivation: notes/red-dot-intervention.md.
    inline constexpr std::uintptr_t clientDObjCreateRva = 0x1FB330;
    inline constexpr unsigned char clientDObjCreateSignature[] = {
        0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x6C,
        0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x57,
        0x48, 0x83, 0xEC, 0x30, 0x49, 0x63, 0xD9, 0x49,
        0x8B, 0xE8, 0x0F, 0xB7, 0xFA, 0x48, 0x8B, 0xF1
    };
    // CG_UpdateViewModelHidePartBits; the trailing bytes load viewModelDObj.
    inline constexpr std::uintptr_t updateHidePartBitsRva = 0xC75B0;
    inline constexpr unsigned char updateHidePartBitsSignature[] = {
        0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x74,
        0x24, 0x18, 0x57, 0x48, 0x83, 0xEC, 0x40, 0x49,
        0x63, 0xC0, 0x48, 0x8D, 0x35, 0x37, 0x8A, 0xF3,
        0xFF, 0x48, 0xC1, 0xE0, 0x05, 0x48, 0x63, 0xDA,
        0x8B, 0xD3, 0x48, 0x8B, 0xBC, 0x30, 0xE0, 0xB5,
        0x6E, 0x00
    };
    inline constexpr std::uintptr_t findXAssetHeaderRva = 0x12D7E0;
    inline constexpr unsigned char findXAssetHeaderSignature[] = {
        0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x6C,
        0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x48,
        0x89, 0x7C, 0x24, 0x20, 0x41, 0x56, 0x48, 0x83,
        0xEC, 0x40, 0x4C, 0x8B, 0xF2, 0x8B, 0xE9
    };

    inline constexpr std::uintptr_t viewModelDObjRva = 0x6EB5E0;
    inline constexpr std::size_t viewModelDObjStride = 32;
    inline constexpr int viewModelHandleBase = 2048;  // ChangeViewmodelDobj: hand + 2048
    inline constexpr std::size_t weaponInfoEmpJammedOffset = 25;
    inline constexpr int assetTypeXModel = 4;
    inline constexpr std::size_t xmodelSize = 0x198;
    inline constexpr std::size_t maxDObjBones = 192;
    inline constexpr std::size_t maxModelBones = 128;
    inline constexpr std::size_t maxDObjModels = 8;

    // DObj fields read or written here (DObjCreate, DObjSetHidePartBits).
    inline constexpr std::size_t dobjNumModelsOffset = 13;
    inline constexpr std::size_t dobjHidePartBitsOffset = 140;
    inline constexpr std::size_t dobjHidePartWords = 6;
    inline constexpr std::size_t dobjModelsOffset = 168;

    struct DObjModel
    {
        const void* model;
        std::uint16_t boneName;
        bool ignoreCollision;
    };
    static_assert(sizeof(DObjModel) == 16);
    static_assert(offsetof(DObjModel, boneName) == 8);
    static_assert(offsetof(DObjModel, ignoreCollision) == 10);

    using ClientDObjCreateFn = void* (*)(const DObjModel* models, std::uint16_t count, void* tree, int handle);
    using UpdateHidePartBitsFn = void (*)(int localClientNum, int weaponIndex, int hand);
    using FindXAssetHeaderFn = const void* (*)(int type, const char* name);

    // Set by MinHook in hooks::Setup. Both are installed together or not at all.
    inline ClientDObjCreateFn clientDObjCreateOriginal = nullptr;
    inline UpdateHidePartBitsFn updateHidePartBitsOriginal = nullptr;

    bool bindingsMatch() noexcept;
    void* clientDObjCreateHook(const DObjModel* models, std::uint16_t count, void* tree, int handle);
    void updateHidePartBitsHook(int localClientNum, int weaponIndex, int hand);
}
