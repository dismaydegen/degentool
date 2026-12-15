#pragma once

#include <cstdint>

#include "addressing.hpp"

// ===========================================================================
//  ENGINE MAP - x64 iw4mp.exe (main-page bindings updated 2026-09-12)
// ===========================================================================
//
//  *** EVERY VALUE IN THIS FILE IS AN RVA, NOT A RUNTIME ADDRESS. ***
//
//  The x64 rebuild enabled ASLR (DYNAMIC_BASE + HIGH_ENTROPY_VA), so the
//  module base changes every launch. Resolve with iw4::va(rva) before you
//  dereference, call, or patch. See addressing.hpp for the full rationale.
//
//  2026-09-12: main-page and shared startup/playerdata bindings were matched
//  against OLD MCP :13337 and NEW MCP :13338. The updated dvar/data globals
//  moved by +0x2180; code addresses have individually verified deltas. Exact
//  byte guards were refreshed where relative displacements changed.
//  See notes/main-page-offset-port.md for the target hash, complete scope,
//  old/new address tables, and verification evidence. Derivation comments
//  below retain the original August image's addresses as historical evidence;
//  bindings outside that documented scope have not been ported by this update.
//
//  2026-10-02: the 44 main-page dvar globals were re-resolved from
//  iw4mpPREOCT (MCP :13338) to iw4mp 2.0.14 (MCP :13337) by name string ->
//  registrar call -> rax store. Unlike 09-12 there is no single delta:
//  cl/cg/bg/com globals moved +0x14CB00, renderer globals +0x31200, net_port
//  +0x31210. The main page's code/patch RVAs, byte guards and non-dvar data
//  (CG, clc_outgoingSequence, mouse_enable, playerdata, Com_Frame,
//  Cbuf_AddText, Dvar_FindVar/AddFlags, the mouse-fix call site, and the
//  server_command/sv_running bindings Unlock All uses) were ported the same
//  day by masked whole-function matching. Practice/predictedError* are NOT.
//  See notes/main-page-offset-port.md.
//
//  Everything here was re-derived from scratch during Phase 2 of the x64
//  migration by disassembling scratch/iw4mp_x64.exe with capstone/pefile -
//  the same method as notes/re-playbook.md, adapted for x64 (function map
//  from the .pdata exception directory, RIP-relative xrefs instead of x86's
//  absolute-immediate scans). Tooling: scratch/iw64.py, scratch/dvarfind.py,
//  scratch/dvarcheck.py. Full writeup: notes/phase2-results.md.
//
//  The pre-patch x86 values are NOT preserved here. They are all dead, and
//  keeping them would be actively dangerous now that offsets are RVAs added
//  to a runtime base - a stale x86 VA would resolve to a live but arbitrary
//  address instead of failing loudly. The old file (with its x86 derivation
//  comments, still useful as a roadmap of what each entry means) is in git
//  history and in the untouched x86 baseline at D:\DISMAY TOOL.
//
//  Confidence labels used below:
//    [verified]  - confirmed by disassembling THIS binary, with the evidence
//                  named in the comment.
//    [derived]   - computed from a [verified] anchor in this binary.
//    [unverified]- carried over structurally (e.g. a playerState_s field whose
//                  neighbours are all confirmed unchanged) but with no direct
//                  instruction in this binary pinning it down.
//    kUnresolved - deliberately NOT re-derived. Reads as a null pointer and
//                  every consumer guards on it. See addressing.hpp.
// ===========================================================================

namespace iw4 {
    namespace offsets {

        // -------------------------------------------------------------------
        //  dvar_t layout
        // -------------------------------------------------------------------
        // x86 had the current value at +0xC. On x64 the leading `const char*
        // name` doubled to 8 bytes and the value moved to +0x10.
        //
        // [verified] three independent consumers, one per value type:
        //   int   CL_ReadyToSendPacket @ 0x1400F75E4:
        //           mov rcx, [rip -> cl_maxpackets]
        //           idiv dword ptr [rcx + 0x10]      ; the Q3 1000/maxpackets gate
        //   float prediction-error decay @ 0x1400BDC04:
        //           movss xmm1, dword ptr [rax + 0x10]   ; cg_errordecay
        //   bool  r_filmUseTweaks consumer @ 0x140021262:
        //           cmp byte ptr [rax + 0x10], dil
        //
        // The surrounding layout is pinned too: several sites read
        // `[dvar+0xd]` as a byte (dvar_t::modified), which is only consistent
        // with  name(8) | flags(4) @+0x8 | type(1) @+0xC | modified(1) @+0xD |
        // pad(2) | current @+0x10  - i.e. exactly the x86 struct with a 64-bit
        // name pointer.
        //
        // Vec3 dvars share the same union slot, and on x64 that is [verified]
        // rather than assumed (it was an explicit open question in the x86
        // code - see the old comment on functions::SetDvarVec3). The filmtweak
        // tint consumer at 0x1400212CE-0x14002132E reads all three tints as
        // three contiguous dwords each:
        //     mov rcx, [rip -> r_filmTweakLightTint]
        //     mov eax, [rcx + 0x10]   -> shader param +0x250
        //     mov eax, [rcx + 0x14]   -> +0x254
        //     mov eax, [rcx + 0x18]   -> +0x258
        // ...repeated for MediumTint and DarkTint. So SetDvarVec3's three-float
        // write starting at +0x10 is exactly right.
        inline constexpr std::uintptr_t dvarFlags = 0x8;
        inline constexpr std::uintptr_t dvarType = 0xC;
        inline constexpr std::uintptr_t dvarModified = 0xD;
        inline constexpr std::uintptr_t dvarValue = 0x10;
        inline constexpr std::uintptr_t dvarLatchedValue = 0x20;

        // -------------------------------------------------------------------
        //  Dvar registrar functions
        // -------------------------------------------------------------------
        // [verified] by decoding the argument setup at the registration sites
        // below. Signature is unchanged from x86 apart from the ABI:
        //   Dvar_RegisterInt(const char* name /*rcx*/, int value /*edx*/,
        //                    int min /*r8d*/, int max /*r9d*/,
        //                    unsigned flags /*[rsp+0x20]*/,
        //                    const char* desc /*[rsp+0x28]*/)
        // e.g. cl_maxpackets @ 0x1400FB2E5: value 30, min 15, max 100, flags 0
        // - the same numbers the x86 build registered (notes/network-settings.md).
        //
        // Not currently called by this codebase: the tool only ever reads and
        // writes dvars that the engine already registered (confirmed by
        // grepping functions.cpp - there is no Dvar_Register* call site).
        // Kept as documentation of how the globals below were located.
        namespace registrar {
            inline constexpr std::uintptr_t Dvar_RegisterBool  = 0x284190;
            inline constexpr std::uintptr_t Dvar_RegisterEnum  = 0x284470;
            inline constexpr std::uintptr_t Dvar_RegisterFloat = 0x284570;
            inline constexpr std::uintptr_t Dvar_RegisterInt   = 0x2846A0;
            inline constexpr std::uintptr_t Dvar_RegisterVec3  = 0x284D60;
        }

