#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "parallaxhud.hpp"
#include "../game/addressing.hpp"
#include "../game/offsets.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <type_traits>

#define WIN32_LEAN_AND_MEAN
#include <Windows.h>

// Ported into this tool 2026-10-09. Every address below is an IDA VA in
// iw4mp 2.0.14 x64 (image base 0x140000000), rebased at runtime; all 19 patch
// sites were checked byte-for-byte against this build's iw4mp.exe. Install()
// re-checks them (BranchesTo) and patches nothing if any differs.
//
// Patches are 5-byte rel32 call/jmp rewrites. The DLL loads further than 2 GB
// from iw4mp.exe, so each one goes through a 14-byte `jmp [rip+0]` stub
// allocated just below the module (NearStub).
namespace iw4::parallaxhud
{
    namespace hook
    {
        constexpr std::uintptr_t imageBase = 0x140000000;

        static std::uintptr_t Rebase(std::uintptr_t address)
        {
            return iw4::baseAddress + (address - imageBase);
        }

        // An executable page within rel32 reach of the game module.
        static unsigned char* stubPage = nullptr;
        static std::size_t stubUsed = 0;
        constexpr std::size_t stubSize = 16;
        constexpr std::size_t stubPageSize = 0x1000;

        static void* NearStub(const void* target)
        {
            if (!stubPage)
            {
                const std::uintptr_t base = iw4::baseAddress & ~static_cast<std::uintptr_t>(0xFFFF);
                for (std::uintptr_t distance = 0x10000; distance < 0x70000000 && distance < base && !stubPage; distance += 0x10000)
                {
                    stubPage = static_cast<unsigned char*>(VirtualAlloc(reinterpret_cast<void*>(base - distance),
                        stubPageSize, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE));
                }
                if (!stubPage)
                {
                    return nullptr;
                }
            }
            if (stubUsed + stubSize > stubPageSize)
            {
                return nullptr;
            }
            unsigned char* const stub = stubPage + stubUsed;
            stub[0] = 0xFF;  // jmp qword ptr [rip+0]
            stub[1] = 0x25;
            std::memset(stub + 2, 0, 4);
            std::memcpy(stub + 6, &target, sizeof(target));
            stubUsed += stubSize;
            FlushInstructionCache(GetCurrentProcess(), stub, stubSize);
            return stub;
        }

        static bool Write(std::uintptr_t address, const void* bytes, std::size_t size)
        {
            void* const at = reinterpret_cast<void*>(Rebase(address));
            DWORD old = 0;
            if (!VirtualProtect(at, size, PAGE_EXECUTE_READWRITE, &old))
            {
                return false;
            }
            std::memcpy(at, bytes, size);
            VirtualProtect(at, size, old, &old);
            FlushInstructionCache(GetCurrentProcess(), at, size);
            return true;
        }

        // `opcode rel32` at `address`, reaching `target` through a stub.
        static bool WriteRelative(std::uintptr_t address, std::uint8_t opcode, std::uintptr_t target)
        {
            const std::uintptr_t site = Rebase(address);
            void* const stub = NearStub(reinterpret_cast<const void*>(target));
            if (!stub)
            {
                return false;
            }
            const std::intptr_t displacement = reinterpret_cast<std::intptr_t>(stub) - static_cast<std::intptr_t>(site + 5);
            if (displacement < INT32_MIN || displacement > INT32_MAX)
            {
                return false;
            }
            unsigned char bytes[5] = { opcode };
            const std::int32_t rel = static_cast<std::int32_t>(displacement);
            std::memcpy(bytes + 1, &rel, sizeof(rel));
            return Write(address, bytes, sizeof(bytes));
        }
    }

    using CG_Draw2D_t = void (*)(int localClientNum);
    using Menu_PaintViewport_t = void (*)(void* dc);
    using CG_DrawFullScreenUI_t = void (*)(int localClientNum);
    using ScrPlace_ApplyRect_t = void (*)(const void* placement, float* x, float* y, float* w, float* h, int horzAlign, int vertAlign);
    using ScrPlace_ApplyCoord_t = float (*)(const void* placement, float value, int align);
    using HudElemPlace_t = void (*)(int localClientNum, const void* hudElem, float* origin, void* layout);
    using CG_ServerMaterialName_t = bool (*)(int localClientNum, int materialIndex, char* buffer, unsigned int bufferSize);
    using AnglesToAxis_t = void (*)(const float* angles, float* axis);
    using AxisToAngles_t = void (*)(const float* axis, float* angles);
    using BobFactor_t = float (*)(const void* ps, float cycle, float speed);
    using Dvar_RegisterBool_t = unsigned char* (*)(const char* name, bool value, unsigned flags, const char* description);
    using Dvar_RegisterFloat_t = unsigned char* (*)(const char* name, float value, float min, float max, unsigned flags, const char* description);

    constexpr std::uintptr_t R_RenderScene_CG_Draw2DCall = 0x140022886;
    constexpr std::uintptr_t CG_Draw2DAddress = 0x1400D0D50;
    constexpr std::uintptr_t CG_Draw2D_Menu_PaintViewportCalls[] = { 0x1400D0E9C, 0x1400D0F61 };
    constexpr std::uintptr_t Menu_PaintViewportAddress = 0x140255250;
    constexpr std::uintptr_t SCR_UpdateScreen_CG_DrawFullScreenUICall = 0x140101E05;
    constexpr std::uintptr_t CG_DrawFullScreenUIAddress = 0x1400D1B80;