        // snaps has no cached dvar_t**. Verified on MCP :13337, 2026-09-20:
        // registration at 0x1400FB668 discards the returned pointer. Resolve by
        // name and use Dvar_AddFlags with its existing flags to dirty userinfo
        // in the game thread's TLS. See notes/net-settings-implementation.md.
        namespace net_settings {
            inline constexpr std::uintptr_t Dvar_FindVar = 0x273BD0;
            inline constexpr unsigned char FindVarSignature[] = {
                0x48, 0x89, 0x5C, 0x24, 0x18, 0x57, 0x48, 0x83,
                0xEC, 0x20, 0x48, 0x89, 0x6C, 0x24, 0x30, 0x48,
                0x8B, 0xF9
            };
            inline constexpr std::uintptr_t Dvar_AddFlags = 0x2735D0;
            inline constexpr unsigned char AddFlagsSignature[] = {
                0x65, 0x4C, 0x8B, 0x04, 0x25, 0x58, 0x00, 0x00,
                0x00, 0x8B, 0x05, 0x89, 0x49, 0x9E, 0x08, 0x41,
                0xB9, 0x20, 0x00, 0x00, 0x00, 0x49, 0x8B, 0x04,
                0xC0, 0x42, 0x09, 0x14, 0x08, 0x09, 0x51, 0x08,
                0xC3
            };
        }

        // -------------------------------------------------------------------
        //  Cached dvar_t** globals
        // -------------------------------------------------------------------
        // All [verified] the same way and by the same script (scratch/dvarfind.py):
        //   name string in .rdata -> the `lea rcx, [rip+name]` that passes it as
        //   arg1 -> the `call <Dvar_Register*>` that consumes it -> the
        //   `mov [rip+global], rax` that stores the returned dvar_t*.
        //
        // IMPORTANT x64-only correction to the x86 recipe in re-playbook.md:
        // MSVC's scheduler routinely sinks a registration's store PAST the
        // `lea rcx` of the NEXT registration. "The next mov after the call" is
        // therefore wrong on x64 - the store has to be attributed by rax's
        // lifetime (first `mov [rip+X], rax` before any other call clobbers
        // rax). The first pass of this work used the naive rule and had four
        // different r_envMap* dvars all resolve to a single address; see the
        // r_envMap note further down, and notes/phase2-results.md.
        //
        // Every entry below was then cross-checked independently
        // (scratch/dvarcheck.py): each has exactly ONE store site, and at least
        // one consumer that loads the global and dereferences it at +0x10 with
        // an instruction of the right type (idiv/mov for int, movss for float,
        // cmp byte for bool). The two exceptions are called out inline.
        namespace dvar {
            // ---- network (safe online - see the scope note in CLAUDE.md) ----
            inline constexpr std::uintptr_t cl_maxpackets = 0xE51B08;
            inline constexpr std::uintptr_t cl_packetdup  = 0xE51B10;

            // ---- party/lobby (Host page - private/self-hosted match, per CLAUDE.md) ----
            // [verified] 2026-09-04 via dvarfind.py/dvarcheck.py (scratch/). Registrar
            // 0x1402846A0 == Dvar_RegisterInt above, exact match. 6 load sites, all `mov reg,
            // dword [rcx+0x10]` - textbook int dvar. Never wired to a feature before (checked
            // the x86 tool too - it didn't have one either, this is new, not a re-derivation).
            // Set to 1 so a self-hosted private match never waits on a player-count countdown
            // and never ends early for having "too few" players - the host alone is enough.
            inline constexpr std::uintptr_t party_minplayers = 0xE58488;

            // The two lobby countdown timers (x86-era research, notes/prematch-countdown.md,
            // default 5s + 10s = the classic 15s solo-lobby wait). [verified] 2026-09-04 same
            // method as party_minplayers - registrar matches Dvar_RegisterInt, consumers read
            // at +0x10. party_gameStartTimerLength's consumer does `imul ecx, [rax+0x10], 0x3E8`
            // (x1000, seconds -> ms), confirming it's a countdown length in seconds as expected.
            inline constexpr std::uintptr_t party_pregameStartTimerLength = 0xE58498;
            inline constexpr std::uintptr_t party_gameStartTimerLength    = 0xE58490;

            // ---- input ----
            inline constexpr std::uintptr_t sensitivity         = 0xE51B20;
            inline constexpr std::uintptr_t cl_mouseAccel       = 0xE51B30;
            inline constexpr std::uintptr_t m_filter            = 0xE51B60;
            inline constexpr std::uintptr_t cl_bypassMouseInput = 0x81AA50;
            inline constexpr std::uintptr_t cl_yawspeed         = 0x6CBDB0;
            inline constexpr std::uintptr_t cl_pitchspeed       = 0x6CBDB8;

            // ---- view / HUD ----
            inline constexpr std::uintptr_t cg_fov                = 0x809C78;
            inline constexpr std::uintptr_t cg_fovMin             = 0x809C80;
            inline constexpr std::uintptr_t cg_chatTime           = 0x809DA8;
            inline constexpr std::uintptr_t cg_drawCrosshair      = 0x809990;
            inline constexpr std::uintptr_t cg_scoreboardPingText = 0x80E5C0;
            inline constexpr std::uintptr_t cg_brass              = 0x809BB8;
            inline constexpr std::uintptr_t compassSize           = 0x5A9C70;
            // Radar icon sizes. [verified] 2026-10-06: the compass dvar registrar
            // (0x1400A6540) stores each Dvar_RegisterFloat (0x140274C20) result in
            // call order; compassSize lands on 0x5A9C70 above, the anchor. Friendly
            // width/height default 16.0 and are read by one helper (0x1400A7200)
            // that the friendly, enemy and sentry ping drawers all call; player
            // width/height default 18.75 (your own arrow, read at 0x1400A3C63).
            inline constexpr std::uintptr_t compassFriendlyWidth  = 0x5A9D28;
            inline constexpr std::uintptr_t compassFriendlyHeight = 0x5A9D30;
            inline constexpr std::uintptr_t compassPlayerWidth    = 0x5A9D38;
            inline constexpr std::uintptr_t compassPlayerHeight   = 0x5A9D40;
            inline constexpr float compassFriendlyDefault = 16.0f;
            inline constexpr float compassPlayerDefault   = 18.75f;
            inline constexpr std::uintptr_t cg_gun_x              = 0x5AF960;
            inline constexpr std::uintptr_t cg_gun_y              = 0x5AF968;
            inline constexpr std::uintptr_t cg_gun_z              = 0x5AF970;

            // cg_errordecay - the Q3 prediction-error decay rate. Not written by
            // the tool; see notes/save-load-position.md section 7 for why the
            // explicit predictedError clear is used instead of setting this.
            inline constexpr std::uintptr_t cg_errordecay = 0x6BAE30;

            // ---- frame pacing ----
            // Registered as an INT here (registrar 0x2846A0), same as x86.
            inline constexpr std::uintptr_t com_maxFPS = 0x1D260A8;

            // ---- view kick / bob (zeroed unconditionally at load) ----
            inline constexpr std::uintptr_t bg_viewKickScale  = 0x58D770;
            inline constexpr std::uintptr_t bg_viewKickMax    = 0x58D778;
            inline constexpr std::uintptr_t bg_viewKickMin    = 0x58D780;
            // bg_viewKickRandom and bg_viewBobLag are the only two dvars in this
            // file with no consumer that reads them back through the cached
            // global, so the +0x10 cross-check could not be applied. Their
            // REGISTRATION is unambiguous, and they sit at the expected slots in
            // a contiguous 8-byte-strided block with their confirmed siblings
            // (Scale/Max/Min at 0x43EAF0/AF8/B00, Random at 0x43EB08; BobMax at
            // 0x43EC20, BobLag at 0x43EC28). Risk if wrong is nil in practice:
            // these are write-only targets of the view-kick reduction, so a bad
            // address would just fail to reduce kick, not corrupt anything.
            inline constexpr std::uintptr_t bg_viewKickRandom = 0x58D788;
            inline constexpr std::uintptr_t bg_viewBobMax     = 0x58D8A0;
            inline constexpr std::uintptr_t bg_viewBobLag     = 0x58D8A8;

            // ---- movement feel ----
            inline constexpr std::uintptr_t player_backSpeedScale   = 0x43EA90;
            inline constexpr std::uintptr_t player_sprintSpeedScale = 0x43EAA8;

            // ---- renderer toggles ----
            inline constexpr std::uintptr_t r_detail    = 0x8CF7DB0;
            inline constexpr std::uintptr_t r_detailMap = 0x8CF78A8;
            inline constexpr std::uintptr_t r_fog       = 0x8CF7C08;
            inline constexpr std::uintptr_t r_drawSun   = 0x8CF7C30;
            inline constexpr std::uintptr_t fx_marks      = 0x1754E28;
            inline constexpr std::uintptr_t fx_drawClouds = 0x1754E88;

            // ---- filmtweak postFX presets (notes/filmtweak-visuals.md) ----
            inline constexpr std::uintptr_t r_filmUseTweaks             = 0x8CF7950;
            inline constexpr std::uintptr_t r_filmTweakEnable           = 0x8CF79F0;
            inline constexpr std::uintptr_t r_filmTweakBrightness       = 0x8CF7938;
            inline constexpr std::uintptr_t r_filmTweakContrast         = 0x8CF7AA8;
            inline constexpr std::uintptr_t r_filmTweakDesaturation     = 0x8CF7920;
            inline constexpr std::uintptr_t r_filmTweakDesaturationDark = 0x8CF79F8;
            // Vec3 dvars (registrar 0x284D60) - SetDvarVec3 writes 3 floats at +0x10.
            inline constexpr std::uintptr_t r_filmTweakDarkTint   = 0x8CF79C8;
            inline constexpr std::uintptr_t r_filmTweakMediumTint = 0x8CF7AB8;
            inline constexpr std::uintptr_t r_filmTweakLightTint  = 0x8CF7A88;
            inline constexpr std::uintptr_t r_brightness          = 0x8CC4660;

            // r_fullbright / r_lightMap - not written by any feature today, kept
            // as confirmed facts. See notes/filmtweak-visuals.md section 7: it is
            // r_fullbright 1 (Dullish only) that kills every filmtweak preset,
            // which is why "safe Dullish" below fakes the look via the light-grid
            // and primary-light tweaks instead of touching r_fullbright.
            inline constexpr std::uintptr_t r_fullbright = 0x8CF78C8;
            inline constexpr std::uintptr_t r_lightMap   = 0x8CF7A70;

            // ---- "safe Dullish" (notes/dullish-bug-and-f9-maxgfx-plan.md) ----
            inline constexpr std::uintptr_t r_primaryLightUseTweaks             = 0x8CC4610;
            inline constexpr std::uintptr_t r_primaryLightTweakDiffuseStrength  = 0x8CC46D0;
            inline constexpr std::uintptr_t r_primaryLightTweakSpecularStrength = 0x8CC46D8;
            inline constexpr std::uintptr_t r_lightGridEnableTweaks     = 0x8CC4840;
            inline constexpr std::uintptr_t r_lightGridUseTweakedValues = 0x8CC4958;
            inline constexpr std::uintptr_t r_lightGridIntensity        = 0x8CC4838;
            inline constexpr std::uintptr_t r_lightGridContrast         = 0x8CC4940;

            // ---- F10 "max beauty" preset (notes/f9-max-graphics-preset.md) ----
            inline constexpr std::uintptr_t r_dof_enable  = 0x8CC4590;
            inline constexpr std::uintptr_t r_dof_farBlur = 0x8CC46B8;
            inline constexpr std::uintptr_t r_glow_allowed               = 0x8CC4818;
            inline constexpr std::uintptr_t r_glowTweakEnable            = 0x8CC4568;
            inline constexpr std::uintptr_t r_glowTweakRadius0           = 0x8CC4640;
            inline constexpr std::uintptr_t r_glowTweakBloomIntensity0   = 0x8CC45E0;
            inline constexpr std::uintptr_t r_glowTweakBloomCutoff       = 0x8CC45A8;
            inline constexpr std::uintptr_t r_glowTweakBloomDesaturation = 0x8CC4618;
            inline constexpr std::uintptr_t r_specularColorScale         = 0x8CC4968;
            inline constexpr std::uintptr_t r_picmip                     = 0x8CC47A8;

            // r_envMap* - REGISTERED BUT NOT CACHED. [verified] negative result:
            // all four are registered (Dvar_RegisterFloat @ 0x14002EA9E, EAD5,
            // EB04, EB34) but the returned dvar_t* is discarded - the next
            // instruction that touches rax is the following registration's call,
            // so there is no cached dvar_t** global to write through at all.
            // (re-playbook.md section 5 already notes this happens - `rate`,
            // `snaps` and `cl_packetdup` were the x86 examples.)
            //
            // The x86 build's values for these were almost certainly wrong too:
            // they were produced by the naive "next mov after the call" rule,
            // and r_envMapMaxIntensity's old value (0x69549F4) is a visible
            // outlier against the tight 0x695Dxxx cluster every other renderer
            // dvar sat in - the classic signature of a misattributed store.
            //
            // Left unresolved rather than guessed. If the F10 preset needs these,
            // the correct route is Cbuf_AddText("r_envMapMinIntensity 0.4") -
            // they are plain non-cheat floats, so the console path works.
            inline constexpr std::uintptr_t r_envMapMinIntensity = iw4::kUnresolved;
            inline constexpr std::uintptr_t r_envMapMaxIntensity = iw4::kUnresolved;
            inline constexpr std::uintptr_t r_envMapExponent     = iw4::kUnresolved;
            inline constexpr std::uintptr_t r_envMapSunIntensity = iw4::kUnresolved;

            // ---- misc ----
            inline constexpr std::uintptr_t net_port    = 0x67BD5D0;
            inline constexpr std::uintptr_t g_knockback = 0x1867850;
        }

        // -------------------------------------------------------------------
        //  Persistent player data (matched against both MCP executables).
        //  See notes/killstreak-port.md for the x86/x64 correspondence and ABI.
        // -------------------------------------------------------------------
        namespace playerdata {
            inline constexpr std::uintptr_t GetStatsSource = 0x1F73C0;
            inline constexpr std::uintptr_t GetDef = 0x26FC50;
            inline constexpr std::uintptr_t InitLookup = 0x270360;
            inline constexpr std::uintptr_t ParsePath = 0x2707A0;
            inline constexpr std::uintptr_t SetField = 0x1F86B0;
            inline constexpr std::uintptr_t MarkModified = 0x1F9E30;
            // Numeric profile fields and rank-table lookup. These functions were
            // individually matched in the new executable; code did not move by a
            // uniform delta even though the underlying stats globals moved +0x2180.
            inline constexpr std::uintptr_t GetType = 0x270170;
            inline constexpr std::uintptr_t GetInt = 0x270060;
            inline constexpr std::uintptr_t GetBool = 0x26FFA0;
            inline constexpr std::uintptr_t GetShort = 0x270240;
            inline constexpr std::uintptr_t SetInt = 0x270EC0;
            inline constexpr std::uintptr_t SetBool = 0x270A00;
            inline constexpr std::uintptr_t SetShort = 0x271140;
            inline constexpr std::uintptr_t StringTable_GetAsset = 0x26F920;
            inline constexpr std::uintptr_t StringTable_Lookup = 0x26F990;