    constexpr std::uintptr_t ScrPlace_ApplyRectAddress = 0x1400F2390;
    constexpr std::uintptr_t ScrPlace_ApplyRectWithoutSplitScreenScalingAddress = 0x1400F24C0;
    constexpr std::uintptr_t ScrPlace_ApplyRectClamped_ScrPlace_ApplyRectWithoutSplitScreenScalingCall = 0x1400F23E3;
    constexpr std::uintptr_t Rect_ContainsPoint_ScrPlace_ApplyRectCall = 0x140256F89;
    constexpr std::uintptr_t Scroll_Slider_SetThumbPos_ScrPlace_ApplyRectCall = 0x14025806A;

    constexpr std::uintptr_t ScrPlace_ApplyXAddress = 0x1400F2790;
    constexpr std::uintptr_t ScrPlace_ApplyYAddress = 0x1400F2880;
    constexpr std::uintptr_t GetHudElemOrg_ScrPlace_ApplyXCall = 0x1400B22E8;
    constexpr std::uintptr_t GetHudElemOrg_ScrPlace_ApplyYCall = 0x1400B2326;

    constexpr std::uintptr_t floorfAddress = 0x1403246F0;
    constexpr std::uintptr_t textX_floorfCalls[] = { 0x14025BEC0, 0x14025C0E3, 0x14025C22E };
    constexpr std::uintptr_t textY_floorfCalls[] = { 0x14025BEE2, 0x14025C105, 0x14025C250 };

    constexpr std::uintptr_t hudElemPlaceAddress = 0x1400B19D0;
    constexpr std::uintptr_t CG_Draw2dHudElems_hudElemPlaceCall = 0x1400B1679;
    constexpr std::uintptr_t hudElemPlace_floorfCallX = 0x1400B20DA;
    constexpr std::uintptr_t hudElemPlace_floorfCallY = 0x1400B20F7;

    constexpr std::uintptr_t CG_ServerMaterialNameAddress = 0x1400DF570;
    constexpr std::uintptr_t AnglesToAxisAddress = 0x14026CF60;
    constexpr std::uintptr_t AxisToAnglesAddress = 0x140268160;
    constexpr std::uintptr_t BG_CalculateViewMovement_VerticalBobFactorAddress = 0x14009ED30;
    constexpr std::uintptr_t BG_CalculateViewMovement_HorizontalBobFactorAddress = 0x14009EC40;
    constexpr std::uintptr_t Dvar_RegisterBoolAddress = 0x140274840;
    constexpr std::uintptr_t Dvar_RegisterFloatAddress = 0x140274C20;

    constexpr std::uintptr_t cgArray = 0x1405C34A0;
    constexpr std::uintptr_t cg_time = 0x14062DC20;
    constexpr std::uintptr_t refdefHeight = 0x14062DC4C;
    constexpr std::uintptr_t cg_refdefTanHalfFovY = 0x14062DC54;
    constexpr std::uintptr_t cg_refdefViewOrigin = 0x14062DC58;
    constexpr std::uintptr_t cg_refdefViewAxis = 0x14062DC64;
    constexpr std::uintptr_t bobSpeed = 0x140639C24;

    constexpr std::size_t psPmType = 0x4;
    constexpr std::size_t psBobCycle = 0x18;
    constexpr std::size_t psVelocity = 0x28;
    constexpr std::size_t psViewAngles = 0x10C;

    constexpr std::size_t hudElemType = 0x0;
    constexpr std::size_t hudElemMaterialIndex = 0x4C;
    constexpr int hudElemTypeMaterial = 4;
    constexpr unsigned int materialNameSize = 64;

    constexpr std::uint8_t callOpcode = 0xE8;
    constexpr std::uint8_t jumpOpcode = 0xE9;
    constexpr std::size_t branchSize = 5;

    // Not archived: the tool's .ini holds the settings and Frame() pushes them.
    constexpr unsigned dvarNone = 0;
    constexpr std::size_t dvarCurrent = iw4::offsets::dvarValue;

    constexpr int firstUnanchoredAlign = 4;
    constexpr int lastUnanchoredAlign = 6;

    constexpr float degreesPerRadian = 57.2957795f;
    constexpr float rateTimeBase = 1.0f / 60.0f;
    constexpr float rootUnitsHigh = 720.0f;
    constexpr float pi = 3.14159265f;
    constexpr float bobCycleSteps = 255.0f;

    static const char* const ignoredMaterials[] = {
        "damage_feedback",
        "damage_feedback_j",
        "damage_feedback_endgame",
        "scavenger_pickup",
    };

    struct Motion
    {
        bool isPrimed;
        bool hasVelocity;
        int time;
        int pmType;
        std::chrono::steady_clock::time_point clock;
        float aimAngles[3];
        float cameraAngles[3];
        float cameraOrigin[3];
        float localVelocity[3];
        float velocityKick[3];
        float sway[3];
    };

    struct HookSite
    {
        std::uintptr_t address;
        std::uint8_t opcode;
        std::uintptr_t target;
        const void* replacement;
    };