            // Exact bytes from the new IDB; RIP-relative displacements are ASLR-independent.
            inline constexpr unsigned char GetStatsSourceSignature[] = {
                0x45, 0x33, 0xD2, 0x48, 0x63, 0xC2, 0x48, 0x69,
                0xD0, 0x10, 0x40, 0x00, 0x00, 0x4C, 0x8D, 0x0D,
                0x6C, 0x04, 0xB3, 0x01, 0x45, 0x8B, 0xC2, 0x49,
                0x8D, 0x41, 0x04, 0x48, 0x03, 0xC2, 0x46, 0x38,
                0x84, 0x0A, 0x00, 0x20, 0x00, 0x00, 0x4C, 0x0F,
                0x45, 0xC0, 0x4D, 0x85, 0xC0, 0x75, 0x0A
            };
            inline constexpr unsigned char GetDefSignature[] = {
                0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x74,
                0x24, 0x10, 0x57, 0x48, 0x83, 0xEC, 0x30, 0x8B,
                0xFA, 0x48, 0x8B, 0xF1, 0xE8, 0x87, 0x32, 0x00,
                0x00, 0x48, 0x8B, 0x58, 0x10, 0x44, 0x8B, 0x4B
            };
            inline constexpr unsigned char InitLookupSignature[] = {
                0x48, 0x8D, 0x41, 0x48, 0x48, 0x89, 0x0A, 0x48,
                0x89, 0x42, 0x08, 0x33, 0xC0, 0x48, 0x89, 0x42,
                0x10, 0xC3
            };
            inline constexpr unsigned char ParsePathSignature[] = {
                0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x6C,
                0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x48,
                0x89, 0x7C, 0x24, 0x20, 0x41, 0x56, 0x48, 0x83,
                0xEC, 0x20, 0x4D, 0x8B, 0xF1, 0x41, 0x8B, 0xE8
            };
            inline constexpr unsigned char SetFieldSignature[] = {
                0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x6C,
                0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x57,
                0x48, 0x83, 0xEC, 0x20, 0x49, 0x8B, 0xD9, 0x49,
                0x8B, 0xF0, 0x48, 0x8B, 0xEA, 0x48, 0x8B, 0xF9
            };
            inline constexpr unsigned char MarkModifiedSignature[] = {
                0x48, 0x63, 0xC1, 0x48, 0x69, 0xC8, 0x10, 0x40,
                0x00, 0x00, 0x48, 0x8D, 0x05, 0x00, 0xFA, 0xB2,
                0x01, 0xC6, 0x04, 0x01, 0x01, 0xC3
            };
            inline constexpr unsigned char GetIntSignature[] = {
                0x48, 0x8B, 0x41, 0x08, 0x44, 0x8B, 0x51, 0x10,
                0x4C, 0x8B, 0x0A, 0x83, 0x38, 0x00, 0x75, 0x32,
                0x43, 0x0F, 0xB6, 0x14, 0x0A
            };
            inline constexpr unsigned char GetTypeSignature[] = {
                0x48, 0x8B, 0x41, 0x08, 0x48, 0x63, 0x08, 0x83,
                0xF9, 0x09, 0x77, 0x2B, 0x48, 0x8D, 0x15, 0x7D,
                0xFE, 0xD8, 0xFF, 0x8B, 0x8C, 0x8A, 0xAC, 0x01,
                0x27, 0x00, 0x48, 0x03, 0xCA, 0xFF, 0xE1
            };
            inline constexpr unsigned char GetBoolSignature[] = {
                0x44, 0x8B, 0x41, 0x10, 0x41, 0xB9, 0x01, 0x00,
                0x00, 0x00, 0x48, 0x8B, 0x02, 0x41, 0x8B, 0xC8,
                0x83, 0xE1, 0x07, 0x41, 0xD3, 0xE1, 0x41, 0x8B,
                0xC8, 0x48, 0xC1, 0xE9, 0x03, 0x0F, 0xB6, 0x0C,
                0x01, 0x44, 0x84, 0xC9, 0x0F, 0x95, 0xC0, 0xC3
            };
            inline constexpr unsigned char GetShortSignature[] = {
                0x44, 0x8B, 0x41, 0x10, 0x4C, 0x8B, 0x0A, 0x41,
                0x8D, 0x40, 0x01, 0x42, 0x0F, 0xB6, 0x04, 0x08,
                0x43, 0x0F, 0xB6, 0x14, 0x08, 0x66, 0xC1, 0xE0,
                0x08, 0x66, 0x0B, 0xC2, 0xC3
            };
            inline constexpr unsigned char SetIntSignature[] = {
                0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x6C,
                0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x57,
                0x48, 0x83, 0xEC, 0x20, 0x41, 0x8B, 0xD9, 0x49,
                0x8B, 0xF8, 0x48, 0x8B, 0xF2, 0x48, 0x8B, 0xE9
            };
            inline constexpr unsigned char SetBoolSignature[] = {
                0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x6C,
                0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x57,
                0x48, 0x83, 0xEC, 0x20, 0x41, 0x0F, 0xB6, 0xE9,
                0x49, 0x8B, 0xF8, 0x48, 0x8B, 0xDA, 0x48, 0x8B,
                0xF1
            };
            inline constexpr unsigned char SetShortSignature[] = {
                0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x6C,
                0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x57,
                0x48, 0x83, 0xEC, 0x20, 0x41, 0x0F, 0xB7, 0xD9,
                0x49, 0x8B, 0xF8, 0x48, 0x8B, 0xF2, 0x48, 0x8B,
                0xE9
            };
            inline constexpr unsigned char StringTable_GetAssetSignature[] = {
                0x40, 0x53, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x8B,
                0xDA, 0x48, 0x8B, 0xD1, 0xB9, 0x25, 0x00, 0x00,
                0x00, 0xE8, 0xAA, 0xDE, 0xEB, 0xFF, 0x48, 0x89,
                0x03, 0x48, 0x83, 0xC4, 0x20, 0x5B, 0xC3
            };
            inline constexpr unsigned char StringTable_LookupSignature[] = {
                0x48, 0x89, 0x6C, 0x24, 0x18, 0x56, 0x57, 0x41,
                0x56, 0x48, 0x83, 0xEC, 0x20, 0x45, 0x8B, 0xF1,
                0x49, 0x8B, 0xE8, 0x8B, 0xF2, 0x48, 0x8B, 0xF9
            };
        }

        // -------------------------------------------------------------------
        //  Hooked engine functions
        // -------------------------------------------------------------------
        // Com_Frame() - the per-frame driver, called once per rendered frame
        // from 0x1401F3DE0. [verified] beyond doubt: this function contains the
        // engine's own FPS limiter, and it matches the x86 postmortem in
        // functions::paceFrame instruction for instruction -
        //   0x1401F3FF3  mov ecx, [rax+0x10]   ; com_maxfps value
        //   0x1401F4017  mov eax, 0x3E8        ; 1000
        //   0x1401F401D  idiv ecx              ; msec per frame
        //   0x1401F4050  call 0x1402A6D20      ; Sys_Milliseconds
        //   0x1401F4073  mov ecx, esi          ; 1
        //   0x1401F4075  call 0x1402090C0      ; Sys_Sleep(1)  (jmp to the Sleep import)
        //   0x1401F407A  jmp back to the sample
        //   0x1401F407C  mov [rip+...], eax    ; baseline = observed time, not
        //                                      ; advanced by a period - the exact
        //                                      ; "overruns are never made up" bug
        //                                      ; paceFrame was written to replace.
        // The game's per-frame IDirect3DDevice9::EndScene call. iw4mp calls EndScene
        // from exactly three sites (every `call/jmp [reg+150h]` in .text, any encoding):
        //   0x140050318  render backend frame (sub_140050060: draws the views and the
        //                2D layer, then EndScene on dx.device, clears the in-scene flag)
        //   0x14006567E  GPU flush (Issue / EndScene / GetData), renderer init + map loads
        //   0x140033B7A  error path, ends a scene left open
        // The menu is drawn for the first one only (hooks::EndScene). Verified on the
        // Steam build 2026-10-19 with REA/IDA; the signature covers
        // `mov rcx, [dx.device]` / `mov rax, [rcx]` / `call [rax+150h]`.
        inline constexpr std::uintptr_t EndScenePerFrameCall = 0x5030E;
        inline constexpr std::uintptr_t EndScenePerFrameReturn = 0x5031E;
        inline constexpr unsigned char EndScenePerFrameSignature[16] = {
            0x48, 0x8B, 0x0D, 0xDB, 0x7A, 0xCA, 0x08, 0x48,
            0x8B, 0x01, 0xFF, 0x90, 0x50, 0x01, 0x00, 0x00
        };