    static CG_Draw2D_t CG_Draw2D = nullptr;
    static Menu_PaintViewport_t Menu_PaintViewport = nullptr;
    static CG_DrawFullScreenUI_t CG_DrawFullScreenUI = nullptr;
    static ScrPlace_ApplyRect_t ScrPlace_ApplyRectWithoutSplitScreenScaling = nullptr;
    static ScrPlace_ApplyCoord_t ScrPlace_ApplyX = nullptr;
    static ScrPlace_ApplyCoord_t ScrPlace_ApplyY = nullptr;
    static HudElemPlace_t hudElemPlace = nullptr;
    static CG_ServerMaterialName_t CG_ServerMaterialName = nullptr;
    static AnglesToAxis_t AnglesToAxis = nullptr;
    static AxisToAngles_t AxisToAngles = nullptr;
    static BobFactor_t BG_CalculateViewMovement_VerticalBobFactor = nullptr;
    static BobFactor_t BG_CalculateViewMovement_HorizontalBobFactor = nullptr;

    static unsigned char* cg_hudParallax = nullptr;
    static unsigned char* cg_hudParallaxMenus = nullptr;
    static unsigned char* cg_hudParallaxHudElems = nullptr;
    static unsigned char* cg_hudParallaxUnanchored = nullptr;
    static unsigned char* cg_hudParallaxIgnore = nullptr;
    static unsigned char* cg_hudParallaxViewRate = nullptr;
    static unsigned char* cg_hudParallaxAnimRate = nullptr;
    static unsigned char* cg_hudParallaxLinearForward = nullptr;
    static unsigned char* cg_hudParallaxLinearSide = nullptr;
    static unsigned char* cg_hudParallaxLinearUp = nullptr;
    static unsigned char* cg_hudParallaxLinearMax = nullptr;
    static unsigned char* cg_hudParallaxLinearDecay = nullptr;
    static unsigned char* cg_hudParallaxSmoothing = nullptr;
    static unsigned char* cg_hudParallaxMaxPitch = nullptr;
    static unsigned char* cg_hudParallaxMaxYaw = nullptr;
    static unsigned char* cg_hudParallaxScale = nullptr;
    static unsigned char* cg_hudParallaxSnapDistance = nullptr;
    static unsigned char* cg_hudParallaxSnapAngle = nullptr;
    static unsigned char* cg_hudParallaxBobPitch = nullptr;
    static unsigned char* cg_hudParallaxBobYaw = nullptr;

    static bool isInstalled = false;
    static bool hasRegisteredDvars = false;

    static Motion motion = {};

    static float offsetX = 0.0f;
    static float offsetY = 0.0f;
    static bool isUnanchoredMoved = false;
    static bool isHudElemMoved = false;
    static bool isIgnoring = false;

    static thread_local bool isPaintingMenus = false;
    static thread_local bool isHudElemIgnored = false;
    static thread_local float rectAppliedX = 0.0f;
    static thread_local float rectAppliedY = 0.0f;
    static thread_local float hudElemAppliedX = 0.0f;
    static thread_local float hudElemAppliedY = 0.0f;
    static thread_local float hudElemHeldX = 0.0f;
    static thread_local float hudElemHeldY = 0.0f;

    static int IntAt(std::uintptr_t address)
    {
        return *reinterpret_cast<const int*>(hook::Rebase(address));
    }

    static const float* FloatsAt(std::uintptr_t address)
    {
        return reinterpret_cast<const float*>(hook::Rebase(address));
    }

    static bool DvarBool(const unsigned char* dvar)
    {
        return dvar[dvarCurrent] != 0;
    }

    static float DvarFloat(const unsigned char* dvar)
    {
        return *reinterpret_cast<const float*>(dvar + dvarCurrent);
    }

    static float AngleNormalize180(float angle)
    {
        const float turns = angle * (1.0f / 360.0f);
        return (turns - std::floor(turns + 0.5f)) * 360.0f;
    }

    static float AngleDelta(float angle, float base)
    {
        return AngleNormalize180(angle - base);
    }

    static float ClampAngle(float angle, float center, float maxOffset)
    {
        const float offset = AngleDelta(angle, center);

        if (offset > maxOffset)
        {
            return center + maxOffset;
        }

        if (offset < -maxOffset)
        {
            return center - maxOffset;
        }

        return angle;
    }

    static bool IsAnchored(int align)
    {
        return align < firstUnanchoredAlign || align > lastUnanchoredAlign;
    }

    static bool IsIgnoredHudElem(int localClientNum, const void* hudElem)
    {
        const auto* const fields = static_cast<const unsigned char*>(hudElem);
        if (*reinterpret_cast<const int*>(fields + hudElemType) != hudElemTypeMaterial)
        {
            return false;
        }

        char materialName[materialNameSize];
        const int materialIndex = *reinterpret_cast<const int*>(fields + hudElemMaterialIndex);
        if (!CG_ServerMaterialName(localClientNum, materialIndex, materialName, materialNameSize))
        {
            return false;
        }

        for (const char* const ignored : ignoredMaterials)
        {
            if (_stricmp(materialName, ignored) == 0)
            {
                return true;
            }
        }

        return false;
    }

    static void SeedSamples(const float* cameraAngles, std::chrono::steady_clock::time_point now)
    {
        motion.time = IntAt(cg_time);
        motion.pmType = IntAt(cgArray + psPmType);
        motion.clock = now;

        std::memcpy(motion.aimAngles, FloatsAt(cgArray + psViewAngles), sizeof(motion.aimAngles));
        std::memcpy(motion.cameraAngles, cameraAngles, sizeof(motion.cameraAngles));
        std::memcpy(motion.cameraOrigin, FloatsAt(cg_refdefViewOrigin), sizeof(motion.cameraOrigin));
    }

    static void StepMotion()
    {
        if (!hasRegisteredDvars || !DvarBool(cg_hudParallax))
        {
            motion.isPrimed = false;
            isIgnoring = false;
            offsetX = 0.0f;
            offsetY = 0.0f;
            return;
        }

        const int gameTime = IntAt(cg_time);
        if (motion.isPrimed && gameTime == motion.time)
        {
            return;
        }

        isUnanchoredMoved = DvarBool(cg_hudParallaxUnanchored);
        isHudElemMoved = DvarBool(cg_hudParallaxHudElems);
        isIgnoring = DvarBool(cg_hudParallaxIgnore);

        float cameraAngles[3];
        AxisToAngles(FloatsAt(cg_refdefViewAxis), cameraAngles);

        const auto now = std::chrono::steady_clock::now();

        if (!motion.isPrimed || gameTime < motion.time)
        {
            motion = {};
            motion.isPrimed = true;
            SeedSamples(cameraAngles, now);
            offsetX = 0.0f;
            offsetY = 0.0f;
            return;
        }

        if (IntAt(cgArray + psPmType) != motion.pmType)
        {
            motion.hasVelocity = false;
            SeedSamples(cameraAngles, now);
            return;
        }

        const float gameSeconds = static_cast<float>(gameTime - motion.time) * 0.001f;
        float realSeconds = std::chrono::duration<float>(now - motion.clock).count();

        if (realSeconds <= 0.0f)
        {
            realSeconds = gameSeconds;
        }

        const float* const viewAngles = FloatsAt(cgArray + psViewAngles);
        const float* const cameraOrigin = FloatsAt(cg_refdefViewOrigin);

        float aimDelta[3];
        float animDelta[3];
        float originDelta[3];
        float animTurn = 0.0f;

        for (int i = 0; i < 3; ++i)
        {
            aimDelta[i] = AngleDelta(viewAngles[i], motion.aimAngles[i]);
            animDelta[i] = AngleDelta(AngleDelta(cameraAngles[i], motion.cameraAngles[i]), aimDelta[i]);
            originDelta[i] = cameraOrigin[i] - motion.cameraOrigin[i];
            animTurn = std::max(animTurn, std::fabs(animDelta[i]));
        }

        const float originDistance = std::sqrt(originDelta[0] * originDelta[0] + originDelta[1] * originDelta[1] + originDelta[2] * originDelta[2]);
        const bool isCameraCut = originDistance > DvarFloat(cg_hudParallaxSnapDistance) || animTurn > DvarFloat(cg_hudParallaxSnapAngle);

        if (isCameraCut)
        {
            motion.hasVelocity = false;
            SeedSamples(cameraAngles, now);
            return;
        }

        const float decay = std::exp(-DvarFloat(cg_hudParallaxSmoothing) * realSeconds);
        const float inputGain = (1.0f - decay) / realSeconds * rateTimeBase;
        const float viewRate = DvarFloat(cg_hudParallaxViewRate);
        const float animRate = DvarFloat(cg_hudParallaxAnimRate);

        float impulse[3];
        impulse[0] = (aimDelta[0] * viewRate + animDelta[0] * animRate) * inputGain;
        impulse[1] = (aimDelta[1] * viewRate + animDelta[1] * animRate) * inputGain;
        impulse[2] = animDelta[2] * animRate * inputGain;

        const float yawRadians = viewAngles[1] / degreesPerRadian;
        const float forward[2] = { std::cos(yawRadians), std::sin(yawRadians) };
        const float* const velocity = FloatsAt(cgArray + psVelocity);
        const float localVelocity[3] = {
            velocity[0] * forward[0] + velocity[1] * forward[1],
            velocity[1] * forward[0] - velocity[0] * forward[1],
            velocity[2],
        };

        if (motion.hasVelocity)
        {
            for (int i = 0; i < 3; ++i)
            {
                motion.velocityKick[i] += localVelocity[i] - motion.localVelocity[i];
            }
        }

        motion.hasVelocity = true;
        std::memcpy(motion.localVelocity, localVelocity, sizeof(motion.localVelocity));

        const float linearMax = DvarFloat(cg_hudParallaxLinearMax);
        const float kickLength = std::sqrt(motion.velocityKick[0] * motion.velocityKick[0] + motion.velocityKick[1] * motion.velocityKick[1] + motion.velocityKick[2] * motion.velocityKick[2]);

        float kickDirection[3] = { 0.0f, 0.0f, 0.0f };

        if (kickLength > 0.0f)
        {
            for (int i = 0; i < 3; ++i)
            {
                kickDirection[i] = motion.velocityKick[i] / kickLength;
            }
        }

        const float clampedLength = std::min(kickLength, linearMax);
        const float kickFraction = clampedLength / linearMax;

        float linearTarget[3] = { 0.0f, 0.0f, 0.0f };
        linearTarget[0] += kickDirection[0] * kickFraction * DvarFloat(cg_hudParallaxLinearForward);
        linearTarget[0] += kickDirection[2] * kickFraction * DvarFloat(cg_hudParallaxLinearUp);
        linearTarget[1] -= kickDirection[1] * kickFraction * DvarFloat(cg_hudParallaxLinearSide);

        const void* const ps = reinterpret_cast<const void*>(hook::Rebase(cgArray));
        const std::uint8_t bobCycle = *reinterpret_cast<const std::uint8_t*>(hook::Rebase(cgArray + psBobCycle));
        const float speed = *FloatsAt(bobSpeed);
        const float bobPhase = static_cast<float>(bobCycle) / bobCycleSteps * pi * 2.0f + 2.0f * pi;
        const float verticalBob = BG_CalculateViewMovement_VerticalBobFactor(ps, bobPhase, speed);
        const float horizontalBob = BG_CalculateViewMovement_HorizontalBobFactor(ps, bobPhase, speed);

        linearTarget[0] += verticalBob * DvarFloat(cg_hudParallaxBobPitch);
        linearTarget[1] += horizontalBob * DvarFloat(cg_hudParallaxBobYaw);

        const float decayedLength = std::max(clampedLength - linearMax / DvarFloat(cg_hudParallaxLinearDecay) * realSeconds, 0.0f);

        for (int i = 0; i < 3; ++i)
        {
            motion.velocityKick[i] = kickDirection[i] * decayedLength;
        }

        const float maxOffset[3] = { DvarFloat(cg_hudParallaxMaxPitch), DvarFloat(cg_hudParallaxMaxYaw), DvarFloat(cg_hudParallaxMaxYaw) };

        float swayedAngles[3];

        for (int i = 0; i < 3; ++i)
        {
            motion.sway[i] = motion.sway[i] * decay + impulse[i] + linearTarget[i] * (1.0f - decay);
            swayedAngles[i] = ClampAngle(cameraAngles[i] + motion.sway[i], cameraAngles[i], maxOffset[i]);
        }

        float swayedAxis[3][3];
        float cameraAxis[3][3];
        AnglesToAxis(swayedAngles, &swayedAxis[0][0]);
        AnglesToAxis(cameraAngles, &cameraAxis[0][0]);

        float relativeForward[3];

        for (int i = 0; i < 3; ++i)
        {
            relativeForward[i] = swayedAxis[0][0] * cameraAxis[i][0] + swayedAxis[0][1] * cameraAxis[i][1] + swayedAxis[0][2] * cameraAxis[i][2];
        }

        const float relativeYaw = AngleNormalize180(std::atan2(relativeForward[1], relativeForward[0]) * degreesPerRadian);
        const float relativeHorizontal = std::sqrt(relativeForward[0] * relativeForward[0] + relativeForward[1] * relativeForward[1]);
        const float relativePitch = AngleNormalize180(-std::atan2(relativeForward[2], relativeHorizontal) * degreesPerRadian);

        const float fovY = 2.0f * std::atan(*FloatsAt(cg_refdefTanHalfFovY)) * degreesPerRadian;

        offsetX = 0.0f;
        offsetY = 0.0f;

        if (fovY > 0.0f)
        {
            const float height = static_cast<float>(IntAt(refdefHeight));
            const float pixelsPerDegree = height / fovY * (height / rootUnitsHigh);
            const float scale = DvarFloat(cg_hudParallaxScale);

            offsetX = -relativeYaw * scale * pixelsPerDegree;
            offsetY = relativePitch * scale * pixelsPerDegree;
        }

        SeedSamples(cameraAngles, now);
    }