        inline constexpr std::uintptr_t Com_Frame = 0x1F3970;
        inline constexpr unsigned char Com_FrameSignature[16] = {
            0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x6C,
            0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x57
        };

        // The `Sys_Sleep(1)` inside that limiter, used only as a fallback when
        // the Com_Frame hook cannot be installed. x86 patched `6A 01` (push 1)
        // to `6A 00`; the x64 equivalent is `mov ecx, esi` (8B CE, esi == 1) at
        // 0x1401F4073, which becomes `xor ecx, ecx` (33 C9) - same length, same
        // effect (Sleep(0) instead of Sleep(1), so the limiter lands on its
        // millisecond boundary instead of a millisecond past it). [verified] by
        // reading the bytes at the site.
        inline constexpr std::uintptr_t comFrameSleepArg = 0x1F3B63;
        inline constexpr unsigned char comFrameSleepArgOriginal[2] = { 0x8B, 0xCE };
        inline constexpr unsigned char comFrameSleepArgPatched[2]  = { 0x33, 0xC9 };

        // 1000Hz Mouse Fix. [verified] 2026-09-04 by a raw byte scan of .text for every
        // `FF 15 <disp32>` (call qword ptr [rip+disp32]) targeting SetThreadExecutionState's
        // IAT slot (found via the import table, RVA 0x3613D8) - exactly ONE call site in the
        // whole binary, at RVA 0x2A90C8. Confirmed by argument, not just uniqueness: the
        // instruction immediately before is `mov ecx, 2` (x64 ABI first-int-arg register),
        // matching ES_DISPLAY_REQUIRED - the same argument the x86 site's `push 2` used. The
        // function's own prologue saves 4 incoming args to non-volatile registers
        // (r14/ebp/rsi/r15), the shape of WndProc(hwnd, msg, wParam, lParam), consistent with
        // "calls this unconditionally on every window message" from the x86-era research.
        //
        // x86 patched `6A 02` (push 2) + `FF 15 <abs32>` (call [imm32]) as one 8-byte NOP
        // block. x64's argument load (`mov ecx, 2`, 5 bytes, separate instruction) is a dead
        // register write with no side effects if left alone, so only the 6-byte call itself
        // needs NOPing here - smaller patch, same effect.
        inline constexpr std::uintptr_t setThreadExecutionStateCallSite = 0x2993E8;
        inline constexpr unsigned char setThreadExecutionStateCallOriginal[6] = {
            0xFF, 0x15, 0x0A, 0x80, 0x0B, 0x00
        };
        inline constexpr unsigned char setThreadExecutionStateCallPatched[6] = {
            0x90, 0x90, 0x90, 0x90, 0x90, 0x90
        };

        // CL_DrawStretchPicPhysical - the low-level 2D UI quad draw, hooked only
        // to recolor the menu's fullscreen background quad.
        //
        // NOT RE-DERIVED. It has no name string in the binary (retail build, no
        // asserts), and unlike every other item here there is no behavioural
        // anchor to scan for - it is an ordinary 10-argument draw call among
        // thousands. Finding it would need either the pre-patch x86 binary to
        // diff against (Steam overwrote it, no backup exists - see the phase 0
        // notes) or a live graphics trace. The plan lists it as Tier 0 item 3
        // and explicitly optional; hooks::Setup already treats a failed hook as
        // non-fatal, and the guard below turns it into a clean skip.
        inline constexpr std::uintptr_t CL_DrawStretchPicPhysical = iw4::kUnresolved;

        // -------------------------------------------------------------------
        //  Console
        // -------------------------------------------------------------------
        // Cbuf_AddText(int localClientNum /*ecx*/, const char* text /*rdx*/).
        // [verified] - the body parses the "P0 "/"p0 " local-client prefix
        // (cmp dl,0x70 / 0x50 then cmp cl,0x30), indexes a 16-byte cmd_text_t
        // array with `shl r10, 4`, and appends with the classic overflow check
        // (`cmp eax, [r10+8]` maxsize vs `[r10+0xc]` cursize). 44 call sites,
        // including `xor ecx,ecx; lea rdx,"exec default_mp.cfg\n"; call` at
        // 0x1401F5199 and the vid_restart/snd_restart pair at 0x1401F5F78.
        inline constexpr std::uintptr_t Cbuf_AddText = 0x1E6500;
        inline constexpr unsigned char Cbuf_AddTextSignature[12] = {
            0x48, 0x89, 0x5C, 0x24, 0x08, 0x57, 0x48, 0x83,
            0xEC, 0x20, 0x8B, 0xF9
        };

        // Verified against iw4mpPREOCT 2026-09-18 (notes/server-command-port.md);
        // ported to iw4mp 2.0.14 (MCP :13337) 2026-10-02 by 100% masked alignment.
        namespace server_command {
            // void(int clientNum /*ecx*/, int commandType /*edx*/, const char* /*r8*/).
            // -1 broadcasts; other indices become svs.clients + index * clientStride.
            // This wrapper supplies "%s" to the variadic SV_SendServerCommand.
            inline constexpr std::uintptr_t SV_GameSendServerCommand = 0x222030;
            inline constexpr unsigned char SendSignature[] = {
                0x83, 0xF9, 0xFF, 0x75, 0x11, 0x4D, 0x8B, 0xC8,
                0x33, 0xC9, 0x4C, 0x8D, 0x05, 0x3F, 0x5F, 0x1A,
                0x00, 0xE9, 0xFA, 0x9D, 0x00, 0x00, 0x48, 0x63,
                0xC1, 0x4D, 0x8B, 0xC8, 0x48, 0x69, 0xC8, 0xB0,
                0x67, 0x0A, 0x00, 0x48, 0x8D, 0x05, 0x36, 0xB1,
                0x21, 0x03, 0x48, 0x03, 0xC8, 0x4C, 0x8D, 0x05,
                0x1C, 0x5F, 0x1A, 0x00, 0xE9, 0xD7, 0x9D, 0x00,
                0x00
            };