    static void CG_Draw2D_Hook(int localClientNum)
    {
        StepMotion();

        CG_Draw2D(localClientNum);
    }

    static void Menu_PaintViewport_Hook(void* dc)
    {
        isPaintingMenus = hasRegisteredDvars && DvarBool(cg_hudParallax) && DvarBool(cg_hudParallaxMenus);

        Menu_PaintViewport(dc);

        isPaintingMenus = false;
    }

    static void CG_DrawFullScreenUI_Hook(int localClientNum)
    {
        isPaintingMenus = hasRegisteredDvars && DvarBool(cg_hudParallax) && DvarBool(cg_hudParallaxMenus);

        CG_DrawFullScreenUI(localClientNum);

        isPaintingMenus = false;
    }

    static void ScrPlace_ApplyRect_Hook(const void* placement, float* x, float* y, float* w, float* h, int horzAlign, int vertAlign)
    {
        ScrPlace_ApplyRectWithoutSplitScreenScaling(placement, x, y, w, h, horzAlign, vertAlign);

        rectAppliedX = 0.0f;
        rectAppliedY = 0.0f;

        if (!isPaintingMenus)
        {
            return;
        }

        if (isUnanchoredMoved || IsAnchored(horzAlign))
        {
            rectAppliedX = offsetX;
            *x += offsetX;
        }

        if (isUnanchoredMoved || IsAnchored(vertAlign))
        {
            rectAppliedY = offsetY;
            *y += offsetY;
        }
    }

    static float ScrPlace_ApplyX_Hook(const void* placement, float x, int horzAlign)
    {
        const float placed = ScrPlace_ApplyX(placement, x, horzAlign);

        hudElemAppliedX = 0.0f;

        if (!isHudElemMoved || isHudElemIgnored)
        {
            return placed;
        }

        if (!isUnanchoredMoved && !IsAnchored(horzAlign))
        {
            return placed;
        }

        hudElemAppliedX = offsetX;
        return placed + offsetX;
    }

    static float ScrPlace_ApplyY_Hook(const void* placement, float y, int vertAlign)
    {
        const float placed = ScrPlace_ApplyY(placement, y, vertAlign);

        hudElemAppliedY = 0.0f;

        if (!isHudElemMoved || isHudElemIgnored)
        {
            return placed;
        }

        if (!isUnanchoredMoved && !IsAnchored(vertAlign))
        {
            return placed;
        }

        hudElemAppliedY = offsetY;
        return placed + offsetY;
    }

    static float TextFloorX_Hook(float value)
    {
        return std::floor(value - rectAppliedX) + rectAppliedX;
    }

    static float TextFloorY_Hook(float value)
    {
        return std::floor(value - rectAppliedY) + rectAppliedY;
    }

    static float HudElemFloorX_Hook(float value)
    {
        hudElemHeldX = hudElemAppliedX;
        return std::floor(value - hudElemAppliedX);
    }

    static float HudElemFloorY_Hook(float value)
    {
        hudElemHeldY = hudElemAppliedY;
        return std::floor(value - hudElemAppliedY);
    }

    static void HudElemPlace_Hook(int localClientNum, const void* hudElem, float* origin, void* layout)
    {
        hudElemHeldX = 0.0f;
        hudElemHeldY = 0.0f;
        isHudElemIgnored = isIgnoring && IsIgnoredHudElem(localClientNum, hudElem);

        hudElemPlace(localClientNum, hudElem, origin, layout);

        origin[0] += hudElemHeldX;
        origin[1] += hudElemHeldY;
        isHudElemIgnored = false;
    }

    static bool BranchesTo(const HookSite& site)
    {
        const std::uintptr_t address = hook::Rebase(site.address);
        const auto* const bytes = reinterpret_cast<const std::uint8_t*>(address);
        if (bytes[0] != site.opcode)
        {
            return false;
        }

        std::int32_t displacement = 0;
        std::memcpy(&displacement, bytes + 1, sizeof(displacement));

        return address + branchSize + displacement == hook::Rebase(site.target);
    }

    static void RegisterDvars()
    {
        const auto Dvar_RegisterBool = reinterpret_cast<Dvar_RegisterBool_t>(hook::Rebase(Dvar_RegisterBoolAddress));
        const auto Dvar_RegisterFloat = reinterpret_cast<Dvar_RegisterFloat_t>(hook::Rebase(Dvar_RegisterFloatAddress));

        cg_hudParallax = Dvar_RegisterBool("cg_hudParallax", false, dvarNone, "Move the hud with the view, as IW7 does");
        cg_hudParallaxMenus = Dvar_RegisterBool("cg_hudParallaxMenus", true, dvarNone, "Move the hud menus");
        cg_hudParallaxHudElems = Dvar_RegisterBool("cg_hudParallaxHudElems", true, dvarNone, "Move the script hud elements");
        cg_hudParallaxUnanchored = Dvar_RegisterBool("cg_hudParallaxUnanchored", false, dvarNone, "Also move items aligned fullscreen or without scaling");
        cg_hudParallaxIgnore = Dvar_RegisterBool("cg_hudParallaxIgnore", true, dvarNone, "Keep the hud elements on the ignore list still, such as the hit marker");

        cg_hudParallaxViewRate = Dvar_RegisterFloat("cg_hudParallaxViewRate", -0.12f, -100.0f, 100.0f, dvarNone, "How much turning the view moves the hud, negative lags behind");
        cg_hudParallaxAnimRate = Dvar_RegisterFloat("cg_hudParallaxAnimRate", -1.5f, -100.0f, 100.0f, dvarNone, "How much camera animation moves the hud, negative lags behind");
        cg_hudParallaxLinearForward = Dvar_RegisterFloat("cg_hudParallaxLinearForward", 0.0f, 0.0f, 360.0f, dvarNone, "Degrees of pitch from a change in forward speed");
        cg_hudParallaxLinearSide = Dvar_RegisterFloat("cg_hudParallaxLinearSide", 0.0f, 0.0f, 360.0f, dvarNone, "Degrees of yaw from a change in sideways speed");
        cg_hudParallaxLinearUp = Dvar_RegisterFloat("cg_hudParallaxLinearUp", 1.0f, 0.0f, 360.0f, dvarNone, "Degrees of pitch from a change in vertical speed");
        cg_hudParallaxLinearMax = Dvar_RegisterFloat("cg_hudParallaxLinearMax", 40.0f, 0.01f, 100000.0f, dvarNone, "Largest speed change counted, in units per second");
        cg_hudParallaxLinearDecay = Dvar_RegisterFloat("cg_hudParallaxLinearDecay", 0.3f, 0.01f, 10.0f, dvarNone, "Seconds for a full speed change to fade out");
        cg_hudParallaxSmoothing = Dvar_RegisterFloat("cg_hudParallaxSmoothing", 7.0f, 0.01f, 1000.0f, dvarNone, "How fast the hud follows its target, per second");
        cg_hudParallaxMaxPitch = Dvar_RegisterFloat("cg_hudParallaxMaxPitch", 4.5f, 0.0f, 360.0f, dvarNone, "Largest vertical offset, in degrees");
        cg_hudParallaxMaxYaw = Dvar_RegisterFloat("cg_hudParallaxMaxYaw", 4.5f, 0.0f, 360.0f, dvarNone, "Largest horizontal offset, in degrees");
        cg_hudParallaxScale = Dvar_RegisterFloat("cg_hudParallaxScale", 0.75f, 0.0f, 100.0f, dvarNone, "Scale on the final offset");
        cg_hudParallaxSnapDistance = Dvar_RegisterFloat("cg_hudParallaxSnapDistance", 128.0f, 0.0f, 1000000.0f, dvarNone, "Camera move in one frame, in units, treated as a cut and not as motion");
        cg_hudParallaxBobPitch = Dvar_RegisterFloat("cg_hudParallaxBobPitch", 0.25f, 0.0f, 10.0f, dvarNone, "Degrees of pitch per unit of the view bob's height, so the hud sways with each step");
        cg_hudParallaxBobYaw = Dvar_RegisterFloat("cg_hudParallaxBobYaw", 0.1f, 0.0f, 10.0f, dvarNone, "Degrees of yaw per unit of the view bob's side motion");
        cg_hudParallaxSnapAngle = Dvar_RegisterFloat("cg_hudParallaxSnapAngle", 30.0f, 0.0f, 360.0f, dvarNone, "Camera turn in one frame not made by aiming, in degrees, treated as a cut and not as motion");

        hasRegisteredDvars = true;
    }