            inline constexpr std::uintptr_t clients = 0x343D190;
            inline constexpr std::uintptr_t clientCount = 0x343D188;
            inline constexpr std::uintptr_t clientStride = 0xA67B0;
            inline constexpr std::uintptr_t reliableSequence = 0x20E70;
            inline constexpr std::uintptr_t reliableAcknowledge = 0x20E74;
            // The formatted sender's broadcast loop pins the count, array,
            // connected-state threshold (4), and stride used by the queue.
            inline constexpr std::uintptr_t BroadcastSite = 0x22BEBD;
            inline constexpr unsigned char BroadcastSignature[] = {
                0x8B, 0x05, 0xC5, 0x12, 0x21, 0x03, 0x48, 0x8D,
                0x1D, 0xC6, 0x12, 0x21, 0x03, 0x85, 0xC0, 0x7E,
                0x27, 0x66, 0x90, 0x83, 0x3B, 0x04, 0x7C, 0x13,
                0x4C, 0x8B, 0xC6, 0x8B, 0xD5, 0x48, 0x8B, 0xCB,
                0xE8, 0x5E, 0xE8, 0xFF, 0xFF, 0x8B, 0x05, 0xA0,
                0x12, 0x21, 0x03, 0xFF, 0xC7, 0x48, 0x81, 0xC3,
                0xB0, 0x67, 0x0A, 0x00, 0x3B, 0xF8, 0x7C, 0xDB
            };
            // SV_AddServerCommand checks sequence - acknowledge and state 5
            // before accepting commandType 0. Guard its exact field accesses.
            inline constexpr std::uintptr_t AddCommand = 0x22A740;
            inline constexpr unsigned char AddCommandSignature[] = {
                0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x74,
                0x24, 0x10, 0x57, 0x48, 0x83, 0xEC, 0x40, 0x48,
                0x8B, 0xD9, 0x49, 0x8B, 0xF0, 0x8B, 0x89, 0x70,
                0x0E, 0x02, 0x00, 0x8B, 0xFA, 0x8B, 0xC1, 0x2B,
                0x83, 0x74, 0x0E, 0x02, 0x00, 0x83, 0xF8, 0x40,
                0x7D, 0x09, 0x83, 0x3B, 0x05
            };

            inline constexpr std::uintptr_t sv_running = 0x1D26590;
            inline constexpr std::uintptr_t RunningRegistration = 0x1F470F;
            inline constexpr unsigned char RunningRegistrationSignature[] = {
                0x33, 0xD2, 0x48, 0x8D, 0x0D, 0xB0, 0x2A, 0x18,
                0x00, 0x41, 0xB8, 0x00, 0x20, 0x00, 0x00, 0xE8,
                0x1D, 0x01, 0x08, 0x00, 0x45, 0x33, 0xC0, 0x48,
                0x89, 0x05, 0x63, 0x1E, 0xB3, 0x01
            };
        }

        // -------------------------------------------------------------------
        //  Client-side cg state
        // -------------------------------------------------------------------
        // CG - the address of cg.predictedPlayerState (a playerState_s at
        // offset 0 of the client game struct), the client-side prediction copy
        // the renderer reads from every frame.
        //
        // [verified] three independent field matches at this base:
        //   CG+0x10  otherFlags : `test dword [rip -> CG+0x10], 0x800` at
        //            0x140081957 - 0x800 is OTHER_FLAG_SPECTATING, exactly the
        //            constant the x86 map recorded for this field.
        //   CG+0xB0  eFlags     : `test dword [rip -> CG+0xB0], 0xC00` at
        //            0x1400BDC7A - the same mask BG_PlayerStateToEntityState
        //            applies to ps.eFlags via `test dword [rcx+0xb0], 0xc00`.
        //   CG+0x1C  origin     : three consecutive floats subtracted as a
        //            position triple at 0x1400815CD/DE/E6.
        inline constexpr std::uintptr_t CG = 0x5C34A0;
        inline constexpr std::uintptr_t CG_OTHER_FLAGS = CG + 0x10;
        inline constexpr std::int32_t OTHER_FLAG_SPECTATING = 0x800;
        inline constexpr std::int32_t OTHER_FLAG_ISINGAME   = 0x1000;

        // cg.predictedPlayerState.origin. [derived] from the confirmed CG base
        // plus playerState_s::origin at +0x1C, which is itself [verified] in
        // this binary (TeleportPlayer writes exactly there - see practice::ps).
        // READ-ONLY: see notes/save-load-position.md section 3 for why writing
        // the client prediction copy is pointless (it is rebuilt every frame).
        inline constexpr std::uintptr_t predictedPlayerStateOrigin = CG + 0x1C;

        // cg.predictedErrorTime (int) and cg.predictedError[3] (floats) - the
        // Q3-lineage prediction-error state that makes a server-side teleport
        // LOOK like a slide instead of a cut (notes/save-load-position.md §7).
        //
        // [verified] independently at BOTH decay/accumulate sites, which agree:
        //   0x1400BDC0E  sub edx, [rip -> 0x477B80]        ; t = cg.time - errTime
        //   0x1400BDC36  mulss xmm0, [rip -> 0x477B84]     ; VectorMA(origin, f, err)
        //   0x1400BDC3E  mulss xmm1, [rip -> 0x477B88]
        //   0x1400BDC46  mulss xmm2, [rip -> 0x477B8C]
        //   0x1400BDC74  mov [rip -> 0x477B80], ebp        ; else errTime = 0
        //   0x1400E272F  sub eax, [rip -> 0x477B80]        ; second site, same globals
        //   0x1400E277E  mov [rip -> 0x477B80], eax        ; errTime = cg.time
        //
        // NOTE these are deliberately NOT expressed as CG + 0x3340/0x3344 the
        // way the x86 map did. The real x64 deltas are CG + 0x3360 / +0x3364:
        // cg_s grew by 0x20 between playerState_s and predictedError (pointer
        // fields), so assuming the x86 relative offset would have been wrong by
        // 32 bytes. Deriving them independently is what caught that.
        inline constexpr std::uintptr_t predictedErrorTime = 0x477B80;
        inline constexpr std::uintptr_t predictedError     = 0x477B84;

        // The local client number, used to index g_entities / level.clients.
        //
        // [derived] playerState_s::clientNum at ps+0x104 within the confirmed CG
        // base (0x474820 + 0x104 = 0x474924). Corroborated by use: the engine
        // reads this global with `movsxd` as an array index at 82 sites.
        //
        // CAVEAT, PLEASE READ - this is not necessarily the same global the x86
        // build used (its `hostId` at 0xAB5DDC lived in a different struct, and
        // no equivalent could be pinned down here). cg.predictedPlayerState
        // follows whoever you are currently *viewing*, so during a killcam or
        // while spectating this can report the spectated player's number rather
        // than your own. For the host of a private match, standing on your own
        // feet, it is your client number - which is the only situation the
        // practice-mode features are in scope for anyway (CLAUDE.md). The Host
        // page's Practice Debug panel prints this live; confirm it reads your
        // own slot before trusting save/load. See notes/phase2-results.md.
        inline constexpr std::uintptr_t hostId = CG + 0x104;

        // -------------------------------------------------------------------
        //  Network readout
        // -------------------------------------------------------------------
        // clc.netchan.outgoingSequence. [verified] in CL_ReadyToSendPacket, the
        // same function that gates on cl_maxpackets:
        //   0x1400F75C7  movsxd rdx, [rip -> 0xC397E8]
        //   0x1400F75CE  dec rdx
        //   0x1400F75D1  and rdx, rcx                ; (seq-1) & PACKET_MASK
        //   0x1400F75D4  lea rcx, [rdx+rdx*2]        ; *3 (12-byte outPacket_t)
        //   0x1400F75DF  sub r8d, [rdx+rcx*4]        ; now - outPackets[i].realtime
        // Diffing it once/sec gives the real measured outgoing packet rate -
        // see notes/network-settings.md and notes/net-settings-implementation.md.
        inline constexpr std::uintptr_t clc_outgoingSequence = 0xD88468;