    void Install()
    {
        if (isInstalled || !iw4::baseReady())
        {
            return;
        }

        CG_Draw2D = reinterpret_cast<CG_Draw2D_t>(hook::Rebase(CG_Draw2DAddress));
        Menu_PaintViewport = reinterpret_cast<Menu_PaintViewport_t>(hook::Rebase(Menu_PaintViewportAddress));
        CG_DrawFullScreenUI = reinterpret_cast<CG_DrawFullScreenUI_t>(hook::Rebase(CG_DrawFullScreenUIAddress));
        ScrPlace_ApplyRectWithoutSplitScreenScaling = reinterpret_cast<ScrPlace_ApplyRect_t>(hook::Rebase(ScrPlace_ApplyRectWithoutSplitScreenScalingAddress));
        ScrPlace_ApplyX = reinterpret_cast<ScrPlace_ApplyCoord_t>(hook::Rebase(ScrPlace_ApplyXAddress));
        ScrPlace_ApplyY = reinterpret_cast<ScrPlace_ApplyCoord_t>(hook::Rebase(ScrPlace_ApplyYAddress));
        hudElemPlace = reinterpret_cast<HudElemPlace_t>(hook::Rebase(hudElemPlaceAddress));
        CG_ServerMaterialName = reinterpret_cast<CG_ServerMaterialName_t>(hook::Rebase(CG_ServerMaterialNameAddress));
        AnglesToAxis = reinterpret_cast<AnglesToAxis_t>(hook::Rebase(AnglesToAxisAddress));
        AxisToAngles = reinterpret_cast<AxisToAngles_t>(hook::Rebase(AxisToAnglesAddress));
        BG_CalculateViewMovement_VerticalBobFactor = reinterpret_cast<BobFactor_t>(hook::Rebase(BG_CalculateViewMovement_VerticalBobFactorAddress));
        BG_CalculateViewMovement_HorizontalBobFactor = reinterpret_cast<BobFactor_t>(hook::Rebase(BG_CalculateViewMovement_HorizontalBobFactorAddress));

        // Rect_ContainsPoint and the scroll slider keep the unhooked placement,
        // so mouse hit-testing stays where the cursor is.
        const void* const applyRectInner = reinterpret_cast<const void*>(hook::Rebase(ScrPlace_ApplyRectWithoutSplitScreenScalingAddress));

        const HookSite sites[] = {
            { Rect_ContainsPoint_ScrPlace_ApplyRectCall, callOpcode, ScrPlace_ApplyRectAddress, applyRectInner },
            { Scroll_Slider_SetThumbPos_ScrPlace_ApplyRectCall, callOpcode, ScrPlace_ApplyRectAddress, applyRectInner },
            { textX_floorfCalls[0], callOpcode, floorfAddress, reinterpret_cast<const void*>(&TextFloorX_Hook) },
            { textX_floorfCalls[1], callOpcode, floorfAddress, reinterpret_cast<const void*>(&TextFloorX_Hook) },
            { textX_floorfCalls[2], callOpcode, floorfAddress, reinterpret_cast<const void*>(&TextFloorX_Hook) },
            { textY_floorfCalls[0], callOpcode, floorfAddress, reinterpret_cast<const void*>(&TextFloorY_Hook) },
            { textY_floorfCalls[1], callOpcode, floorfAddress, reinterpret_cast<const void*>(&TextFloorY_Hook) },
            { textY_floorfCalls[2], callOpcode, floorfAddress, reinterpret_cast<const void*>(&TextFloorY_Hook) },
            { hudElemPlace_floorfCallX, callOpcode, floorfAddress, reinterpret_cast<const void*>(&HudElemFloorX_Hook) },
            { hudElemPlace_floorfCallY, callOpcode, floorfAddress, reinterpret_cast<const void*>(&HudElemFloorY_Hook) },
            { CG_Draw2dHudElems_hudElemPlaceCall, callOpcode, hudElemPlaceAddress, reinterpret_cast<const void*>(&HudElemPlace_Hook) },
            { ScrPlace_ApplyRectAddress, jumpOpcode, ScrPlace_ApplyRectWithoutSplitScreenScalingAddress, reinterpret_cast<const void*>(&ScrPlace_ApplyRect_Hook) },
            { ScrPlace_ApplyRectClamped_ScrPlace_ApplyRectWithoutSplitScreenScalingCall, callOpcode, ScrPlace_ApplyRectWithoutSplitScreenScalingAddress, reinterpret_cast<const void*>(&ScrPlace_ApplyRect_Hook) },
            { GetHudElemOrg_ScrPlace_ApplyXCall, callOpcode, ScrPlace_ApplyXAddress, reinterpret_cast<const void*>(&ScrPlace_ApplyX_Hook) },
            { GetHudElemOrg_ScrPlace_ApplyYCall, callOpcode, ScrPlace_ApplyYAddress, reinterpret_cast<const void*>(&ScrPlace_ApplyY_Hook) },
            { CG_Draw2D_Menu_PaintViewportCalls[0], callOpcode, Menu_PaintViewportAddress, reinterpret_cast<const void*>(&Menu_PaintViewport_Hook) },
            { CG_Draw2D_Menu_PaintViewportCalls[1], callOpcode, Menu_PaintViewportAddress, reinterpret_cast<const void*>(&Menu_PaintViewport_Hook) },
            { SCR_UpdateScreen_CG_DrawFullScreenUICall, callOpcode, CG_DrawFullScreenUIAddress, reinterpret_cast<const void*>(&CG_DrawFullScreenUI_Hook) },
            { R_RenderScene_CG_Draw2DCall, callOpcode, CG_Draw2DAddress, reinterpret_cast<const void*>(&CG_Draw2D_Hook) },
        };

        for (const HookSite& site : sites)
        {
            if (!BranchesTo(site))
            {
                return;
            }
        }

        std::uint8_t savedBytes[std::extent_v<decltype(sites)>][branchSize] = {};
        bool isSeated = true;

        for (std::size_t i = 0; i < std::extent_v<decltype(sites)>; ++i)
        {
            std::memcpy(savedBytes[i], reinterpret_cast<const void*>(hook::Rebase(sites[i].address)), branchSize);
            isSeated = hook::WriteRelative(sites[i].address, sites[i].opcode, reinterpret_cast<std::uintptr_t>(sites[i].replacement)) && isSeated;
        }

        if (!isSeated)
        {
            for (std::size_t i = 0; i < std::extent_v<decltype(sites)>; ++i)
            {
                hook::Write(sites[i].address, savedBytes[i], branchSize);
            }

            return;
        }

        isInstalled = true;
    }