        // [verified] The byte IN_MouseMove checks each frame before doing raw-input capture
        // and cursor recentring (0 = release to ImGui, 1 = engine captures). Found via the
        // `in_mouse` registrar (VA 0x1402A12A0): two separate writes inside that function
        // resolve to the same target address once the RIP-relative offset is computed
        // correctly, which is itself confirmation this is the right byte.
        inline constexpr std::uintptr_t mouse_enable = 0x67B8175;

        // ===================================================================
        //  NOT RE-DERIVED - see notes/phase2-results.md
        // ===================================================================
        // Everything below belongs to features outside the Phase 2 tier list
        // (lobby/party helpers, weapon-name and menu-string patching)
        // or could not be pinned down safely. They read
        // as null via iw4::va() and every consumer guards on it, so the feature
        // is inert rather than writing to an arbitrary address.
        //
        // These were all raw absolute writes into .data on x86. Re-deriving
        // them needs the same string/xref work as the rest, and several (the
        // 0x33BDxxxx/0x2516xxxx menu-string and weapon-attachment writes in
        // functions.cpp) target addresses that were not even inside the old
        // module - they are runtime heap/fastfile allocations, so they cannot
        // be expressed as RVAs at all and need a different approach entirely.
        inline constexpr std::uintptr_t G_LOBBYDATA    = iw4::kUnresolved;
        inline constexpr std::uintptr_t PARTYSESSION_P = iw4::kUnresolved;
        inline constexpr std::uintptr_t cg_inKillcam  = iw4::kUnresolved;
        inline constexpr std::uintptr_t fog_color_live   = iw4::kUnresolved;
        inline constexpr std::uintptr_t fog_color_target = iw4::kUnresolved;
        inline constexpr std::uintptr_t SecondaryRightGunMagAmmo  = iw4::kUnresolved;
        inline constexpr std::uintptr_t PrimNade  = iw4::kUnresolved;
        inline constexpr std::uintptr_t StunNade  = iw4::kUnresolved;

        // ===================================================================
        //  Practice mode / movement (Host page - PRIVATE MATCH ONLY)
        // ===================================================================
        // Scope reminder (CLAUDE.md): everything in this namespace is
        // offline / self-hosted private-lobby use only. It is not re-derived
        // here to enable anything new - these are the same features that
        // already existed and worked before the x64 patch.
        //
        // Headline finding: playerState_s is byte-for-byte UNCHANGED between
        // the x86 and x64 builds. That is not an assumption - every field the
        // tool uses was re-confirmed against this binary independently (see
        // each entry), which makes sense: playerState_s is the network-
        // serialised snapshot struct and contains no pointers to widen.
        // gentity_s DID change (0x274 -> 0x298) and gclient_s DID change
        // (0x366C -> 0x3678), because those do contain pointers.
        namespace practice {
            // level.clients - the global POINTER to the gclient_s array.
            // [verified] every consumer treats it as a qword pointer and adds a
            // client offset to it, e.g.
            //   0x14016D7CE  mov rax, [rip -> 0x1864EA0] ; then add rax, 0x311c
            //   0x140188039  mov rax, [rip -> 0x1864EA0] ; cmp [rbx+rax+0x3148], 2
            //   0x140163010  mov r8,  [rip -> 0x1864EA0] ; imul rbx, rsi, 0x298
            // Read the pointer at runtime; never hardcode the array it holds.
            inline constexpr std::uintptr_t level_clients_ptr = 0x1864EA0;

            // sizeof(gclient_s). [verified] twice over:
            //   - 24 `imul reg, reg, 0x3678` stride sites, all resolving against
            //     level.clients above (the majority-vote technique from
            //     re-playbook.md section 4);
            //   - decisively, a memset of one client at 0x140195E91:
            //       add rbp, [rip -> level.clients]
            //       xor edx, edx
            //       mov rcx, rbp
            //       mov r8d, 0x3678          ; <- sizeof(gclient_s), literally
            //   - and the matching magic-number division (movabs rax,
            //     0x9665EE14DB2283E5; imul; sar 0xd) used to turn a gclient_s*
            //     back into a client index.
            // Was 0x366C on x86; grew by 0xC.
            inline constexpr std::uintptr_t gclientSize = 0x3678;

            // playerState_s begins at offset 0 of gclient_s (NOT +0x1B8 - that
            // was the original save/load bug, see notes/save-load-position.md §1).
            namespace ps {
                // [verified] TeleportPlayer writes the origin triple here:
                //   0x1401A0292  mov [r9+0x1c], eax
                //   0x1401A0299  mov [r9+0x20], eax
                //   0x1401A02A3  mov [r9+0x24], eax
                // (r9 = ent->client). Same offset as x86.
                inline constexpr std::uintptr_t origin = 0x1C;

                // [verified] in THIS binary, twice - an upgrade on x86, where
                // this was only IW4x-derived until live testing confirmed it:
                //   SetClientViewAngle @ 0x1401971B4 writes the triple:
                //     movss [rbx+0x10c], xmm8 / mov [rbx+0x110] / mov [rbx+0x114]
                //   BG_PlayerStateToEntityState @ 0x14008AC86 copies
                //     ps.viewangles (+0x10C/0x110/0x114) into es.apos.trBase.
                inline constexpr std::uintptr_t viewangles = 0x10C;

                // [unverified] in this binary, exactly as on x86 - no
                // instruction was found that pins ps.velocity down directly.
                //
                // Carried over on structural grounds, which are strong here:
                // every other playerState_s field the tool touches was
                // re-confirmed at its x86 offset in this binary (origin +0x1C,
                // pm_flags +0xC, delta_angles +0x60, eFlags +0xB0, viewangles
                // +0x10C, proneDirection +0x160, sess +0x311C), so the struct
                // layout is unchanged and +0x28 carries the same confidence it
                // had on x86 - where the zero-velocity toggle was confirmed
                // working live on 2026-09-03.
                //
                // Only written when the optional "Zero Velocity on Load" toggle
                // is on, and only 12 bytes inside a struct the tool already
                // writes to, so the blast radius if it is wrong is contained.
                inline constexpr std::uintptr_t velocity = 0x28;

                // [verified] xor dword [reg+0xB0], 2 (EF_TELEPORT_BIT) at
                // exactly 4 sites binary-wide - the identical count and offset
                // the x86 build had. Recorded for reference; TeleportPlayer
                // toggles it internally, the tool never writes it.
                inline constexpr std::uintptr_t eFlags = 0xB0;

                // Give Ammo fields, re-derived 2026-09-04. [unverified] in THIS binary - carried
                // over on the same structural grounds as ps::velocity above (playerState_s is
                // confirmed unchanged elsewhere; the field itself was not independently
                // re-confirmed by disassembly here). Derivation: the x86 tool's giveAmmo() used
                // absolute addresses (not struct offsets) into the static gclient array at
                // 0x1B0E140 - subtracting that base turns each into a playerState_s-relative
                // offset, which - since the struct hasn't moved - should apply unchanged here.
                // Low risk either way: a plain data write, only fired on the "Give Ammo" button
                // click, not automatic.
                inline constexpr std::uintptr_t ammoSecondaryReserve     = 0x2DC; // x86 0x1B0E41C
                inline constexpr std::uintptr_t ammoPrimaryReserve       = 0x2EC; // x86 0x1B0E42C
                inline constexpr std::uintptr_t ammoSecondaryLeftMag     = 0x354; // x86 0x1B0E494
                inline constexpr std::uintptr_t ammoSecondaryRightMag    = 0x358; // x86 0x1B0E498
                inline constexpr std::uintptr_t ammoPrimaryNade          = 0x360; // x86 0x1B0E4A0
                inline constexpr std::uintptr_t ammoPrimaryMag           = 0x36C; // x86 0x1B0E4AC
                inline constexpr std::uintptr_t ammoStunNade             = 0x378; // x86 0x1B0E4B8
            }

            // gclient_s::flags. [verified] by its bitfield usage - `or dword
            // [rax+0x3394], 8` / `and dword [rax+0x3394], 0xFFFFFFF7` /
            // `and ..., 0xFFFFFFFB` / `or ..., 4` across 18 sites. Bit
            // semantics confirmed by 0x140192C80:
            //   test byte [rax+0x3394], 3     ; CF_BIT_NOCLIP|CF_BIT_UFO
            //   cmp dword [rax+0x311c], 1     ; sess.sessionState
            //   ...  -> entityState contents = 0x2000000 (non-solid)
            // i.e. noclip and UFO together make you non-solid, which is exactly
            // the CF_BIT_NOCLIP = 1 / CF_BIT_UFO = 2 layout from the x86 map.
            // Same offset as x86.
            inline constexpr std::uintptr_t gclientFlags = 0x3394;
            inline constexpr std::int32_t CF_BIT_NOCLIP = 1;

            // sess.sessionState, at the start of the sess block. [verified]
            // 0x140163852/6B/8B write 1/2/3 into [rbx+0x311c] in the same
            // function that XORs EF_TELEPORT_BIT at [rbx+0xB0]. Same as x86,
            // and it confirms sizeof(playerState_s) is still 0x311C.
            inline constexpr std::uintptr_t sessionState = 0x311C;

            // g_entities. [verified] by the majority-vote stride scan: 0x298 is
            // the dominant `imul reg,reg,imm32` stride in the binary (461 sites,
            // the same profile 0x274/506 had on x86), and 273 of those resolve
            // against this base. Corroborated by locality - the g_* server dvar
            // globals (e.g. g_knockback 0x1867850) sit in the same block.
            inline constexpr std::uintptr_t g_entities  = 0x18679C0;
            inline constexpr std::uintptr_t gentitySize = 0x298;

            // gentity_s fields, all [verified] inside TeleportPlayer:
            //   +0x100 r.isLinked  : cmp byte [rbx+0x100], 0 before the relink
            //   +0x138 r.currentOrigin : written from ps.origin at the end
            //   +0x144 r.currentAngles : pitch zeroed when tagInfo == 0
            //   +0x158 client (gclient_s*) : mov r9, [rcx+0x158]
            //   +0x228 tagInfo    : cmp qword [rbx+0x228], 0   (was +0x214 on
            //                       x86 - this one MOVED, it is a pointer now)
            // Recorded for reference; the tool only needs `client` indirectly.
            inline constexpr std::uintptr_t entIsLinked      = 0x100;
            inline constexpr std::uintptr_t entCurrentOrigin = 0x138;
            inline constexpr std::uintptr_t entClient        = 0x158;

            // TeleportPlayer(gentity_s* ent /*rcx*/, const float* origin /*rdx*/,
            //                const float* angles /*r8*/)
            //
            // [verified] - found by the same EF_TELEPORT_BIT encoding scan that
            // found it on x86 (`xor dword [reg+0xB0], 2`, 4 hits binary-wide),
            // then identified among those 4 by arity: this is the only one that
            // consumes a third argument (r8, forwarded to SetClientViewAngle).
            // The body matches the x86 breakdown in notes/save-load-position.md
            // section 3 step for step:
            //   ps.origin = origin                 ; [r9+0x1c/0x20/0x24]
            //   ps.origin[2] += 1.0                ; the Z-nudge
            //   ps.eFlags ^= 2                     ; EF_TELEPORT_BIT, XOR not set
            //   SetClientViewAngle(ent, angles)    ; call 0x140196EF0
            //   if (!ent->tagInfo) ent->r.currentAngles[0] = 0
            //   BG_PlayerStateToEntityState(...)   ; call 0x14008AC00
            //   ent->r.currentOrigin = ps.origin
            //   if (ent->r.isLinked) SV_LinkEntity(ent)  ; tail jmp 0x1402324C0
            //
            // The other 3 XOR sites, for the record: 0x140196E70 is
            // SetPlayerOrigin (2 args, no angles), 0x1401963F0 is a big
            // client-spawn routine, 0x140163820 is a sessionState setter.
            inline constexpr std::uintptr_t TeleportPlayer = 0x1A0280;
            // Guard every call with this. The first 16 bytes of the function:
            //   push rbx / sub rsp,0x20 / mov eax,[rdx] / mov rbx,rcx
            //   mov r9,[rcx+0x158]
            inline constexpr unsigned char TeleportPlayerSignature[16] = {
                0x40, 0x53, 0x48, 0x83, 0xEC, 0x20, 0x8B, 0x02,
                0x48, 0x8B, 0xD9, 0x4C, 0x8B, 0x89, 0x58, 0x01
            };

            // ---------------------------------------------------------------
            //  Depatch Bounces / Depatch Elevators
            // ---------------------------------------------------------------
            // [verified] 2026-09-04, independently re-checked against both
            // binaries after a pre-patch iw4mp.exe was recovered (speedrun
            // folder copy) - see notes/bounce-elevator-x64.md for the full
            // derivation and notes/GROK-START-HERE.md's history. Confirmed
            // by direct byte read at these RVAs against the live x64 binary,
            // not assumed from the x86 site alone:
            //
            //   elevators (PM_CorrectAllSolid, x86 0x471329 `74 42` je)
            //     RVA 0x8FA98: `0F 84 AD 00 00 00` (jz rel32, 6 bytes - grew
            //     from the x86 2-byte je because the field before it widened).
            //     Depatch `E9 AE 00 00 00 90` (jmp rel32 + pad nop) lands on
            //     the identical target address as the original jz - the rel32
            //     is +1 relative to the original encoding only because a 5-byte
            //     JMP's own end-of-instruction is one byte earlier than the
            //     6-byte JZ's, not a different target.
            //
            //   bounces (end of PM_StepSlideMove, x86 0x4736E2 `75 14` jne)
            //     site1 RVA 0x95F79: `75 0E` jne -> normal depatch `90 90`,
            //                                    -> easy depatch `74 0E` (je)
            //     site2 RVA 0x95F87: `76 35` jbe -> easy depatch `EB 35` (jmp)
            //     (x64 flips jne->jbe here vs x86's jne->jne on both sites -
            //     comiss vs the old fcom/test-ah encoding has different flag
            //     polarity, not a different branch structure.)
            //
            // Same scope as always: Host-only / private-match / offline. A
            // client-side byte patch does not survive a dedicated server's
            // own movement correction, online or off.
            inline constexpr std::uintptr_t elevatorPatchSite  = 0x8FA98;
            inline constexpr std::uintptr_t bouncePatchSite    = 0x95F79;
            inline constexpr std::uintptr_t bouncePatchSiteAlt = 0x95F87;
        }
    }

    // Backwards-compatible alias for the dvar value offset. Kept because a lot
    // of call sites read `iw4::pointers::Dvar`; it is the SAME constant as
    // iw4::offsets::dvarValue, and it is an offset WITHIN dvar_t, not an RVA -
    // never pass it through iw4::va().
    namespace pointers {
        inline constexpr std::uintptr_t Dvar = offsets::dvarValue;
    }
}