    template <typename T>
    static void Put(unsigned char* dvar, T value)
    {
        if (dvar)
        {
            std::memcpy(dvar + dvarCurrent, &value, sizeof(value));
        }
    }

    static void ApplySettings()
    {
        const Settings& c = settings;
        // Bool dvars hold one byte at the value offset (DvarBool above).
        Put<std::uint8_t>(cg_hudParallax, c.enabled ? 1 : 0);
        Put<std::uint8_t>(cg_hudParallaxMenus, c.menus ? 1 : 0);
        Put<std::uint8_t>(cg_hudParallaxHudElems, c.hudElems ? 1 : 0);
        Put<std::uint8_t>(cg_hudParallaxUnanchored, c.unanchored ? 1 : 0);
        Put<std::uint8_t>(cg_hudParallaxIgnore, c.ignore ? 1 : 0);
        Put(cg_hudParallaxScale, c.scale);
        Put(cg_hudParallaxSmoothing, std::max(c.smoothing, 0.01f));
        Put(cg_hudParallaxMaxPitch, c.maxPitch);
        Put(cg_hudParallaxMaxYaw, c.maxYaw);
        Put(cg_hudParallaxViewRate, c.viewRate);
        Put(cg_hudParallaxAnimRate, c.animRate);
        Put(cg_hudParallaxBobPitch, c.bobPitch);
        Put(cg_hudParallaxBobYaw, c.bobYaw);
        Put(cg_hudParallaxLinearForward, c.linearForward);
        Put(cg_hudParallaxLinearSide, c.linearSide);
        Put(cg_hudParallaxLinearUp, c.linearUp);
        Put(cg_hudParallaxLinearMax, std::max(c.linearMax, 0.01f));
        Put(cg_hudParallaxLinearDecay, std::max(c.linearDecay, 0.01f));
        Put(cg_hudParallaxSnapDistance, c.snapDistance);
        Put(cg_hudParallaxSnapAngle, c.snapAngle);
    }

    void Frame()
    {
        if (!isInstalled)
        {
            return;
        }

        if (!hasRegisteredDvars)
        {
            RegisterDvars();
        }

        ApplySettings();
    }

    bool IsInstalled()
    {
        return isInstalled;
    }
}
