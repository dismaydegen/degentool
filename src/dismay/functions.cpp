#include "functions.hpp"
#include <climits>


#define WIN32_LEAN_AND_MEAN
#include <Windows.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include "../../ext/imgui/imgui.h"
#include "../menu/gui.hpp"
#include "../game/offsets.hpp"
#include "../game/playerdata.hpp"
#include "../game/profile_stats.hpp"
#include "../game/profile_unlocks.hpp"
#include "../game/profile_gold_deagle.hpp"
#include "../game/iw4structs.hpp"
#include "../game/functions.hpp"
#include "../game/iron_sight.hpp"
#include "../game/red_dot.hpp"
#include "../game/campaign_model.hpp"
#include "../game/iw4hooks.h"
#include "../menu/pages/pages.hpp"
#include "../menu/pages/page_main.hpp"

static std::atomic<bool> g_featureWorkerStop{ true };
static std::thread g_featureWorker;

static void syncGameMouseCapture() noexcept
{
	// mouse_enable is re-derived and verified for x64 - see offsets.hpp. Guarded
	// rather than assumed: if a future patch moves it, this silently no-ops
	// instead of writing to the wrong address.
	if (!iw4::resolved(iw4::offsets::mouse_enable))
		return;

	*iw4::ptr<BYTE>(iw4::offsets::mouse_enable) = gui::open ? 0 : 1;
}

namespace functions {

	void syncImGuiMouseDrawCursor() noexcept
	{
		if (!ImGui::GetCurrentContext())
			return;
		ImGuiIO& io = ImGui::GetIO();
		io.WantCaptureKeyboard = gui::open;
		io.MouseDrawCursor = gui::open;
	}

	void handleMouseCursor()
	{
		syncGameMouseCapture();
		syncImGuiMouseDrawCursor();
	}

	// ---- dvar access ---------------------------------------------------------------
	//
	// IMPORTANT: these take an RVA from iw4::offsets::dvar, not a runtime address.
	// The x64 binary has ASLR, so every offset in this codebase is base-relative and
	// has to be resolved through iw4::va() - which is done here, once, rather than at
	// every one of the ~60 call sites. Passing a raw address in would be a bug.
	//
	// Two levels of null-safety, both of which matter now:
	//   - an UNRESOLVED dvar (one Phase 2 did not re-derive, e.g. r_envMap*) makes
	//     iw4::va() return 0, so we bail before dereferencing;
	//   - a resolved global can still legitimately hold nullptr before the engine
	//     has run that subsystem's registration.
	//
	// The value offset within dvar_t is +0x10 on x64 (was +0xC on x86) - see the
	// derivation on iw4::offsets::dvarValue.
	static std::uintptr_t resolveDvar(std::uintptr_t dvarRva) noexcept
	{
		const std::uintptr_t global = iw4::va(dvarRva);
		if (!global)
		{
			return 0;
		}
		return *reinterpret_cast<std::uintptr_t*>(global); // dvar_t** -> dvar_t*
	}

	void SetDvarInt(std::uintptr_t dvarRva, int value)
	{
		const std::uintptr_t dvar = resolveDvar(dvarRva);
		if (!dvar)
		{
			return;
		}
		*reinterpret_cast<int*>(dvar + iw4::offsets::dvarValue) = value;
	}
	void SetDvarFloat(std::uintptr_t dvarRva, float value)
	{
		const std::uintptr_t dvar = resolveDvar(dvarRva);
		if (!dvar)
		{
			return;
		}
		*reinterpret_cast<float*>(dvar + iw4::offsets::dvarValue) = value;
	}
	// Vector dvar writer - see notes/filmtweak-visuals.md §0.3/§3. Same cached dvar_t**
	// dereference and same value offset as the scalars, just three contiguous floats.
	//
	// The x86 version of this comment flagged the three-floats-at-the-value-offset layout
	// as "standard across the Quake3-descended family, but unverified against this binary".
	// It is now [verified] on x64: the filmtweak shader-param builder at 0x1400212CE reads
	// each of the three r_filmTweak*Tint dvars as dwords at exactly +0x10/+0x14/+0x18.
	// See the dvarValue derivation in offsets.hpp.
	void SetDvarVec3(std::uintptr_t dvarRva, const float value[3])
	{
		const std::uintptr_t dvar = resolveDvar(dvarRva);
		if (!dvar)
		{
			return;
		}
		float* const dst = reinterpret_cast<float*>(dvar + iw4::offsets::dvarValue);
		dst[0] = value[0];
		dst[1] = value[1];
		dst[2] = value[2];
	}
	static int ReadDvarInt(std::uintptr_t dvarRva)
	{
		const std::uintptr_t dvar = resolveDvar(dvarRva);
		if (!dvar)
		{
			return 0;
		}
		return *reinterpret_cast<int*>(dvar + iw4::offsets::dvarValue);
	}
	static float ReadDvarFloat(std::uintptr_t dvarRva)
	{
		const std::uintptr_t dvar = resolveDvar(dvarRva);
		if (!dvar)
		{
			return 0.0f;
		}
		return *reinterpret_cast<float*>(dvar + iw4::offsets::dvarValue);
	}
	// The local client number. See the CAVEAT on iw4::offsets::hostId: on x64 this is
	// cg.predictedPlayerState.clientNum, which follows whoever you are currently
	// viewing, so it can report a spectated player during a killcam. Returns -1 when
	// unresolved or unavailable; every caller already treats a negative id as "no".
	int getHostId() noexcept
	{
		const int* const hostid = iw4::ptr<int>(iw4::offsets::hostId);
		if (!hostid)
		{
			return -1;
		}
		return *hostid;
	}
	namespace {
		bool g_hasSavedPracticePosition = false;
		float g_savedPracticeOrigin[3] = { 0.f, 0.f, 0.f };
		float g_savedPracticeAngles[3] = { 0.f, 0.f, 0.f };
		std::atomic<bool> g_practiceLoadPending{ false };

		// Prediction-error-clear watchdog (Com_Frame hook, main thread only - plain state is
		// fine). See applyPendingPracticeTeleport and notes/save-load-position.md section 7.
		// A blind fixed frame count was tried first and still showed a slide: at high render FPS
		// (this tool routinely runs 250-1000+) vs a much lower server tick rate, the corrected
		// snapshot that actually creates cg.predictedError can arrive well after a handful of
		// render frames have already passed, so a short countdown can expire before there's
		// anything to clear yet. Instead, watch cg.predictedPlayerState.origin (known-good offset,
		// read-only) until it actually reads back at the target position - that's direct proof the
		// corrected snapshot landed - then clear a few more frames for safety and stop.
		bool g_practiceClearingPredictionError = false;
		int g_practiceClearSafetyFrames = 0;  // hard cap so this can never clear forever
		int g_practiceClearExtraFrames = 0;   // frames still cleared after we see it land

		// x64 has one calling convention - the __cdecl that used to be here described an
		// x86-only convention. Argument mapping under the MS x64 ABI, confirmed against
		// the disassembly of TeleportPlayer: ent in RCX, origin in RDX, angles in R8.
		using TeleportPlayerFn = void(*)(void* ent, const float* origin, const float* angles);

		// Checked once (static local init is lazy and thread-safe); a Steam update that moves
		// TeleportPlayer must never be allowed to fire a call through the stale address.
		// iw4::signatureMatches also returns false for an unresolved offset and swallows an
		// access violation, so this can never fault on a bad address either.
		bool teleportPlayerSignatureOk() noexcept
		{
			using namespace iw4::offsets::practice;
			static const bool ok = iw4::signatureMatches(
				TeleportPlayer, TeleportPlayerSignature, sizeof(TeleportPlayerSignature));
			return ok;
		}

		// The host's own gentity_s. TeleportPlayer takes the entity, not the gclient - see
		// notes/save-load-position.md section 3 for why the client struct alone isn't enough.
		void* getLocalGEntity() noexcept
		{
			using namespace iw4::offsets::practice;
			const int hostId = getHostId();
			if (hostId < 0)
			{
				return nullptr;
			}
			const std::uintptr_t entities = iw4::va(g_entities);
			if (!entities)
			{
				return nullptr;
			}
			return reinterpret_cast<void*>(entities + static_cast<std::uintptr_t>(hostId) * gentitySize);
		}
	}

	void savePracticePosition() noexcept
	{
		using namespace iw4::offsets::practice;
		void** const clientsGlobal = iw4::ptr<void*>(level_clients_ptr);
		auto* clients = clientsGlobal ? *clientsGlobal : nullptr;
		const int hostId = getHostId();
		if (!clients || hostId < 0)
		{
			return;
		}
		const auto base = reinterpret_cast<std::uintptr_t>(clients)
			+ static_cast<std::uintptr_t>(hostId) * gclientSize;
		std::memcpy(g_savedPracticeOrigin, reinterpret_cast<void*>(base + ps::origin), sizeof(g_savedPracticeOrigin));
		std::memcpy(g_savedPracticeAngles, reinterpret_cast<void*>(base + ps::viewangles), sizeof(g_savedPracticeAngles));
		g_hasSavedPracticePosition = true;
	}

	void requestPracticeLoad() noexcept
	{
		if (g_hasSavedPracticePosition)
		{
			g_practiceLoadPending.store(true, std::memory_order_release);
		}
	}

	// Must only be called from the Com_Frame hook (main thread) - TeleportPlayer mutates live
	// server state and racing it from the feature worker thread is exactly how the old F6/F7
	// implementation's postmortem-adjacent bugs happened. See CLAUDE.md's threading rule.
	void applyPendingPracticeTeleport() noexcept
	{
		if (!g_practiceLoadPending.exchange(false, std::memory_order_acq_rel))
		{
			return;
		}
		if (!teleportPlayerSignatureOk())
		{
			return;
		}
		void* ent = getLocalGEntity();
		if (!ent)
		{
			return;
		}
		reinterpret_cast<TeleportPlayerFn>(iw4::va(iw4::offsets::practice::TeleportPlayer))(
			ent, g_savedPracticeOrigin, g_savedPracticeAngles);

		// TeleportPlayer does not touch velocity - momentum carries through by design (confirmed
		// live 2026-09-03: loading mid-fall carries fall speed and can kill you on landing).
		// Opt-in toggle, off by default, since preserved momentum is arguably useful for bounce
		// practice - see notes/save-load-position.md.
		if (vars::zeroVelocityOnLoad)
		{
			using namespace iw4::offsets::practice;
			void** const clientsGlobal = iw4::ptr<void*>(level_clients_ptr);
			auto* clients = clientsGlobal ? *clientsGlobal : nullptr;
			const int hostId = getHostId();
			if (clients && hostId >= 0)
			{
				const auto base = reinterpret_cast<std::uintptr_t>(clients)
					+ static_cast<std::uintptr_t>(hostId) * gclientSize;
				const float zero[3] = { 0.f, 0.f, 0.f };
				std::memcpy(reinterpret_cast<void*>(base + ps::velocity), zero, sizeof(zero));
			}
		}

		// The teleport itself is correct at this point (position, angles, velocity), but the
		// client still fades a leftover prediction error (cg.predictedError) toward zero over
		// cg_errordecay ms, which is what makes the load look like a slide instead of a cut. That
		// error is only created once the corrected snapshot is applied client-side, which can be
		// several render frames away - see clearPendingPracticePredictionError for why this is a
		// watchdog rather than a fixed countdown.
		g_practiceClearingPredictionError = true;
		g_practiceClearSafetyFrames = 120; // generous hard cap even against a slow server tick rate
		g_practiceClearExtraFrames = 0;
	}

	// Called every frame from the Com_Frame hook, unconditionally - cheap no-op once inactive.
	// See applyPendingPracticeTeleport and notes/save-load-position.md §7.
	void clearPendingPracticePredictionError() noexcept
	{
		if (!g_practiceClearingPredictionError)
		{
			return;
		}

		float* const err = iw4::ptr<float>(iw4::offsets::predictedError);
		int* const errTime = iw4::ptr<int>(iw4::offsets::predictedErrorTime);
		const float* const cgOriginPtr = iw4::ptr<const float>(iw4::offsets::predictedPlayerStateOrigin);
		if (!err || !errTime || !cgOriginPtr)
		{
			g_practiceClearingPredictionError = false;
			return;
		}

		err[0] = 0.f;
		err[1] = 0.f;
		err[2] = 0.f;
		*errTime = 0;

		// cg.predictedPlayerState.origin actually reading back at the target is direct proof the
		// corrected snapshot has landed client-side (this render frame rate can be far higher than
		// the server tick rate, so a fixed frame count can't reliably bracket that arrival). Epsilon
		// is generous: TeleportPlayer's own +1.0 Z-nudge plus a tick or two of gravity before the
		// countdown notices both fall well inside it.
		constexpr float kLandedEpsilon = 8.0f;
		const float* const cgOrigin = cgOriginPtr;
		bool landed = true;
		for (int i = 0; i < 3; ++i)
		{
			const float delta = cgOrigin[i] - g_savedPracticeOrigin[i];
			if (delta > kLandedEpsilon || delta < -kLandedEpsilon)
			{
				landed = false;
				break;
			}
		}

		if (landed)
		{
			// Keep clearing a handful of frames past the landing in case a second small correction
			// wave follows, then stop - don't run this forever, it would blunt normal net-jitter
			// smoothing for everything else.
			if (++g_practiceClearExtraFrames >= 5)
			{
				g_practiceClearingPredictionError = false;
			}
		}
		else if (--g_practiceClearSafetyFrames <= 0)
		{
			g_practiceClearingPredictionError = false; // safety valve - never clear indefinitely
		}
	}

	// ---- O/P tap-move (elevator wait-bind workaround) -----------------------------
	//
	// `+moveleft; wait 1; -moveleft` is the classic single-frame nudge used to set up an
	// elevator clip-up, but `wait` in a bind is sv_cheats-gated here and not available even
	// offline on this install. Sending +moveleft/-moveleft as console commands directly
	// (bypassing `wait`) fires correctly but produces no movement - this build appears to
	// sample movement from raw key state, not the console-command path. So instead this
	// synthesizes the user's real bound strafe keys (A/D) via SendInput - indistinguishable
	// from an actual keypress to whatever input path the game uses. A/D still work completely
	// normally for real play; this only adds a synthetic press+release pulse on O/P.
	//
	// Real-key guard: if the user is genuinely still physically holding A/D when the synthetic
	// pulse would end, the release is skipped so a real hold is never cut short - the eventual
	// real key-up handles that correctly on its own.
	namespace {
		std::atomic<bool> g_elevatorTapLeftPending{ false };
		std::atomic<bool> g_elevatorTapRightPending{ false };
		// Main-thread-only state (Com_Frame hook) - see the threading rule in CLAUDE.md.
		// 0 = not currently held; otherwise the GetTickCount64() timestamp the pulse started.
		ULONGLONG g_elevatorTapLeftStartMs = 0;
		ULONGLONG g_elevatorTapRightStartMs = 0;
		// Snapshot of GetAsyncKeyState taken BEFORE the synthetic press, not after - checking
		// after would just detect our own synthetic press (SendInput updates the same global
		// key state GetAsyncKeyState reads).
		bool g_elevatorTapLeftRealKeyWasDown = false;
		bool g_elevatorTapRightRealKeyWasDown = false;
		// Wall-clock hold, roughly how far each tap moves you (a real key held this long).
		// Tune this single constant for more/less distance per tap.
		constexpr ULONGLONG kElevatorTapHoldMs = 5;

		// The user's real bound strafe keys, confirmed 2026-09-04 - hardcoded rather than a
		// vars:: setting since this is a single fixed workaround, not a general remap feature.
		constexpr WORD kMoveLeftKey = 'A';
		constexpr WORD kMoveRightKey = 'D';

		void SendVirtualKeyEvent(WORD vk, bool down) noexcept
		{
			INPUT input{};
			input.type = INPUT_KEYBOARD;
			input.ki.wVk = vk;
			input.ki.dwFlags = down ? 0 : KEYEVENTF_KEYUP;
			SendInput(1, &input, sizeof(INPUT));
		}
	}

	void requestElevatorTapLeft() noexcept
	{
		g_elevatorTapLeftPending.store(true, std::memory_order_release);
	}
	void requestElevatorTapRight() noexcept
	{
		g_elevatorTapRightPending.store(true, std::memory_order_release);
	}

	// Must only be called from the Com_Frame hook (main thread) - matches the threading rule
	// for every other engine-touching call in this file, even though SendInput itself is a
	// plain Win32 call rather than an engine one; keeping it on one thread avoids any doubt.
	// Releases whichever key was pressed >= kElevatorTapHoldMs ago (real-key guard permitting)
	// before considering a new tap. A tap already pending or active is not retriggered by
	// holding O/P down longer, since the request is edge-detected once per physical press in
	// handleHotkeys() below.
	void applyPendingElevatorTaps() noexcept
	{
		const ULONGLONG now = GetTickCount64();

		if (g_elevatorTapLeftStartMs != 0)
		{
			if (now - g_elevatorTapLeftStartMs >= kElevatorTapHoldMs)
			{
				// Checking GetAsyncKeyState HERE (after our own synthetic press already set it)
				// would always read "down" regardless of the user's real hand - SendInput
				// updates the same global state this function reads, so that check could never
				// tell the two apart. The snapshot taken before the press is what's real.
				if (!g_elevatorTapLeftRealKeyWasDown)
				{
					SendVirtualKeyEvent(kMoveLeftKey, false);
				}
				g_elevatorTapLeftStartMs = 0;
			}
		}
		else if (g_elevatorTapLeftPending.exchange(false, std::memory_order_acq_rel))
		{
			g_elevatorTapLeftRealKeyWasDown = (GetAsyncKeyState(kMoveLeftKey) & 0x8000) != 0;
			SendVirtualKeyEvent(kMoveLeftKey, true);
			g_elevatorTapLeftStartMs = now;
		}

		if (g_elevatorTapRightStartMs != 0)
		{
			if (now - g_elevatorTapRightStartMs >= kElevatorTapHoldMs)
			{
				if (!g_elevatorTapRightRealKeyWasDown)
				{
					SendVirtualKeyEvent(kMoveRightKey, false);
				}
				g_elevatorTapRightStartMs = 0;
			}
		}
		else if (g_elevatorTapRightPending.exchange(false, std::memory_order_acq_rel))
		{
			g_elevatorTapRightRealKeyWasDown = (GetAsyncKeyState(kMoveRightKey) & 0x8000) != 0;
			SendVirtualKeyEvent(kMoveRightKey, true);
			g_elevatorTapRightStartMs = now;
		}
	}

	void fuckTheSunAway() noexcept
	{
		if (vars::noSun)
		{
			SetDvarInt(iw4::offsets::dvar::r_drawSun, 1);
		}
		else
		{
			SetDvarInt(iw4::offsets::dvar::r_drawSun, 0);
		}
	}
	void fuckTheCrosshairAway() noexcept
	{
		// Same toggle as DrawCrosshairOverlay: custom crosshair on => hide engine crosshair.
		const int want = vars::enableCrosshair ? 0 : 1;
		if (want == ReadDvarInt(iw4::offsets::dvar::cg_drawCrosshair))
			return;
		// SetDvarInt already no-ops on an unresolved offset or a null dvar_t*, so the
		// explicit pointer check the x86 version did here is now redundant.
		SetDvarInt(iw4::offsets::dvar::cg_drawCrosshair, want);
	}
	void clearGlass() noexcept
	{
		if (!vars::clearGlass)
		{

			Cbuf_AddText(0, "glass_angular_vel 5 35;glass_edge_angle 5 10;glass_fall_delay 0.2 0.9;glass_fall_gravity 800;glass_fall_ratio 1.5 3;glass_fringe_maxcoverage 0.2;glass_fringe_maxsize 150;glass_fx_chance 0.25;glass_hinge_friction 50;glass_linear_vel 200 400;glass_max_pieces_per_frame 100;glass_max_shatter_fx_per_frame 6;glass_physics_chance 0.15;glass_physics_maxdist 512;glass_shard_maxsize 300;glass_shattered_scale 48;glass_trace_interval 100");
		}
		else
		{
			Cbuf_AddText(0, "glass_angular_vel 180 180;glass_edge_angle 5 10;glass_fall_delay 0 0;glass_fall_gravity 800;glass_fall_ratio 0 0;glass_fringe_maxcoverage 0;glass_fringe_maxsize 0;glass_fx_chance 0;glass_hinge_friction 0;glass_linear_vel 10000 10000;glass_max_pieces_per_frame 1;glass_max_shatter_fx_per_frame 1;glass_physics_chance 0;glass_physics_maxdist 0;glass_shard_maxsize 1;glass_shattered_scale 999999;glass_trace_interval 1");
		}
	}
	void sendNoCamo() noexcept
	{
		if (vars::drawCamo)
		{
			SetDvarInt(iw4::offsets::dvar::r_detail, 1);
			SetDvarInt(iw4::offsets::dvar::r_detailMap, 1);
		}
		else
		{
			SetDvarInt(iw4::offsets::dvar::r_detail, 0);
			SetDvarInt(iw4::offsets::dvar::r_detailMap, 0);
		}
	}
	void sendNoFog() noexcept
	{
		if (vars::drawFog)
		{
			SetDvarInt(iw4::offsets::dvar::r_fog, 1);
			SetDvarInt(iw4::offsets::dvar::fx_drawClouds, 1);
		}
		else
		{
			SetDvarInt(iw4::offsets::dvar::r_fog, 0);
			SetDvarInt(iw4::offsets::dvar::fx_drawClouds, 0); // basically more fog.
		}
	}
	void sendNoBullets() noexcept
	{
		if (vars::drawBullets)
		{
			SetDvarInt(iw4::offsets::dvar::cg_brass, 1); // bullet casings ejected from the gun
			SetDvarInt(iw4::offsets::dvar::fx_marks, 1); // bullet impact decals
		}
		else
		{
			SetDvarInt(iw4::offsets::dvar::cg_brass, 0);
			SetDvarInt(iw4::offsets::dvar::fx_marks, 0);
		}
	}
	// ---- Filmtweak visual presets -------------------------------------------------
	//
	// See notes/filmtweak-visuals.md. F8 cycles through fixed postFX color-grade presets.
	// Pure aesthetics - brightness/contrast/saturation/tint only, no gameplay effect.
	//
	// r_filmUseTweaks is owned entirely by this function ("Off" forces it off explicitly) -
	// a second writer risks forcing it on before a neutral "Off" write lands, which
	// white-screens the game with no way to clear it except a restart.
	namespace {
		struct FilmtweakPreset {
			const char* name;
			bool enabled;
			float brightness, contrast, desaturation, desaturationDark;
			float darkTint[3], lightTint[3], mediumTint[3];
		};

		// Values are a starting point from public CoD4 promod configs, not this-binary-verified
		// beyond the dvar name strings themselves - tune by eye once live.
		// Fullbright is not auto-paired with any preset (tried forcing "Super" for
		// Cool/Contrast, looked bad) - stays fully user-controlled; see notes/filmtweak-visuals.md.
		constexpr FilmtweakPreset kFilmtweakPresets[] = {
			{ "Off",           false, 0.f,   0.f,  0.f, 0.f, {1.f,1.f,1.f},       {1.f,1.f,1.f},        {1.f,1.f,1.f} },
			{ "Cinematic",     true,  0.10f, 1.5f, 0.f, 0.f, {1.4f,1.5f,1.8f},    {1.05f,1.05f,1.0f},   {1.f,1.f,1.f} },
			{ "Vibrant",       true,  0.13f, 1.8f, 0.f, 0.f, {1.5f,1.6f,2.0f},    {1.1f,1.05f,0.9f},    {1.f,1.f,1.f} },
			{ "Cool/Contrast", true,  0.14f, 2.0f, 0.f, 0.f, {1.55f,1.65f,1.95f}, {0.95f,1.0f,1.05f},   {1.f,1.f,1.f} },
		};
		constexpr int kFilmtweakPresetCount = sizeof(kFilmtweakPresets) / sizeof(kFilmtweakPresets[0]);

		ULONGLONG g_filmtweakLastReassertMs = 0;
	}

	const char* getFilmtweakPresetName(int index) noexcept
	{
		if (index < 0 || index >= kFilmtweakPresetCount)
		{
			return "Off";
		}
		return kFilmtweakPresets[index].name;
	}

	void sendFilmtweakPreset(int index) noexcept
	{
		if (index < 0 || index >= kFilmtweakPresetCount)
		{
			index = 0;
		}
		const FilmtweakPreset& p = kFilmtweakPresets[index];

		SetDvarInt(iw4::offsets::dvar::r_filmUseTweaks, p.enabled ? 1 : 0);
		SetDvarInt(iw4::offsets::dvar::r_filmTweakEnable, p.enabled ? 1 : 0);
		SetDvarFloat(iw4::offsets::dvar::r_filmTweakBrightness, p.brightness);
		SetDvarFloat(iw4::offsets::dvar::r_filmTweakContrast, p.contrast);
		SetDvarFloat(iw4::offsets::dvar::r_filmTweakDesaturation, p.desaturation);
		SetDvarFloat(iw4::offsets::dvar::r_filmTweakDesaturationDark, p.desaturationDark);
		SetDvarVec3(iw4::offsets::dvar::r_filmTweakDarkTint, p.darkTint);
		SetDvarVec3(iw4::offsets::dvar::r_filmTweakLightTint, p.lightTint);
		SetDvarVec3(iw4::offsets::dvar::r_filmTweakMediumTint, p.mediumTint);

		vars::activeFilmtweakPreset = index;
	}

	void cycleFilmtweakPreset() noexcept
	{
		sendFilmtweakPreset((vars::activeFilmtweakPreset + 1) % kFilmtweakPresetCount);
	}

	// Called every frame from the Com_Frame hook. Throttled internally - non-archived postFX
	// dvars can reset on a map load or be pushed by a server, same rationale as tickNetSettings.
	void tickFilmtweakReassert() noexcept
	{
		const ULONGLONG now = GetTickCount64();
		if (now - g_filmtweakLastReassertMs < 1000ULL)
		{
			return;
		}
		g_filmtweakLastReassertMs = now;

		const int index = vars::activeFilmtweakPreset;
		if (index < 0 || index >= kFilmtweakPresetCount)
		{
			return;
		}
		if (ReadDvarFloat(iw4::offsets::dvar::r_filmTweakContrast) != kFilmtweakPresets[index].contrast)
		{
			sendFilmtweakPreset(index);
		}
	}

	void DrawFilmtweakIndicator() noexcept
	{
		if (!ImGui::GetCurrentContext())
		{
			return;
		}
		ImDrawList* const dl = ImGui::GetBackgroundDrawList();
		if (!dl)
		{
			return;
		}

		char text[64]{};
		if (isMaxBeautyEnabled())
		{
			sprintf_s(text, sizeof(text), "Filmtweak: %s (Max Beauty)",
				getFilmtweakPresetName(vars::activeFilmtweakPreset));
		}
		else
		{
			sprintf_s(text, sizeof(text), "Filmtweak: %s", getFilmtweakPresetName(vars::activeFilmtweakPreset));
		}

		ImFont* const font = ImGui::GetFont();
		const float fontSize = 16.0f;
		const ImVec2 textSize = font->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, text);

		const float padding = 6.0f;
		const float x = 12.0f;
		const float y = ImGui::GetIO().DisplaySize.y - textSize.y - 12.0f - padding * 2.f;

		dl->AddRectFilled(
			ImVec2(x - padding, y - padding),
			ImVec2(x + textSize.x + padding, y + textSize.y + padding),
			IM_COL32(0, 0, 0, 140),
			4.0f);
		dl->AddText(font, fontSize, ImVec2(x, y), IM_COL32(255, 255, 255, 220), text);
	}

	// ---- F10 Max Beauty preset ------------------------------------------------------
	//
	// See notes/f9-max-graphics-preset.md. Cinematic filmtweak + DOF/glow-bloom/env-map/specular/
	// texture-res. AA sample count deliberately excluded - see the comment on the (unused)
	// r_aaSamples offset for why. Toggle: caches the real pre-enable value of every dvar it
	// touches the first time it's turned on, restores exactly that on toggle-off, rather than
	// guessing at "default" values the way a one-shot preset would.
	namespace {
		bool g_maxBeautyEnabled = false;
		bool g_maxBeautyHasCache = false;
		int g_preMaxBeautyFilmtweakPreset = 0;
		int g_origPicmip = 0;
		int g_origDofEnable = 0;
		int g_origGlowTweakEnable = 0;
		float g_origGlowBloomIntensity0 = 0.f, g_origGlowBloomCutoff = 0.f;
		float g_origGlowBloomDesaturation = 0.f, g_origGlowRadius0 = 0.f;
		float g_origEnvMin = 0.f, g_origEnvMax = 0.f, g_origEnvExp = 0.f, g_origEnvSun = 0.f;
		float g_origSpecular = 0.f;
	}

	bool isMaxBeautyEnabled() noexcept
	{
		return g_maxBeautyEnabled;
	}

	void toggleMaxBeautyPreset() noexcept
	{
		using namespace iw4::offsets::dvar;
		g_maxBeautyEnabled = !g_maxBeautyEnabled;

		if (g_maxBeautyEnabled)
		{
			if (!g_maxBeautyHasCache)
			{
				g_preMaxBeautyFilmtweakPreset = vars::activeFilmtweakPreset;
				g_origPicmip = ReadDvarInt(r_picmip);
				g_origDofEnable = ReadDvarInt(r_dof_enable);
				g_origGlowTweakEnable = ReadDvarInt(r_glowTweakEnable);
				g_origGlowBloomIntensity0 = ReadDvarFloat(r_glowTweakBloomIntensity0);
				g_origGlowBloomCutoff = ReadDvarFloat(r_glowTweakBloomCutoff);
				g_origGlowBloomDesaturation = ReadDvarFloat(r_glowTweakBloomDesaturation);
				g_origGlowRadius0 = ReadDvarFloat(r_glowTweakRadius0);
				g_origEnvMin = ReadDvarFloat(r_envMapMinIntensity);
				g_origEnvMax = ReadDvarFloat(r_envMapMaxIntensity);
				g_origEnvExp = ReadDvarFloat(r_envMapExponent);
				g_origEnvSun = ReadDvarFloat(r_envMapSunIntensity);
				g_origSpecular = ReadDvarFloat(r_specularColorScale);
				g_maxBeautyHasCache = true;
			}

			sendFilmtweakPreset(1); // Cinematic

			SetDvarInt(r_dof_enable, 1);
			SetDvarFloat(r_dof_farBlur, 3.0f);

			SetDvarInt(r_glow_allowed, 1);
			SetDvarInt(r_glowTweakEnable, 1);
			SetDvarFloat(r_glowTweakBloomIntensity0, 1.5f);
			SetDvarFloat(r_glowTweakBloomCutoff, 0.5f);
			SetDvarFloat(r_glowTweakBloomDesaturation, 0.3f);
			SetDvarFloat(r_glowTweakRadius0, 1.5f);

			SetDvarFloat(r_envMapMinIntensity, 0.5f);
			SetDvarFloat(r_envMapMaxIntensity, 1.5f);
			SetDvarFloat(r_envMapExponent, 2.0f);
			SetDvarFloat(r_envMapSunIntensity, 1.5f);

			SetDvarFloat(r_specularColorScale, 1.5f);
			SetDvarInt(r_picmip, 0);
		}
		else if (g_maxBeautyHasCache)
		{
			sendFilmtweakPreset(g_preMaxBeautyFilmtweakPreset);
			SetDvarInt(r_dof_enable, g_origDofEnable);
			SetDvarInt(r_glowTweakEnable, g_origGlowTweakEnable);
			SetDvarFloat(r_glowTweakBloomIntensity0, g_origGlowBloomIntensity0);
			SetDvarFloat(r_glowTweakBloomCutoff, g_origGlowBloomCutoff);
			SetDvarFloat(r_glowTweakBloomDesaturation, g_origGlowBloomDesaturation);
			SetDvarFloat(r_glowTweakRadius0, g_origGlowRadius0);
			SetDvarFloat(r_envMapMinIntensity, g_origEnvMin);
			SetDvarFloat(r_envMapMaxIntensity, g_origEnvMax);
			SetDvarFloat(r_envMapExponent, g_origEnvExp);
			SetDvarFloat(r_envMapSunIntensity, g_origEnvSun);
			SetDvarFloat(r_specularColorScale, g_origSpecular);
			SetDvarInt(r_picmip, g_origPicmip);
		}
	}

	// ---- Frame pacing -------------------------------------------------------------
	//
	// The engine's own limiter (Com_Frame @ 0x56B0A2) is unusable for an accurate cap.
	// It compares a whole-millisecond timeGetTime() delta against 1000/com_maxfps, so
	// it can only express caps of 1000/m - 333, 500, 1000, nothing in between - and it
	// waits by calling Sys_Sleep(1) in a loop, which overshoots by about a millisecond
	// per call. Worse, at 0x56B0B8 it resets its baseline to the observed time rather
	// than advancing it by one period, so a frame that runs long is never made up and
	// the average can only ever sit below target.
	//
	// paceFrame replaces all three properties: QPC instead of a millisecond clock, a
	// deadline that advances by a fixed period so overruns are absorbed by the next
	// frame instead of lost, and a sleep/spin split so the wait is precise without
	// burning a core through the whole frame. Runs from the Com_Frame hook, ahead of
	// the engine's loop, which then falls straight through because com_maxfps is pinned
	// to 1000 (a 1ms floor) whenever the pacer is live.
	static std::atomic<bool> g_framePacerActive{ false };
	static LONGLONG g_qpcFreq = 0;
	static LONGLONG g_nextFrameDeadline = 0;

	// The Sleep(1) fallback patch, used only when the Com_Frame hook could not be
	// installed. Restores nothing on failure - it just makes the engine's own limiter
	// land on its millisecond boundary instead of a millisecond past it.
	//
	// x64 re-derivation: the x86 site was `6A 01` (push 1) patched to `6A 00`. Under
	// the x64 ABI the sleep duration goes in a register instead, so the equivalent
	// site is `mov ecx, esi` (8B CE, with esi == 1) at RVA 0x1F4073 immediately before
	// the Sys_Sleep call inside Com_Frame's limiter loop. It is replaced with
	// `xor ecx, ecx` (33 C9) - identical length, same net effect (Sleep(0)).
	// See iw4::offsets::comFrameSleepArg for the surrounding disassembly.
	//
	// The original bytes are verified before patching, so a moved or already-patched
	// site is left alone rather than corrupted.
	static void applyEngineLimiterFallbackPatch() noexcept
	{
		using namespace iw4::offsets;
		if (!iw4::resolved(comFrameSleepArg))
		{
			return;
		}
		if (!iw4::signatureMatches(comFrameSleepArg,
			comFrameSleepArgOriginal, sizeof(comFrameSleepArgOriginal)))
		{
			return; // moved, or already patched - do not write
		}
		writeMemory(iw4::va(comFrameSleepArg),
			const_cast<unsigned char*>(comFrameSleepArgPatched),
			sizeof(comFrameSleepArgPatched));
	}

	// Exposed so the Main page can show ground truth instead of just echoing the
	// configured target: whether the FPS slider/hotkey value is actually being enforced
	// by the QPC pacer (precise) or has fallen back to the guarded Sleep(1)->Sleep(0)
	// patch (still a real engine-level cap, just millisecond-granularity, not QPC-tight).
	bool isFramePacerActive() noexcept
	{
		return g_framePacerActive.load(std::memory_order_acquire);
	}

	void setFramePacerActive(bool active) noexcept
	{
		g_framePacerActive.store(active, std::memory_order_release);
		g_nextFrameDeadline = 0; // resync on the next frame
	}

	void paceFrame() noexcept
	{
		if (g_qpcFreq == 0)
		{
			LARGE_INTEGER freq{};
			if (!QueryPerformanceFrequency(&freq) || freq.QuadPart <= 0)
			{
				return;
			}
			g_qpcFreq = freq.QuadPart;
		}

		const int fps = vars::framesPerSecond;
		if (fps <= 0)
		{
			return;
		}

		const LONGLONG period = g_qpcFreq / fps;
		LARGE_INTEGER now{};
		QueryPerformanceCounter(&now);

		// First frame, or we fell more than a full period behind - a hitch, a level load,
		// an alt-tab. Rebase instead of sprinting through a burst of catch-up frames.
		if (g_nextFrameDeadline == 0 || now.QuadPart - g_nextFrameDeadline > period)
		{
			g_nextFrameDeadline = now.QuadPart + period;
			return;
		}

		// Sleep off the bulk of the wait and spin only the tail. Sleep(1) can overshoot
		// by around a millisecond, so the spin margin has to clear that comfortably or
		// the sleep would carry us straight past the deadline.
		const LONGLONG spinMargin = (g_qpcFreq * 2) / 1000; // 2ms
		for (;;)
		{
			QueryPerformanceCounter(&now);
			const LONGLONG remaining = g_nextFrameDeadline - now.QuadPart;
			if (remaining <= 0)
			{
				break;
			}
			if (remaining > spinMargin)
			{
				::Sleep(1);
			}
			else
			{
				YieldProcessor();
			}
		}

		g_nextFrameDeadline += period;
	}

	void sendFPSandFOV() noexcept
	{
		// With the pacer live, com_maxfps is pinned to 1000 so the engine's limiter has a
		// 1ms floor and always falls straight through - paceFrame owns the timing. If the
		// hook never installed, fall back to the engine limiter: write the real target and
		// patch its Sleep(1) so it at least lands on the 1000/m grid.
		const bool paced = g_framePacerActive.load(std::memory_order_acquire);
		if (!paced)
		{
			applyEngineLimiterFallbackPatch();
		}
		const int cap = paced ? 1000 : vars::framesPerSecond;
		if (cap != ReadDvarInt(iw4::offsets::dvar::com_maxFPS))
		{
			SetDvarInt(iw4::offsets::dvar::com_maxFPS, cap);
		}
		if (vars::fieldOfView != ReadDvarFloat(iw4::offsets::dvar::cg_fov))
		{
			SetDvarFloat(iw4::offsets::dvar::cg_fov, vars::fieldOfView);
		}
	}
	void sendMapSize() noexcept
	{
		SetDvarFloat(iw4::offsets::dvar::compassSize, vars::mapSize);
		// Radar icons scale from the game's defaults (1.0 = unchanged).
		namespace dvar = iw4::offsets::dvar;
		const float icon = dvar::compassFriendlyDefault * vars::radarIconScale;
		const float player = dvar::compassPlayerDefault * vars::radarIconScale;
		SetDvarFloat(dvar::compassFriendlyWidth, icon);
		SetDvarFloat(dvar::compassFriendlyHeight, icon);
		SetDvarFloat(dvar::compassPlayerWidth, player);
		SetDvarFloat(dvar::compassPlayerHeight, player);
	}


	bool isOneToOneExcludedWeapon() noexcept
	{
		const char* weapon = iw4::getCurrentWeaponName();
		if (weapon == nullptr)
		{
			return false;
		}
		return std::strstr(weapon, "cheytac") != nullptr
			|| std::strstr(weapon, "barrett") != nullptr
			|| std::strstr(weapon, "wa2000") != nullptr
			|| std::strstr(weapon, "m21") != nullptr;
	}

	void sendFOVMin() noexcept
	{
		if (vars::enableMouseOneToOne && !isOneToOneExcludedWeapon())
		{
			if (vars::fieldOfView != ReadDvarFloat(iw4::offsets::dvar::cg_fovMin))
			{
				SetDvarFloat(iw4::offsets::dvar::cg_fovMin, vars::fieldOfView);
			}
		}
		else
		{
			SetDvarFloat(iw4::offsets::dvar::cg_fovMin, vars::defaultFovMin);
		}
	}
	void toggleChat() noexcept
	{
		if (vars::enableTextChat)
		{
			SetDvarInt(iw4::offsets::dvar::cg_chatTime, 12000);
		}
		else
		{
			SetDvarInt(iw4::offsets::dvar::cg_chatTime, 0);
		}
	}
	void mouseFix()
	{
		SetDvarInt(iw4::offsets::dvar::cl_bypassMouseInput, 0);
		SetDvarFloat(iw4::offsets::dvar::cl_mouseAccel, 0);
		SetDvarInt(iw4::offsets::dvar::m_filter, 0);
	}
	void setHighPollingMouseFix(bool enable)
	{
		// The game's WndProc calls SetThreadExecutionState(ES_DISPLAY_REQUIRED) on EVERY
		// Windows message, before any filtering. At mouse polling rates >500Hz the WM_MOUSEMOVE
		// flood turns that into a per-message kernel syscall storm: the message pump can't keep
		// up, frame time spirals, and FPS collapses to ~10.
		// Enable  -> NOP the 6-byte call instruction (iw4::offsets::setThreadExecutionStateCallSite).
		// Disable -> restore the original call.
		// Re-derived for x64 2026-09-04 - see the derivation comment on the offset itself in
		// offsets.hpp for how the single call site was found and confirmed.
		using namespace iw4::offsets;
		if (!iw4::resolved(setThreadExecutionStateCallSite))
		{
			return;
		}
		const unsigned char* const want = enable
			? setThreadExecutionStateCallPatched
			: setThreadExecutionStateCallOriginal;
		const bool knownState =
			iw4::signatureMatches(setThreadExecutionStateCallSite,
				setThreadExecutionStateCallOriginal, sizeof(setThreadExecutionStateCallOriginal)) ||
			iw4::signatureMatches(setThreadExecutionStateCallSite,
				setThreadExecutionStateCallPatched, sizeof(setThreadExecutionStateCallPatched));
		if (!knownState)
		{
			return; // moved, or unexpected bytes - do not write
		}
		writeMemory(iw4::va(setThreadExecutionStateCallSite),
			const_cast<unsigned char*>(want), sizeof(setThreadExecutionStateCallOriginal));
	}
	namespace {

		std::mutex g_killstreakMutex;
		iw4::playerdata::Selection g_pendingKillstreaks;
		std::atomic<iw4::playerdata::Result> g_killstreakResult{ iw4::playerdata::Result::None };

		iw4::playerdata::EngineApi playerDataEngineApi() noexcept
		{
			using namespace iw4::offsets::playerdata;
			iw4::playerdata::EngineApi api{};
			// Check every native entry before obtaining a profile or calling the schema code.
			if (!iw4::signatureMatches(GetStatsSource, GetStatsSourceSignature, sizeof(GetStatsSourceSignature)) ||
				!iw4::signatureMatches(GetDef, GetDefSignature, sizeof(GetDefSignature)) ||
				!iw4::signatureMatches(InitLookup, InitLookupSignature, sizeof(InitLookupSignature)) ||
				!iw4::signatureMatches(ParsePath, ParsePathSignature, sizeof(ParsePathSignature)) ||
				!iw4::signatureMatches(SetField, SetFieldSignature, sizeof(SetFieldSignature)) ||
				!iw4::signatureMatches(MarkModified, MarkModifiedSignature, sizeof(MarkModifiedSignature)))
				return api;

			api.getSource = reinterpret_cast<decltype(api.getSource)>(iw4::va(GetStatsSource));
			api.getDef = reinterpret_cast<decltype(api.getDef)>(iw4::va(GetDef));
			api.initLookup = reinterpret_cast<decltype(api.initLookup)>(iw4::va(InitLookup));
			api.parsePath = reinterpret_cast<decltype(api.parsePath)>(iw4::va(ParsePath));
			api.setField = reinterpret_cast<decltype(api.setField)>(iw4::va(SetField));
			api.markDirty = reinterpret_cast<decltype(api.markDirty)>(iw4::va(MarkModified));
			return api;
		}

		bool copyKillstreakName(iw4::playerdata::Selection& selection, int slot, const char* name) noexcept
		{
			if (slot < 0 || slot >= iw4::playerdata::slotCount || !name)
				return false;
			std::size_t length = 0;
			while (length < iw4::playerdata::nameCapacity && name[length])
				++length;
			if (length == 0 || length == iw4::playerdata::nameCapacity)
				return false;
			std::memcpy(selection.names[slot], name, length + 1);
			selection.mask |= 1u << slot;
			return true;
		}

		void queueKillstreaks(const iw4::playerdata::Selection& selection)
		{
			if (!isFramePacerActive()) // This flag records whether Com_Frame was hooked.
			{
				g_killstreakResult.store(iw4::playerdata::Result::Unavailable, std::memory_order_release);
				return;
			}
			const std::lock_guard<std::mutex> lock(g_killstreakMutex);
			for (int slot = 0; slot < iw4::playerdata::slotCount; ++slot)
			{
				if (selection.mask & (1u << slot))
					std::memcpy(g_pendingKillstreaks.names[slot], selection.names[slot], iw4::playerdata::nameCapacity);
			}
			g_pendingKillstreaks.mask |= selection.mask;
			g_killstreakResult.store(iw4::playerdata::Result::None, std::memory_order_release);
		}
	}

	// Resolve and write killstreaks[slot] using the x64 structured-data API.
	// Requests own their strings; the native calls run on Com_Frame (see notes/killstreak-port.md).
	void setKillstreak(int slot, const char* name)
	{
		iw4::playerdata::Selection selection{};
		if (!copyKillstreakName(selection, slot, name))
		{
			g_killstreakResult.store(iw4::playerdata::Result::InvalidSelection, std::memory_order_release);
			return;
		}
		queueKillstreaks(selection);
	}

	void applyKillstreaks(const char* ks1, const char* ks2, const char* ks3)
	{
		iw4::playerdata::Selection selection{};
		if (!copyKillstreakName(selection, 0, ks1) || !copyKillstreakName(selection, 1, ks2) ||
			!copyKillstreakName(selection, 2, ks3))
		{
			g_killstreakResult.store(iw4::playerdata::Result::InvalidSelection, std::memory_order_release);
			return;
		}
		queueKillstreaks(selection);
	}

	void applyPendingKillstreaks()
	{
		iw4::playerdata::Selection selection{};
		{
			const std::lock_guard<std::mutex> lock(g_killstreakMutex);
			if (!g_pendingKillstreaks.mask)
				return;
			selection = g_pendingKillstreaks;
			g_pendingKillstreaks = {};
		}
		const auto result = iw4::playerdata::apply(playerDataEngineApi(), selection);
		g_killstreakResult.store(result, std::memory_order_release);
	}

	const char* consumeKillstreakResult() noexcept
	{
		using iw4::playerdata::Result;
		switch (g_killstreakResult.exchange(Result::None, std::memory_order_acq_rel))
		{
		case Result::Applied: return "Killstreaks Applied (Next Game)";
		case Result::Unchanged: return "Killstreaks Already Selected";
		case Result::Unavailable: return "Killstreak Update Unavailable";
		case Result::StatsUnavailable: return "Killstreaks: Profile Not Loaded";
		case Result::InvalidSelection: return "Killstreaks: Invalid Selection";
		case Result::InvalidSchema: return "Killstreaks: Unsupported Player Data";
		case Result::WriteFailed: return "Killstreak Update Failed";
		default: return nullptr;
		}
	}
 void NetworkFix() noexcept
    {
        int packets = 100;
        if (ReadDvarInt(iw4::offsets::dvar::cl_maxpackets) != packets)
        {
            SetDvarInt(iw4::offsets::dvar::cl_maxpackets, packets);
        }
        int packetdup = 5;
        if (ReadDvarInt(iw4::offsets::dvar::cl_packetdup) != packetdup)
        {
            SetDvarInt(iw4::offsets::dvar::cl_packetdup, packetdup);
        }
    }
	// Profile fields are resolved through mp/playerdata.def. The UI owns its edit
	// values; native reads/writes and rank-table access run on Com_Frame.
	namespace {
		enum class ProfileOperation { None, Load, Save, Prestige, Rank, UnlockAll, GoldDeagle };
		struct ProfileRequest {
			ProfileOperation operation = ProfileOperation::None;
			iw4::profile::Values values{};
			int scalar = 0;
		};
		struct ProfileCompletion {
			ProfileOperation operation = ProfileOperation::None;
			iw4::profile::Result result = iw4::profile::Result::None;
			iw4::profile::Values values{};
		};
		std::mutex g_profileStatsMutex;
		ProfileRequest g_pendingProfileStats;
		ProfileCompletion g_profileStatsCompletion;
		bool g_profileStatsBusy = false;

		iw4::profile::EngineApi profileStatsEngineApi() noexcept
		{
			using namespace iw4::offsets::playerdata;
			iw4::profile::EngineApi api{};
			api.shared = playerDataEngineApi();
			if (iw4::signatureMatches(GetType, GetTypeSignature, sizeof(GetTypeSignature)))
				api.getType = reinterpret_cast<decltype(api.getType)>(iw4::va(GetType));
			if (iw4::signatureMatches(GetInt, GetIntSignature, sizeof(GetIntSignature)))
				api.getInt = reinterpret_cast<decltype(api.getInt)>(iw4::va(GetInt));
			if (iw4::signatureMatches(GetBool, GetBoolSignature, sizeof(GetBoolSignature)))
				api.getBool = reinterpret_cast<decltype(api.getBool)>(iw4::va(GetBool));
			if (iw4::signatureMatches(GetShort, GetShortSignature, sizeof(GetShortSignature)))
				api.getShort = reinterpret_cast<decltype(api.getShort)>(iw4::va(GetShort));
			if (iw4::signatureMatches(SetInt, SetIntSignature, sizeof(SetIntSignature)))
				api.setInt = reinterpret_cast<decltype(api.setInt)>(iw4::va(SetInt));
			if (iw4::signatureMatches(SetBool, SetBoolSignature, sizeof(SetBoolSignature)))
				api.setBool = reinterpret_cast<decltype(api.setBool)>(iw4::va(SetBool));
			if (iw4::signatureMatches(SetShort, SetShortSignature, sizeof(SetShortSignature)))
				api.setShort = reinterpret_cast<decltype(api.setShort)>(iw4::va(SetShort));
			if (iw4::signatureMatches(StringTable_GetAsset, StringTable_GetAssetSignature,
				sizeof(StringTable_GetAssetSignature)))
			{
				api.getStringTable = reinterpret_cast<decltype(api.getStringTable)>(
					iw4::va(StringTable_GetAsset));
			}
			if (iw4::signatureMatches(StringTable_Lookup, StringTable_LookupSignature,
				sizeof(StringTable_LookupSignature)))
			{
				api.lookupStringTable = reinterpret_cast<decltype(api.lookupStringTable)>(
					iw4::va(StringTable_Lookup));
			}
			return api;
		}

		std::array<int*, iw4::profile::fieldCount> profileEditFields() noexcept
		{
			// Same order as iw4::profile::Values; timePlayed is the sum of the
			// Allies, Opfor, and Other fields in mp/playerdata.def.
			return { &vars::wins, &vars::losses, &vars::ties, &vars::winStreak,
				&vars::kills, &vars::headshots, &vars::assists, &vars::killStreak,
				&vars::deaths, &vars::timePlayed };
		}

		bool queueProfileStats(ProfileOperation operation, int scalar = 0)
		{
			const std::lock_guard<std::mutex> lock(g_profileStatsMutex);
			if (g_profileStatsBusy)
				return false;
			g_profileStatsBusy = true;
			if (!isFramePacerActive())
			{
				g_profileStatsCompletion = { operation, iw4::profile::Result::Unavailable, {} };
				return true;
			}
			g_pendingProfileStats = { operation, {}, scalar };
			if (operation == ProfileOperation::Save)
			{
				const auto fields = profileEditFields();
				for (std::size_t i = 0; i < fields.size(); ++i)
					g_pendingProfileStats.values[i] = *fields[i];
			}
			return true;
		}
	}

	void doSaveBarracks()
	{
		queueProfileStats(ProfileOperation::Save);
	}

	void loadProfileStats() noexcept
	{
		queueProfileStats(ProfileOperation::Load);
	}

	bool profileStatsBusy() noexcept
	{
		const std::lock_guard<std::mutex> lock(g_profileStatsMutex);
		return g_profileStatsBusy;
	}

	void applyPendingProfileStats()
	{
		ProfileRequest request;
		{
			const std::lock_guard<std::mutex> lock(g_profileStatsMutex);
			if (g_pendingProfileStats.operation == ProfileOperation::None)
				return;
			request = g_pendingProfileStats;
			g_pendingProfileStats = {};
		}
		const auto api = profileStatsEngineApi();
		iw4::profile::Result result = iw4::profile::Result::Unavailable;
		switch (request.operation)
		{
		case ProfileOperation::Load:
			result = iw4::profile::load(api, request.values);
			break;
		case ProfileOperation::Save:
			result = iw4::profile::save(api, request.values);
			break;
		case ProfileOperation::Prestige:
			result = iw4::profile::savePrestige(api, request.scalar);
			break;
		case ProfileOperation::Rank:
			result = iw4::profile::saveRank(api, request.scalar);
			break;
		case ProfileOperation::UnlockAll:
			result = iw4::profile::unlockAll(api);
			break;
		case ProfileOperation::GoldDeagle:
			result = iw4::profile::goldDeagleClasses(api.shared);
			break;
		default:
			break;
		}
		const std::lock_guard<std::mutex> lock(g_profileStatsMutex);
		g_profileStatsCompletion = { request.operation, result, request.values };
	}

	const char* consumeProfileStatsResult() noexcept
	{
		using iw4::profile::Result;
		const std::lock_guard<std::mutex> lock(g_profileStatsMutex);
		if (g_profileStatsCompletion.operation == ProfileOperation::None)
			return nullptr;
		const auto completion = g_profileStatsCompletion;
		g_profileStatsCompletion = {};
		g_profileStatsBusy = false;
		if (completion.operation == ProfileOperation::Load && completion.result == Result::Loaded)
		{
			const auto fields = profileEditFields();
			for (std::size_t i = 0; i < fields.size(); ++i)
				*fields[i] = completion.values[i];
		}
		if (completion.result == Result::Loaded)
		{
			return "Profile Loaded";
		}
		if (completion.result == Result::Applied)
		{
			switch (completion.operation)
			{
			case ProfileOperation::Prestige: return "Prestige Sent";
			case ProfileOperation::Rank: return "Rank Sent";
			case ProfileOperation::UnlockAll: return "Local Profile: Unlock All Applied";
			case ProfileOperation::GoldDeagle: return "Gold Deagle Classes Added";
			default: return "Stats Sent to Profile";
			}
		}
		if (completion.result == Result::Unchanged)
		{
			switch (completion.operation)
			{
			case ProfileOperation::Prestige: return "Prestige Already Set";
			case ProfileOperation::Rank: return "Rank Already Set";
			case ProfileOperation::UnlockAll: return "Local Profile Already Unlocked";
			case ProfileOperation::GoldDeagle: return "Gold Deagle Classes Already Set";
			default: return "Profile Stats Already Match";
			}
		}
		if (completion.operation == ProfileOperation::GoldDeagle)
		{
			switch (completion.result)
			{
			case Result::Unavailable: return "Gold Deagle: Game Hook or Bindings Unavailable";
			case Result::StatsUnavailable: return "Gold Deagle: Profile Not Loaded";
			case Result::InvalidSchema: return "Gold Deagle: Unsupported Player Data";
			case Result::InvalidValues: return "Gold Deagle: Weapon Not Available in Player Data";
			case Result::WriteFailed: return "Gold Deagle: Profile Update Failed";
			default: return nullptr;
			}
		}
		if (completion.operation == ProfileOperation::UnlockAll)
		{
			switch (completion.result)
			{
			case Result::Unavailable: return "Unlock All: Game Hook or Bindings Unavailable";
			case Result::StatsUnavailable: return "Unlock All: Profile Not Loaded";
			case Result::InvalidSchema: return "Unlock All: Unsupported Player Data";
			case Result::InvalidValues: return "Unlock All: Player Data Rejected Unlock Values";
			case Result::WriteFailed: return "Unlock All: Profile Update Failed";
			default: return nullptr;
			}
		}
		switch (completion.result)
		{
		case Result::Unavailable: return "Profile Stats Unavailable";
		case Result::StatsUnavailable: return "Profile Not Loaded";
		case Result::InvalidValues:
			return completion.operation == ProfileOperation::Prestige
				? "Prestige Value Rejected"
				: completion.operation == ProfileOperation::Rank
					? "Rank Value Rejected"
					: "Profile Stat Value Out of Range";
		case Result::InvalidSchema: return "Profile Stats: Unsupported Player Data";
		case Result::WriteFailed: return "Profile Stats Update Failed";
		case Result::RankTableUnavailable: return "Rank Table Unavailable";
		default: return nullptr;
		}
	}
	bool sendGoldDeagleClasses() noexcept
	{
		return queueProfileStats(ProfileOperation::GoldDeagle);
	}
	void writeMemory(std::uintptr_t dwAddress, void* bytes, DWORD dwSize)
	{
		DWORD flOldProtect = 0;

		// Change memory protection to allow writing
		VirtualProtect(reinterpret_cast<void*>(dwAddress), dwSize, PAGE_EXECUTE_READWRITE, &flOldProtect);

		// Write the bytes
		memcpy(reinterpret_cast<void*>(dwAddress), bytes, dwSize);

		// Restore the original memory protection
		VirtualProtect(reinterpret_cast<void*>(dwAddress), dwSize, flOldProtect, &flOldProtect);
	}
	bool unlockAll()
	{
		// Resolve the loaded schema on Com_Frame; local profile edits do not require
		// a running server. The completion notification reports actual native results.
		return queueProfileStats(ProfileOperation::UnlockAll);
	}
	void sendPrestige(int prestige)
	{
		queueProfileStats(ProfileOperation::Prestige, prestige);
	}
	void WriteBytes(LPVOID address, const char* bytes, int length)
	{
		DWORD origProtect;
		VirtualProtect(address, length, PAGE_EXECUTE_READWRITE, &origProtect);
		memcpy(address, bytes, length);
	}

	void doMaxPlayers(int amount)
	{
		if (amount < 2 || amount > 18) return;

		std::string player = std::to_string(amount);
		std::string command = "sv_maxclients " + player + ";party_maxplayers " + player + ";ui_maxclients " + player;
		Cbuf_AddText(0, command.c_str());

	}
	void sendUnlimitedTimeScore() noexcept
	{
		// scr_<gametype>_timelimit/scorelimit are GSC-side (gametype script), not C-registered,
		// so Cbuf_AddText "set"-by-name is the only mechanism - see notes/prematch-countdown.md.
		// The script reads these ONCE at match start, so this must land before that (also called
		// from doStartMatch() below for that reason). Covers dm/war/dom/koth/ctf - the
		// timelimit/scorelimit gametypes, where 0 is the standard "unlimited" convention.
		// Deliberately NOT extended to round-based modes (sd/dem/sab use roundlimit/winlimit,
		// where 0 could end a match instantly instead of removing a limit) or non-stock modes
		// (gtnw/oneflag/vip/arena).
		Cbuf_AddText(0, "scr_dm_timelimit 0; scr_war_timelimit 0; scr_dom_timelimit 0; scr_koth_timelimit 0; scr_ctf_timelimit 0");
		Cbuf_AddText(0, "scr_dm_scorelimit 0; scr_war_scorelimit 0; scr_dom_scorelimit 0; scr_koth_scorelimit 0; scr_ctf_capturelimit 0");
	}

	void doStartMatch()
	{
		sendUnlimitedTimeScore();
		Cbuf_AddText(0, ";xblive_privatematch 1;wait 2;xpartygo;wait 2;xblive_privatematch 0;");
	}

	void doBalanceTeams()
	{
		// BalanceTeams itself is a no-op stub on x64 (not re-derived - see iw4hooks.h), and
		// both lobby globals are unresolved, so this whole call is currently inert.
		BalanceTeams(reinterpret_cast<void*>(iw4::va(iw4::offsets::G_LOBBYDATA)));
		BalanceTeams(reinterpret_cast<void*>(iw4::va(iw4::offsets::PARTYSESSION_P)));
	}
	void FastRestart()
	{
		// Known broken on x64 - see notes/change-map-fast-restart-x64.md. MapRestart() is a
		// stub (no name string to find its address by); left calling it as a genuine no-op
		// rather than a console command that does the wrong thing.
		MapRestart(0, 0);
	}
	void ChangeMap()
	{
		// Known broken on x64 - see notes/change-map-fast-restart-x64.md. SV_SpawnServer() is
		// a stub (no name string); left calling it as a genuine no-op.
		SV_SpawnServer((char*)vars::mapList[vars::selectedMap], 0, 0);
	}

	void ChangeGamemode()
	{
		switch (vars::selectedGamemode)
		{
		case 0:
			Cbuf_AddText(0, "g_gametype dom; ui_gametype dom; party_gametype dom");
			break;
		case 1:
			Cbuf_AddText(0, "g_gametype war; ui_gametype war; party_gametype war");
			break;
		case 2:
			Cbuf_AddText(0, "g_gametype sd; ui_gametype sd; party_gametype sd");
			break;
		case 3:
			Cbuf_AddText(0, "g_gametype dm; ui_gametype dm; party_gametype dm");
			break;
		case 4:
			Cbuf_AddText(0, "g_gametype koth; ui_gametype koth; party_gametype koth");
			break;
		case 5:
			Cbuf_AddText(0, "g_gametype dem; ui_gametype dem; party_gametype dem");
			break;
		case 6:
			Cbuf_AddText(0, "g_gametype sab; ui_gametype sab; party_gametype sab");
			break;
		case 7:
			Cbuf_AddText(0, "g_gametype ctf; ui_gametype ctf; party_gametype ctf");
			break;
		case 8:
			Cbuf_AddText(0, "g_gametype gtnw; ui_gametype gtnw; party_gametype gtnw");
			break;
		case 9:
			Cbuf_AddText(0, "g_gametype oneflag; ui_gametype oneflag; party_gametype oneflag");
			break;
		case 10:
			Cbuf_AddText(0, "g_gametype vip; ui_gametype vip; party_gametype vip");
			break;
		case 11:
			Cbuf_AddText(0, "g_gametype arena; ui_gametype arena; party_gametype arena");
			break;
		default:
			Cbuf_AddText(0, "g_gametype dom; ui_gametype dom; party_gametype dom"); // default to domination if failed
			break;
		}
	}
	void doForceHost()
	{
		Cbuf_AddText(0, "party_connectTimeout 1000");
		Cbuf_AddText(0, "party_connectTimeout 1");
		Cbuf_AddText(0, "party_host 1");
		Cbuf_AddText(0, "party_hostmigration 0");
		Cbuf_AddText(0, "onlinegame 1");
		Cbuf_AddText(0, "onlinegameandhost 1");
		Cbuf_AddText(0, "onlineunrankedgameandhost 0");
		Cbuf_AddText(0, "migration_msgtimeout 0");
		Cbuf_AddText(0, "migration_timeBetween 999999");
		Cbuf_AddText(0, "migration_verboseBroadcastTime 0");
		Cbuf_AddText(0, "migrationPingTime 0");
		Cbuf_AddText(0, "bandwidthtest_duration 0");
		Cbuf_AddText(0, "bandwidthtest_enable 0");
		Cbuf_AddText(0, "bandwidthtest_ingame_enable 0");
		Cbuf_AddText(0, "bandwidthtest_timeout 0");
		Cbuf_AddText(0, "cl_migrationTimeout 0");
		Cbuf_AddText(0, "lobby_partySearchWaitTime 0");
		Cbuf_AddText(0, "bandwidthtest_announceinterval 0");
		Cbuf_AddText(0, "partymigrate_broadcast_interval 99999");
		Cbuf_AddText(0, "partymigrate_pingtest_timeout 0");
		Cbuf_AddText(0, "partymigrate_timeout 0");
		Cbuf_AddText(0, "partymigrate_timeoutmax 0");
		Cbuf_AddText(0, "partymigrate_pingtest_retry 0");
		Cbuf_AddText(0, "partymigrate_pingtest_timeout 0");
		Cbuf_AddText(0, "g_kickHostIfIdle 0");
		Cbuf_AddText(0, "sv_cheats 1");
		Cbuf_AddText(0, "xblive_playEvenIfDown 1");
		Cbuf_AddText(0, "party_hostmigration 0");
		Cbuf_AddText(0, "badhost_endGameIfISuck 0");
		Cbuf_AddText(0, "badhost_maxDoISuckFrames 0");
		Cbuf_AddText(0, "badhost_maxHappyPingTime 99999");
		Cbuf_AddText(0, "badhost_minTotalClientsForHappyTest 99999");
		Cbuf_AddText(0, "bandwidthtest_enable 0");
	}

	void doFFATeamFix()
	{
		if (!vars::FFATeamFix)
		{
			return;
		}
		// TODO (x64 migration, Phase 2): NOT re-derived - deliberately left as a no-op.
		//
		// x86 wrote TEAM_FREE (0) to sess.cs.team at 0x1B1131C + i*0x366C, i.e. gclient_s
		// +0x31DC. Two of the three ingredients DID carry over and are re-derived here
		// (level.clients and the 0x3678 gclient stride), but the field offset itself did not:
		// sess still starts at 0x311C [verified], yet the x64 code reads the neighbouring
		// sess int at +0x31D8 where x86 used +0x31DC, so something inside the sess block
		// shifted by 4 and `team` is no longer where the x86 map put it.
		//
		// Writing a zero into the wrong sess field on all 18 clients is a silent state
		// corruption, not a feature that quietly fails, and this is a Host-page extra rather
		// than one of the movement features Phase 2 was scoped to restore. Pinning the field
		// down means finding the code that compares it against the TEAM_* constants - a
		// contained follow-up. See notes/phase2-results.md.
	}

	bool noclip = false;

	void handleHotkeys()
	{
		// GetAsyncKeyState is global, not per-window - every check below fired regardless of
		// which app actually had focus, so alt-tabbing away and typing normally elsewhere (e.g.
		// "o"/"p" in a chat message) still triggered these, and for O/P specifically SendInput
		// then injected the synthetic key into whatever WAS focused instead of the game -
		// exactly the "alt-tab duplicates my keypress" report 2026-09-04. gui::window is the
		// real game window (captured from the real device's creation params in SetupMenu, not
		// the tool's own hidden probe window), so this is the correct "is MW2 actually focused"
		// check. INSERT doesn't need this - it's a WM_KEYDOWN WndProc subclass on the game's own
		// window, so it already only ever fires when the game has focus.
		if (GetForegroundWindow() != gui::window)
		{
			return;
		}

		if (!vars::enableHostHotkeys)
			return;

		if (GetAsyncKeyState(VK_F3) & 1) // F3
		{
			functions::doForceHost();
		}
		if (GetAsyncKeyState(VK_F4) & 1) // F4
		{
			functions::ChangeGamemode();
			OpenMenu(0, "popup_gamesetup");
			Cbuf_AddText(0, "xblive_privatematch 1");
		}
		if (GetAsyncKeyState(VK_F5) & 1) // F5
		{
			functions::ChangeGamemode();
			functions::doMaxPlayers(vars::maxPlayers);
			functions::doStartMatch();
			functions::doBalanceTeams();
		}
		if (GetAsyncKeyState(88) & 1) // Key: X
		{
			// Noclip, re-derived for x64. The x86 version hardcoded the whole expression
			// (0x1B114D4 + id*0x366C), which was really "the static gclient array base, plus
			// gclient_s::flags at +0x3394, indexed by the client stride". Under ASLR that has
			// to be rebuilt from parts, and every part is now independently [verified]:
			// level.clients (read at runtime, never hardcoded), gclientSize 0x3678, and
			// gclientFlags 0x3394 with CF_BIT_NOCLIP as bit 0 - see offsets.hpp.
			//
			// This is a plain data write into a struct the tool already reads, guarded on the
			// server actually running, so it is safe to attempt even before live testing.
			// Private-match / offline only, per CLAUDE.md's scope rule.
			using namespace iw4::offsets::practice;
			void** const clientsGlobal = iw4::ptr<void*>(level_clients_ptr);
			auto* clients = clientsGlobal ? *clientsGlobal : nullptr;
			const int hostId = getHostId();
			if (clients && hostId >= 0)
			{
				noclip = !noclip;
				int* const flags = reinterpret_cast<int*>(
					reinterpret_cast<std::uintptr_t>(clients)
					+ static_cast<std::uintptr_t>(hostId) * gclientSize
					+ gclientFlags);
				// Flip only the noclip bit - the x86 code assigned the whole int, which also
				// cleared CF_BIT_UFO/CF_BIT_FROZEN as a side effect.
				if (noclip)
					*flags |= CF_BIT_NOCLIP;
				else
					*flags &= ~CF_BIT_NOCLIP;
			}
		}
	}
	// ---- Depatch Elevators / Depatch Bounces --------------------------------------
	//
	// PRIVATE MATCH / OFFLINE ONLY, per CLAUDE.md's scope rule - unchanged.
	//
	// TODO (x64 migration, Phase 2): the three patch sites are NOT re-derived and these
	// are no-ops. This is the one genuine capability regression of the x64 port, and it
	// is a deliberate call rather than an oversight - see the long note on
	// iw4::offsets::practice::elevatorPatchSite for the full reasoning.
	//
	// Short version: every other address in this port had an anchor to derive it from -
	// a dvar name string, a unique instruction encoding (that is how TeleportPlayer was
	// found again), an array stride, a majority vote. These three have none. They are
	// unnamed two-byte conditional branches in the middle of the movement code, and on
	// x86 they were originally identified by diffing a pre-patch binary against a
	// post-patch one. Steam overwrote that pre-patch binary in place with no backup, so
	// there is nothing left to diff.
	//
	// And the failure mode is not symmetric with the rest of this file: a wrong dvar
	// global writes a float somewhere harmless, whereas a wrong value here writes two
	// bytes INTO THE ENGINE'S INSTRUCTION STREAM. That is a crash or silent corruption,
	// so guessing is not an option.
	//
	// Re-derived and independently verified 2026-09-04 - see
	// notes/bounce-elevator-x64.md for the disassembly and notes/GROK-START-HERE.md
	// for how the pre-patch binary was recovered.
	namespace {
		constexpr unsigned char kElevatorOriginal[6] = { 0x0F, 0x84, 0xAD, 0x00, 0x00, 0x00 };
		constexpr unsigned char kElevatorDepatch[6]  = { 0xE9, 0xAE, 0x00, 0x00, 0x00, 0x90 };

		// Bounce site 1 legitimately cycles between THREE live states depending on
		// which checkbox was used last - original, normal-depatch (NOP'd), or
		// easy-depatch (branch inverted) - so both toggle functions below guard
		// against all three, not a single before/after pair.
		constexpr unsigned char kBounce1Original[2] = { 0x75, 0x0E };
		constexpr unsigned char kBounce1Normal[2]   = { 0x90, 0x90 };
		constexpr unsigned char kBounce1Easy[2]     = { 0x74, 0x0E };

		constexpr unsigned char kBounce2Original[2] = { 0x76, 0x35 };
		constexpr unsigned char kBounce2Easy[2]     = { 0xEB, 0x35 };

		// Only writes if the live bytes at `rva` currently match one of `knownStates` -
		// refuses otherwise, so a future Steam update that moves this site fails closed
		// instead of writing into whatever instruction now happens to live there. Every
		// entry in `knownStates` must be exactly `len` bytes.
		bool writeGuardedPatchSite(std::uintptr_t rva, const unsigned char* want, std::size_t len,
			std::initializer_list<const unsigned char*> knownStates) noexcept
		{
			if (!iw4::resolved(rva))
			{
				return false;
			}
			bool matchedKnownState = false;
			for (const unsigned char* state : knownStates)
			{
				if (iw4::signatureMatches(rva, state, len))
				{
					matchedKnownState = true;
					break;
				}
			}
			if (!matchedKnownState)
			{
				return false;
			}
			writeMemory(iw4::va(rva), const_cast<unsigned char*>(want), static_cast<DWORD>(len));
			return true;
		}
	}

	void sendElevatorsToggle()
	{
		using namespace iw4::offsets::practice;
		const unsigned char* want = vars::enableDepatchElevators ? kElevatorDepatch : kElevatorOriginal;
		writeGuardedPatchSite(elevatorPatchSite, want, sizeof(kElevatorOriginal),
			{ kElevatorOriginal, kElevatorDepatch });
	}

	void sendBouncesToggle()
	{
		using namespace iw4::offsets::practice;
		const unsigned char* want = vars::enableDepatchBounces ? kBounce1Normal : kBounce1Original;
		writeGuardedPatchSite(bouncePatchSite, want, sizeof(kBounce1Original),
			{ kBounce1Original, kBounce1Normal, kBounce1Easy });
	}
	void sendBouncesToggleEasy()
	{
		using namespace iw4::offsets::practice;
		// these do not count as clips lmao i swear to god
		// Thanks https://github.com/V3nilla
		const unsigned char* want1 = vars::enableDepatchBouncesEasy ? kBounce1Easy : kBounce1Original;
		const unsigned char* want2 = vars::enableDepatchBouncesEasy ? kBounce2Easy : kBounce2Original;
		writeGuardedPatchSite(bouncePatchSite, want1, sizeof(kBounce1Original),
			{ kBounce1Original, kBounce1Normal, kBounce1Easy });
		writeGuardedPatchSite(bouncePatchSiteAlt, want2, sizeof(kBounce2Original),
			{ kBounce2Original, kBounce2Easy });
	}

	char* getPlayerName(int client)
	{
		// TODO (x64 migration): the client-info name array (x86 0x99786C, stride 0x52C) was
		// never a named offset and is not re-derived. Returning the empty string keeps
		// loadPlayerNames' readout blank instead of walking an arbitrary address as a C
		// string - which is exactly the kind of read that turns into a crash rather than a
		// wrong value. The stride will have changed too: clientInfo_t contains pointers.
		static char kEmpty[1] = { '\0' };
		(void)client;
		return kEmpty;
	}

	void loadPlayerNames()
	{
		char gameName[40];
		for (int i = 0; i <= 17; ++i) {
			const char* src = getPlayerName(i);
			gameName[0] = '\0';
			__try {
				unsigned k = 0;
				while (k < sizeof(gameName) - 1u && src[k] != '\0')
					++k;
				for (unsigned j = 0; j < k; ++j)
					gameName[j] = src[j];
				gameName[k] = '\0';
			}
			__except (EXCEPTION_EXECUTE_HANDLER) {
				gameName[0] = '\0';
			}
			sprintf_s(vars::playerName[i], sizeof(vars::playerName[i]), "Client(%d)%s", i, gameName);
		}
	}

	void sendCustomPort()
	{
		SetDvarInt(iw4::offsets::dvar::net_port, vars::customPort);
	}

	namespace {
		constexpr int kNetSnaps = 40;
		std::atomic<bool> g_netSettingsPending{ false };
		std::atomic<int> g_netSnapsLive{ -1 };
		ULONGLONG g_netLastReassertMs = 0;
		ULONGLONG g_netLastSampleMs = 0;
		int g_netLastOutgoingSeq = 0;
		int g_netMeasuredPps = 0;

		// Com_Frame only: Dvar_AddFlags dirties the CALLING thread's userinfo.
		int applySnapsSetting() noexcept
		{
			using namespace iw4::offsets;
			if (!iw4::baseReady())
				return -1;
			static const bool usable = iw4::signatureMatches(net_settings::Dvar_FindVar,
				net_settings::FindVarSignature, sizeof(net_settings::FindVarSignature))
				&& iw4::signatureMatches(net_settings::Dvar_AddFlags,
					net_settings::AddFlagsSignature, sizeof(net_settings::AddFlagsSignature));
			if (!usable)
				return -1;

			using FindVar = unsigned char* (*)(const char*);
			auto* const dvar = reinterpret_cast<FindVar>(iw4::va(net_settings::Dvar_FindVar))("snaps");
			if (!dvar || dvar[dvarType] != 5) // DVAR_TYPE_INT
				return -1;
			const auto flags = *reinterpret_cast<const std::uint32_t*>(dvar + dvarFlags);
			if ((flags & 0x200u) == 0) // DVAR_USERINFO
				return -1;

			auto& current = *reinterpret_cast<int*>(dvar + dvarValue);
			auto& latched = *reinterpret_cast<int*>(dvar + dvarLatchedValue);
			if (current != kNetSnaps || latched != kNetSnaps)
			{
				// The normal setter rejects 40 (registered max 30). Preserve the
				// domain/default/flags, but mirror the native setter's value and
				// dirty bookkeeping so the new value is sent in client userinfo.
				current = kNetSnaps;
				latched = kNetSnaps;
				dvar[dvarModified] = 1;
				using AddFlags = void (*)(void*, std::uint32_t);
				reinterpret_cast<AddFlags>(iw4::va(net_settings::Dvar_AddFlags))(dvar, flags);
			}
			return current;
		}
	}

	void sendNetSettings() noexcept
	{
		if (!vars::netOptimise)
		{
			return;
		}
		SetDvarInt(iw4::offsets::dvar::cl_maxpackets, vars::netMaxPackets);
		g_netSettingsPending.store(true, std::memory_order_release);
	}

	int getMaxPacketsDvarLive() noexcept
	{
		return ReadDvarInt(iw4::offsets::dvar::cl_maxpackets);
	}

	int getSnapsDvarLive() noexcept
	{
		return g_netSnapsLive.load(std::memory_order_relaxed);
	}

	int getMeasuredPacketsPerSecond() noexcept
	{
		return g_netMeasuredPps;
	}

	// Called every frame from Com_Frame. Apply UI/config requests on the next frame;
	// otherwise check both settings once/sec. snaps needs this thread for userinfo.
	void tickNetSettings() noexcept
	{
		const ULONGLONG now = GetTickCount64();
		const bool pending = g_netSettingsPending.exchange(false, std::memory_order_acquire);

		// Re-assert: servers can push client dvars mid-match via setClientDvar, and cl_maxpackets
		// isn't archived, so a one-shot apply from the checkbox handler isn't enough on its own.
		if (vars::netOptimise && (pending || now - g_netLastReassertMs >= 1000ULL))
		{
			g_netLastReassertMs = now;
			if (getMaxPacketsDvarLive() != vars::netMaxPackets)
			{
				SetDvarInt(iw4::offsets::dvar::cl_maxpackets, vars::netMaxPackets);
			}
			g_netSnapsLive.store(applySnapsSetting(), std::memory_order_relaxed);
		}

		// Measured pps: diff clc.netchan.outgoingSequence once/sec. This is the real outgoing
		// packet rate (quantised by framerate against the 1000/cl_maxpackets gate), not just an
		// echo of the requested dvar value - see the debug-readout rationale in the notes.
		if (now - g_netLastSampleMs >= 1000ULL)
		{
			if (const int* const seqPtr = iw4::ptr<int>(iw4::offsets::clc_outgoingSequence))
			{
				const int seq = *seqPtr;
				if (g_netLastSampleMs != 0)
				{
					g_netMeasuredPps = seq - g_netLastOutgoingSeq;
				}
				g_netLastOutgoingSeq = seq;
			}
			g_netLastSampleMs = now;
		}
	}

	void doIronSight()
	{
		// Com_Frame owns the asset update and restoration. The native animation
		// update then consumes the modified hide tags during this same frame.
		static bool gunOffsetsApplied = false;
		// A borrowed sight replaces the ACOG, so it takes precedence over the
		// iron sight, which then restores its asset changes.
		const auto sight = features::redDotIntervention ? iw4::InterventionSight::acrRedDot
			: features::tar21SightIntervention ? iw4::InterventionSight::tar21
			: features::holographicIntervention ? iw4::InterventionSight::acrHolographic
			: features::f2000RedDotIntervention ? iw4::InterventionSight::f2000RedDot
			: iw4::InterventionSight::none;
		const auto scope = features::barrettScopeIntervention ? iw4::InterventionScope::barrett
			: features::wa2000ScopeIntervention ? iw4::InterventionScope::wa2000
			: features::m21ScopeIntervention ? iw4::InterventionScope::m21Ebr
			: features::augScopeIntervention ? iw4::InterventionScope::augHbar
			: iw4::InterventionScope::none;
		iw4::updateInterventionSights(sight, scope);
		iw4::campaign_model::update({ features::r700Intervention, features::dragunovM21,
			features::m240Rpd, features::airportArmsAll, features::msrIntervention,
			features::barrettMw3 && !features::barrettMw3Gold, features::barrettMw3 && features::barrettMw3Gold });
		const bool active = iw4::updateIronSightIntervention(vars::ironSightIntervention
			&& sight == iw4::InterventionSight::none && scope == iw4::InterventionScope::none
			&& !features::r700Intervention && !features::msrIntervention);
		if (active)
		{
			SetDvarFloat(iw4::offsets::dvar::cg_gun_z, 1.0f);
			SetDvarFloat(iw4::offsets::dvar::cg_gun_y, 0.0f);
			SetDvarFloat(iw4::offsets::dvar::cg_gun_x, -1.0f);
		}
		else if (gunOffsetsApplied)
		{
			// Respect the user's Gun X/Y/Z settings when this override ends.
			sendViewModel();
		}
		gunOffsetsApplied = active;
	}

	void writeSensitivity(float sens)
	{
		std::string cmd = "sensitivity " + std::to_string(sens) + ";";
		Cbuf_AddText(0, cmd.c_str());
	}

	float readSensitivity() noexcept
	{
		return ReadDvarFloat(iw4::offsets::dvar::sensitivity);
	}

	void menuUITweaks() noexcept
	{
		// TODO (x64 migration): all eleven writes here targeted x86 addresses in the
		// 0x33BDxxxx-0x33CBxxxx range, which - like doIronSight's string write - were never
		// inside iw4mp.exe's image. They are localized-string entries in loaded fastfile
		// data, so there is no RVA to re-derive; the addresses depend on allocator state.
		//
		// Cosmetic only (menu button captions), so no-op is a clean degradation. Restoring
		// it means resolving the localized-string asset at runtime and rewriting entries by
		// key, rather than poking fixed addresses - a better design anyway, since the
		// original would silently write into whatever happened to be at those addresses.
		// See notes/phase2-results.md.
	}

	static void FunctionWorkerLoop() noexcept
	{
		ULONGLONG lastMenuTweakMs = 0;
		while (!g_featureWorkerStop.load(std::memory_order_acquire))
		{
			if (!gui::setup)
			{
				::Sleep(10);
				continue;
			}

			syncGameMouseCapture();
			sendFPSandFOV();
			fuckTheCrosshairAway();
			doFFATeamFix();
			handleHotkeys();
			sendMapSize();
			mouseFix();
			NetworkFix();
			sendFOVMin();
			applyMenuFogColor();

			const ULONGLONG now = GetTickCount64();
			if (now - lastMenuTweakMs >= 250ULL)
			{
				menuUITweaks();
				lastMenuTweakMs = now;
			}

			// ~1000 Hz max; avoids a tight spin that steals a full core from the game.
			::Sleep(1);
		}
	}

	void startFeatureWorker() noexcept
	{
		stopFeatureWorker();
		g_featureWorkerStop.store(false, std::memory_order_release);
		g_featureWorker = std::thread(FunctionWorkerLoop);
	}

	void stopFeatureWorker() noexcept
	{
		g_featureWorkerStop.store(true, std::memory_order_release);
		if (g_featureWorker.joinable())
			g_featureWorker.join();
	}

	void sendPingText()
	{
		if (vars::pingText)
		{
			SetDvarInt(iw4::offsets::dvar::cg_scoreboardPingText, 1);
		}
		else
		{
			SetDvarInt(iw4::offsets::dvar::cg_scoreboardPingText, 0);
		}
	}
	void sendPartyMinPlayers() noexcept
	{
		SetDvarInt(iw4::offsets::dvar::party_minplayers, 1);
		// The two lobby countdown timers - see notes/prematch-countdown.md Layer A. Zeroed
		// alongside minplayers - this is the "waiting for more players" lobby wait, BEFORE the
		// map loads.
		SetDvarInt(iw4::offsets::dvar::party_pregameStartTimerLength, 0);
		SetDvarInt(iw4::offsets::dvar::party_gameStartTimerLength, 0);

		// The in-match "waiting for teams to be ready" countdown (Layer B in
		// notes/prematch-countdown.md) is a known, accepted limitation - GSC-side "set"
		// commands don't remove it (MW2 likely clamps/ignores them in a private match), and
		// GSC dvar names can't be verified against this binary at all. Not attempted here.
	}
	void sendViewKickReduction() noexcept
	{
		SetDvarFloat(iw4::offsets::dvar::bg_viewKickScale, 0.f);
		SetDvarFloat(iw4::offsets::dvar::bg_viewKickMax, 0.f);
		SetDvarFloat(iw4::offsets::dvar::bg_viewKickMin, 0.f);
		SetDvarFloat(iw4::offsets::dvar::bg_viewKickRandom, 0.f);
		SetDvarFloat(iw4::offsets::dvar::bg_viewBobMax, 0.f);
		SetDvarFloat(iw4::offsets::dvar::bg_viewBobLag, 0.f);
	}
	void sendProfileStats()
	{
		doSaveBarracks();
	}
	void giveAmmo()
	{
		// Re-derived 2026-09-04 - see the ps::ammo* offsets in offsets.hpp for how (struct-
		// relative rebase from the x86 tool's absolute addresses, [unverified] in this binary
		// specifically but on the same structural grounds as ps::velocity). Same client-loop
		// shape as the original x86 giveAmmo(): every one of the 18 possible client slots, not
		// just the host - this is a lobby-wide practice/host convenience, same category as the
		// party/timelimit dvars above, not a per-player advantage over other real players.
		using namespace iw4::offsets::practice;
		void** const clientsGlobal = iw4::ptr<void*>(level_clients_ptr);
		auto* const clients = clientsGlobal ? *clientsGlobal : nullptr;
		if (!clients)
		{
			return;
		}
		for (int i = 0; i < 18; ++i)
		{
			const auto base = reinterpret_cast<std::uintptr_t>(clients)
				+ static_cast<std::uintptr_t>(i) * gclientSize;
			*reinterpret_cast<int*>(base + ps::ammoPrimaryMag) = INT_MAX;
			*reinterpret_cast<int*>(base + ps::ammoPrimaryReserve) = INT_MAX;
			*reinterpret_cast<int*>(base + ps::ammoSecondaryReserve) = INT_MAX;
			*reinterpret_cast<int*>(base + ps::ammoSecondaryLeftMag) = INT_MAX;
			*reinterpret_cast<int*>(base + ps::ammoSecondaryRightMag) = INT_MAX;
			*reinterpret_cast<int*>(base + ps::ammoPrimaryNade) = INT_MAX;
			*reinterpret_cast<int*>(base + ps::ammoStunNade) = INT_MAX;
		}
	}
	void sendRank()
	{
		queueProfileStats(ProfileOperation::Rank, vars::rank);
	}
	void sendSprintScale()
	{
		SetDvarFloat(iw4::offsets::dvar::player_sprintSpeedScale, vars::sprintScale);
	}
	void sendKnockbackScale()
	{
		SetDvarFloat(iw4::offsets::dvar::g_knockback, vars::knockbackScale);
	}
	void sendBackSpeedScale()
	{
		SetDvarFloat(iw4::offsets::dvar::player_backSpeedScale, vars::backSpeedScale);
	}

	void sendViewModel() noexcept
	{
		SetDvarFloat(iw4::offsets::dvar::cg_gun_x, vars::fcg_gun_x);
		SetDvarFloat(iw4::offsets::dvar::cg_gun_y, vars::fcg_gun_y);
		SetDvarFloat(iw4::offsets::dvar::cg_gun_z, vars::fcg_gun_z);
	}
	bool sendUnlockAllClients()
	{
		if (!iw4hooks::serverCommandsReady() || iw4hooks::pendingServerCommands() != 0)
			return false;
		bool queuedAny = false;
		for (int i = 0; i <= 17; ++i) {

             if (!SV_GameSendServerCommand(i, 0, "s loc_warningsUI \"0\""))
                 continue; // No connected recipient or capacity for this client.
             queuedAny = true;
             SV_GameSendServerCommand(i, 0, (char*)"c \"^2Unlocking All Challenges Now!\"");
             SV_GameSendServerCommand(i, 0, (char*)"J 3760 09 4623 E803");
             SV_GameSendServerCommand(i, 0, (char*)"J 3761 09 4627 F4O");
             SV_GameSendServerCommand(i, 0, (char*)"J 3762 02 4631 14");
             SV_GameSendServerCommand(i, 0, (char*)"J 3763 02 4635 3C");
             SV_GameSendServerCommand(i, 0, (char*)"J 3764 02 4639 0F");
             SV_GameSendServerCommand(i, 0, (char*)"J 3765 02 4643 14");
             SV_GameSendServerCommand(i, 0, (char*)"J 3766 02 4647 28");
             SV_GameSendServerCommand(i, 0, (char*)"J 3767 02 4651 0A");
             SV_GameSendServerCommand(i, 0, (char*)"J 3752 09 4591 E803");
             SV_GameSendServerCommand(i, 0, (char*)"J 3753 09 4595 F4O");
             SV_GameSendServerCommand(i, 0, (char*)"J 3754 02 4599 14");
             SV_GameSendServerCommand(i, 0, (char*)"J 3755 02 4603 3C");
             SV_GameSendServerCommand(i, 0, (char*)"J 3756 02 4607 0F");
             SV_GameSendServerCommand(i, 0, (char*)"J 3757 02 4611 14");
             SV_GameSendServerCommand(i, 0, (char*)"J 3758 02 4615 28");
             SV_GameSendServerCommand(i, 0, (char*)"J 3759 02 4619 0A");
             SV_GameSendServerCommand(i, 0, (char*)"J 3736 09 4527 E803");
             SV_GameSendServerCommand(i, 0, (char*)"J 3737 09 4531 F4O");
             SV_GameSendServerCommand(i, 0, (char*)"J 3738 02 4535 14");
             SV_GameSendServerCommand(i, 0, (char*)"J 3739 02 4539 3C");
             SV_GameSendServerCommand(i, 0, (char*)"J 3740 02 4543 0F");
             SV_GameSendServerCommand(i, 0, (char*)"J 3741 02 4547 14");
             SV_GameSendServerCommand(i, 0, (char*)"J 3742 02 4551 28");
             SV_GameSendServerCommand(i, 0, (char*)"J 3743 02 4555 0A");
             SV_GameSendServerCommand(i, 0, (char*)"J 3799 09 4779 E803");
             SV_GameSendServerCommand(i, 0, (char*)"J 3800 09 4783 F4O");
             SV_GameSendServerCommand(i, 0, (char*)"J 3801 02 4787 14");
             SV_GameSendServerCommand(i, 0, (char*)"J 3802 02 4791 3C");
             SV_GameSendServerCommand(i, 0, (char*)"J 3803 02 4795 0F");
             SV_GameSendServerCommand(i, 0, (char*)"J 3804 02 4799 14");
             SV_GameSendServerCommand(i, 0, (char*)"J 3805 02 4803 28");
             SV_GameSendServerCommand(i, 0, (char*)"J 3806 02 4807 0A");
             SV_GameSendServerCommand(i, 0, (char*)"J 3775 09 4683 E803");

             SV_GameSendServerCommand(i, 0, (char*)"c \"^2Unlock All ^425 Percent Done!\"");
             SV_GameSendServerCommand(i, 0, (char*)"J 3776 09 4687 F4O");
             SV_GameSendServerCommand(i, 0, (char*)"J 3777 02 4691 14");
             SV_GameSendServerCommand(i, 0, (char*)"J 3778 02 4695 3C");
             SV_GameSendServerCommand(i, 0, (char*)"J 3779 02 4699 0F");
             SV_GameSendServerCommand(i, 0, (char*)"J 3780 02 4703 14");
             SV_GameSendServerCommand(i, 0, (char*)"J 3781 02 4707 28");
             SV_GameSendServerCommand(i, 0, (char*)"J 3782 02 4711 0A");
             SV_GameSendServerCommand(i, 0, (char*)"J 3728 09 4495 E803");
             SV_GameSendServerCommand(i, 0, (char*)"J 3729 09 4499 F4O");
             SV_GameSendServerCommand(i, 0, (char*)"J 3730 02 4503 14");
             SV_GameSendServerCommand(i, 0, (char*)"J 3731 02 4507 3C");
             SV_GameSendServerCommand(i, 0, (char*)"J 3732 02 4511 0F");
             SV_GameSendServerCommand(i, 0, (char*)"J 3733 02 4515 14");

             SV_GameSendServerCommand(i, 0, (char*)"J 3734 02 4519 28");
             SV_GameSendServerCommand(i, 0, (char*)"J 3735 02 4523 0A");
             SV_GameSendServerCommand(i, 0, (char*)"J 3783 09 4715 E803");
             SV_GameSendServerCommand(i, 0, (char*)"J 3784 09 4719 F4O");
             SV_GameSendServerCommand(i, 0, (char*)"J 3785 02 4723 14");
             SV_GameSendServerCommand(i, 0, (char*)"J 3786 02 4727 3C");
             SV_GameSendServerCommand(i, 0, (char*)"J 3787 02 4731 0F");
             SV_GameSendServerCommand(i, 0, (char*)"J 3788 02 4735 14");
             SV_GameSendServerCommand(i, 0, (char*)"J 3789 02 4739 28");
             SV_GameSendServerCommand(i, 0, (char*)"J 3790 02 4743 0A");
             SV_GameSendServerCommand(i, 0, (char*)"J 3791 09 4747 E803");
             SV_GameSendServerCommand(i, 0, (char*)"J 3792 09 4751 F4O");
             SV_GameSendServerCommand(i, 0, (char*)"J 3793 02 4755 14");
             SV_GameSendServerCommand(i, 0, (char*)"J 3794 02 4759 3C");
             SV_GameSendServerCommand(i, 0, (char*)"J 3795 02 4763 0F");
             SV_GameSendServerCommand(i, 0, (char*)"J 3796 02 4767 14");
             SV_GameSendServerCommand(i, 0, (char*)"J 3797 02 4771 28");
             SV_GameSendServerCommand(i, 0, (char*)"J 3798 02 4775 0A");
             SV_GameSendServerCommand(i, 0, (char*)"J 3744 09 4559 E803");
             SV_GameSendServerCommand(i, 0, (char*)"J 3745 09 4563 F4O");
             SV_GameSendServerCommand(i, 0, (char*)"J 3746 02 4567 14");
             SV_GameSendServerCommand(i, 0, (char*)"J 3747 02 4571 3C");
             SV_GameSendServerCommand(i, 0, (char*)"J 3748 02 4575 0F");
             SV_GameSendServerCommand(i, 0, (char*)"J 3749 02 4579 14");
             SV_GameSendServerCommand(i, 0, (char*)"J 3750 02 4583 28");
             SV_GameSendServerCommand(i, 0, (char*)"J 3751 02 4587 0A");
             SV_GameSendServerCommand(i, 0, (char*)"J 3853 09 4995 E803");
             SV_GameSendServerCommand(i, 0, (char*)"J 3854 09 4999 F4O");
             SV_GameSendServerCommand(i, 0, (char*)"J 3855 02 5003 1E");
             SV_GameSendServerCommand(i, 0, (char*)"J 3856 02 5007 3C");
             SV_GameSendServerCommand(i, 0, (char*)"J 3857 02 5011 14");
             SV_GameSendServerCommand(i, 0, (char*)"J 3858 02 5015 28");
             SV_GameSendServerCommand(i, 0, (char*)"J 3859 02 5019 09");
             SV_GameSendServerCommand(i, 0, (char*)"J 3839 09 4939 E803");
             SV_GameSendServerCommand(i, 0, (char*)"J 3840 09 4943 F4O");
             SV_GameSendServerCommand(i, 0, (char*)"J 3841 02 4947 1E");
             SV_GameSendServerCommand(i, 0, (char*)"J 3842 02 4951 3C");
             SV_GameSendServerCommand(i, 0, (char*)"J 3843 02 4955 14");
             SV_GameSendServerCommand(i, 0, (char*)"J 3844 02 4959 28");
             SV_GameSendServerCommand(i, 0, (char*)"J 3845 02 4963 09");
             SV_GameSendServerCommand(i, 0, (char*)"J 3825 09 4883 E803");
             SV_GameSendServerCommand(i, 0, (char*)"J 3826 09 4887 F4O");
             SV_GameSendServerCommand(i, 0, (char*)"J 3827 02 4891 1E");
             SV_GameSendServerCommand(i, 0, (char*)"J 3828 02 4895 3C");
             SV_GameSendServerCommand(i, 0, (char*)"J 3829 02 4899 14");
             SV_GameSendServerCommand(i, 0, (char*)"J 3830 02 4903 28");
             SV_GameSendServerCommand(i, 0, (char*)"J 3831 02 4907 09");
             SV_GameSendServerCommand(i, 0, (char*)"J 3832 09 4911 E803");
             SV_GameSendServerCommand(i, 0, (char*)"J 3833 09 4915 F4O");
             SV_GameSendServerCommand(i, 0, (char*)"J 3834 02 4919 1E");
             SV_GameSendServerCommand(i, 0, (char*)"J 3835 02 4923 3C");
             SV_GameSendServerCommand(i, 0, (char*)"J 3836 02 4927 14");
             SV_GameSendServerCommand(i, 0, (char*)"J 3837 02 4931 28");
             SV_GameSendServerCommand(i, 0, (char*)"J 3838 02 4935 09");

             SV_GameSendServerCommand(i, 0, (char*)"J 3846 09 4967 E803");
             SV_GameSendServerCommand(i, 0, (char*)"J 3847 09 4971 F4O");
             SV_GameSendServerCommand(i, 0, (char*)"J 3848 02 4975 1E");
             SV_GameSendServerCommand(i, 0, (char*)"J 3849 02 4979 3C");
             SV_GameSendServerCommand(i, 0, (char*)"J 3850 02 4983 14");
             SV_GameSendServerCommand(i, 0, (char*)"J 3851 02 4987 28");
             SV_GameSendServerCommand(i, 0, (char*)"J 3852 02 4991 09");
             SV_GameSendServerCommand(i, 0, (char*)"J 3768 09 4655 E803");
             SV_GameSendServerCommand(i, 0, (char*)"J 3769 09 4659 F4O");
             SV_GameSendServerCommand(i, 0, (char*)"J 3771 02 4667 0F");
             SV_GameSendServerCommand(i, 0, (char*)"J 3770 02 4663 3C");
             SV_GameSendServerCommand(i, 0, (char*)"J 3772 02 4671 14");
             SV_GameSendServerCommand(i, 0, (char*)"J 3773 02 4675 28");
             SV_GameSendServerCommand(i, 0, (char*)"J 3774 02 4679 09");
             SV_GameSendServerCommand(i, 0, (char*)"J 3874 09 5079 E803");
             SV_GameSendServerCommand(i, 0, (char*)"J 3875 09 5083 F4O");
             SV_GameSendServerCommand(i, 0, (char*)"J 3876 02 5087 0F");
             SV_GameSendServerCommand(i, 0, (char*)"J 3877 02 5091 3C");
             SV_GameSendServerCommand(i, 0, (char*)"J 3878 02 5095 14");
             SV_GameSendServerCommand(i, 0, (char*)"J 3879 02 5099 28");
             SV_GameSendServerCommand(i, 0, (char*)"J 3880 02 5103 09");
             SV_GameSendServerCommand(i, 0, (char*)"J 3867 09 5051 E803");
             SV_GameSendServerCommand(i, 0, (char*)"J 3868 09 5055 F4O");
             SV_GameSendServerCommand(i, 0, (char*)"J 3869 02 5059 0F");
             SV_GameSendServerCommand(i, 0, (char*)"J 3870 02 5063 3C");
             SV_GameSendServerCommand(i, 0, (char*)"J 3871 02 5067 14");

             SV_GameSendServerCommand(i, 0, (char*)"c \"^2Unlock All ^450 Percent Done!\"");
             SV_GameSendServerCommand(i, 0, (char*)"J 3872 02 5071 28");
             SV_GameSendServerCommand(i, 0, (char*)"J 3873 02 5075 09");
             SV_GameSendServerCommand(i, 0, (char*)"J 3860 09 5023 E803");
             SV_GameSendServerCommand(i, 0, (char*)"J 3861 09 5027 F4O");
             SV_GameSendServerCommand(i, 0, (char*)"J 3862 02 5031 0F");
             SV_GameSendServerCommand(i, 0, (char*)"J 3863 02 5035 3C");
             SV_GameSendServerCommand(i, 0, (char*)"J 3864 02 5039 14");
             SV_GameSendServerCommand(i, 0, (char*)"J 3865 02 5043 28");
             SV_GameSendServerCommand(i, 0, (char*)"J 3866 02 5047 09");
             SV_GameSendServerCommand(i, 0, (char*)"J 3888 09 5135 E803");
             SV_GameSendServerCommand(i, 0, (char*)"J 3887 09 5131 F4O");
             SV_GameSendServerCommand(i, 0, (char*)"J 3889 02 5139 0F");
             SV_GameSendServerCommand(i, 0, (char*)"J 3890 02 5143 3C");
             SV_GameSendServerCommand(i, 0, (char*)"J 3891 02 5147 14");
             SV_GameSendServerCommand(i, 0, (char*)"J 3892 02 5151 28");
             SV_GameSendServerCommand(i, 0, (char*)"J 3893 02 5155 09");
             SV_GameSendServerCommand(i, 0, (char*)"J 3807 09 4811 E803");
             SV_GameSendServerCommand(i, 0, (char*)"J 3808 09 4815 F4O");
             SV_GameSendServerCommand(i, 0, (char*)"J 3809 02 4819 0F");
             SV_GameSendServerCommand(i, 0, (char*)"J 3810 02 4823 14");
             SV_GameSendServerCommand(i, 0, (char*)"J 3811 02 4827 28");
             SV_GameSendServerCommand(i, 0, (char*)"J 3812 02 4831 06");
             SV_GameSendServerCommand(i, 0, (char*)"J 3813 09 4835 E803");
             SV_GameSendServerCommand(i, 0, (char*)"J 3814 09 4839 F4O");
             SV_GameSendServerCommand(i, 0, (char*)"J 3815 02 4843 0F");
             SV_GameSendServerCommand(i, 0, (char*)"J 3816 02 4847 14");
             SV_GameSendServerCommand(i, 0, (char*)"J 3817 02 4851 28");
             SV_GameSendServerCommand(i, 0, (char*)"J 3818 02 4855 06");
             SV_GameSendServerCommand(i, 0, (char*)"J 3819 09 4859 E803");
             SV_GameSendServerCommand(i, 0, (char*)"J 3820 09 4863 F4O");
             SV_GameSendServerCommand(i, 0, (char*)"J 3821 02 4867 0F");
             SV_GameSendServerCommand(i, 0, (char*)"J 3822 02 4871 14");
             SV_GameSendServerCommand(i, 0, (char*)"J 3823 02 4875 28");
             SV_GameSendServerCommand(i, 0, (char*)"J 3824 02 4879 06");
             SV_GameSendServerCommand(i, 0, (char*)"J 3881 09 5107 E803");
             SV_GameSendServerCommand(i, 0, (char*)"J 3882 09 5111 F4O");
             SV_GameSendServerCommand(i, 0, (char*)"J 3883 02 5115 0F");
             SV_GameSendServerCommand(i, 0, (char*)"J 3884 02 5119 14");
             SV_GameSendServerCommand(i, 0, (char*)"J 3885 02 5123 28");
             SV_GameSendServerCommand(i, 0, (char*)"J 3886 02 5127 06");
             SV_GameSendServerCommand(i, 0, (char*)"J 3898 09 5175 E803");
             SV_GameSendServerCommand(i, 0, (char*)"J 3899 09 5179 F4O");
             SV_GameSendServerCommand(i, 0, (char*)"J 3894 09 5159 E803");

             SV_GameSendServerCommand(i, 0, (char*)"J 3895 09 5163 F4O");
             SV_GameSendServerCommand(i, 0, (char*)"J 3900 09 5183 E803");
             SV_GameSendServerCommand(i, 0, (char*)"J 3901 09 5187 F4O");
             SV_GameSendServerCommand(i, 0, (char*)"J 3896 09 5167 E803");
             SV_GameSendServerCommand(i, 0, (char*)"J 3897 09 5171 F4O");
             SV_GameSendServerCommand(i, 0, (char*)"J 3902 09 5191 E803");
             SV_GameSendServerCommand(i, 0, (char*)"J 3903 09 5195 F4O");
             SV_GameSendServerCommand(i, 0, (char*)"J 3908 09 5215 E803");
             SV_GameSendServerCommand(i, 0, (char*)"J 3909 09 5219 F4O");
             SV_GameSendServerCommand(i, 0, (char*)"J 3904 09 5199 E803");
             SV_GameSendServerCommand(i, 0, (char*)"J 3905 09 5203 F4O");
             SV_GameSendServerCommand(i, 0, (char*)"J 3906 09 5207 E803");
             SV_GameSendServerCommand(i, 0, (char*)"J 3907 09 5211 F4O");
             SV_GameSendServerCommand(i, 0, (char*)"J 3912 06 5231 C409");
             SV_GameSendServerCommand(i, 0, (char*)"J 3913 09 5235 F4O");
             SV_GameSendServerCommand(i, 0, (char*)"J 3910 06 5223 C409");
             SV_GameSendServerCommand(i, 0, (char*)"J 3911 09 5227 F4O");
             SV_GameSendServerCommand(i, 0, (char*)"J 3916 09 5247 E803");
             SV_GameSendServerCommand(i, 0, (char*)"J 3917 09 5251 F4O");
             SV_GameSendServerCommand(i, 0, (char*)"J 3914 09 5239 E803");
             SV_GameSendServerCommand(i, 0, (char*)"J 3915 09 5243 F4O");
             SV_GameSendServerCommand(i, 0, (char*)"J 3920 07 5263 C409");
             SV_GameSendServerCommand(i, 0, (char*)"J 3921 09 5267 F4O");
             SV_GameSendServerCommand(i, 0, (char*)"J 3918 07 5255 C409");
             SV_GameSendServerCommand(i, 0, (char*)"J 3919 09 5259 F4O");
             SV_GameSendServerCommand(i, 0, (char*)"J 3922 09 5271 B004");
             SV_GameSendServerCommand(i, 0, (char*)"J 3923 09 5275 B004");
             SV_GameSendServerCommand(i, 0, (char*)"J 3924 09 5279 B004");
             SV_GameSendServerCommand(i, 0, (char*)"J 3925 09 5283 B004");
             SV_GameSendServerCommand(i, 0, (char*)"J 3926 09 5287 FA");
             SV_GameSendServerCommand(i, 0, (char*)"J 3643 0A 4155 09");
             SV_GameSendServerCommand(i, 0, (char*)"J 4122 02 6071 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 3652 04 4191 C409");
             SV_GameSendServerCommand(i, 0, (char*)"J 3653 04 4195 E803");
             SV_GameSendServerCommand(i, 0, (char*)"J 3650 04 4183 C409");
             SV_GameSendServerCommand(i, 0, (char*)"J 3651 04 4187 E803");
             SV_GameSendServerCommand(i, 0, (char*)"J 3646 04 4167 C409");
             SV_GameSendServerCommand(i, 0, (char*)"J 3647 04 4171 E803");
             SV_GameSendServerCommand(i, 0, (char*)"J 3662 04 4231 C409");
             SV_GameSendServerCommand(i, 0, (char*)"J 3663 04 4235 E803");
             SV_GameSendServerCommand(i, 0, (char*)"J 3656 04 4207 C409");
             SV_GameSendServerCommand(i, 0, (char*)"J 3657 04 4211 E803");
             SV_GameSendServerCommand(i, 0, (char*)"J 3644 04 4159 C409");
             SV_GameSendServerCommand(i, 0, (char*)"J 3645 04 4163 E803");
             SV_GameSendServerCommand(i, 0, (char*)"J 3658 04 4215 C409");
             SV_GameSendServerCommand(i, 0, (char*)"J 3659 04 4219 E803");
             SV_GameSendServerCommand(i, 0, (char*)"J 3660 04 4223 C409");
             SV_GameSendServerCommand(i, 0, (char*)"J 3661 04 4227 E803");
             SV_GameSendServerCommand(i, 0, (char*)"J 3648 04 4175 C409");
             SV_GameSendServerCommand(i, 0, (char*)"J 3649 04 4179 E803");

             SV_GameSendServerCommand(i, 0, (char*)"J 3678 04 4295 C409");
             SV_GameSendServerCommand(i, 0, (char*)"J 3679 04 4299 E803");
             SV_GameSendServerCommand(i, 0, (char*)"J 3674 04 4279 C409");
             SV_GameSendServerCommand(i, 0, (char*)"J 3675 04 4283 E803");
             SV_GameSendServerCommand(i, 0, (char*)"J 3670 04 4263 C409");
             SV_GameSendServerCommand(i, 0, (char*)"J 3671 04 4267 E803");
             SV_GameSendServerCommand(i, 0, (char*)"J 3672 04 4271 C409");
             SV_GameSendServerCommand(i, 0, (char*)"J 3673 04 4275 E803");
             SV_GameSendServerCommand(i, 0, (char*)"J 3676 04 4287 C409");
             SV_GameSendServerCommand(i, 0, (char*)"J 3677 04 4291 E803");
             SV_GameSendServerCommand(i, 0, (char*)"J 3654 04 4199 C409");
             SV_GameSendServerCommand(i, 0, (char*)"J 3655 04 4203 E803");
             SV_GameSendServerCommand(i, 0, (char*)"J 3684 04 4319 C409");
             SV_GameSendServerCommand(i, 0, (char*)"J 3685 04 4323 E803");
             SV_GameSendServerCommand(i, 0, (char*)"J 3682 04 4311 C409");
             SV_GameSendServerCommand(i, 0, (char*)"J 3683 04 4315 E803");
             SV_GameSendServerCommand(i, 0, (char*)"J 3680 04 4303 C409");
             SV_GameSendServerCommand(i, 0, (char*)"J 3681 04 4307 E803");
             SV_GameSendServerCommand(i, 0, (char*)"J 3716 04 4447 C409");
             SV_GameSendServerCommand(i, 0, (char*)"J 3717 04 4451 E803");
             SV_GameSendServerCommand(i, 0, (char*)"J 3664 04 4239 C409");
             SV_GameSendServerCommand(i, 0, (char*)"J 3665 04 4243 E803");
             SV_GameSendServerCommand(i, 0, (char*)"J 3666 04 4247 C409");
             SV_GameSendServerCommand(i, 0, (char*)"J 3667 04 4251 E803");
             SV_GameSendServerCommand(i, 0, (char*)"J 3668 04 4255 C409");
             SV_GameSendServerCommand(i, 0, (char*)"J 3669 04 4259 E803");
             SV_GameSendServerCommand(i, 0, (char*)"J 3714 04 4439 C409");
             SV_GameSendServerCommand(i, 0, (char*)"J 3715 04 4443 E803");
             SV_GameSendServerCommand(i, 0, (char*)"J 3690 04 4343 C409");
             SV_GameSendServerCommand(i, 0, (char*)"J 3691 04 4347 E803");
             SV_GameSendServerCommand(i, 0, (char*)"J 3686 04 4327 C409");
             SV_GameSendServerCommand(i, 0, (char*)"J 3687 04 4331 E803");
             SV_GameSendServerCommand(i, 0, (char*)"J 3692 04 4351 C409");
             SV_GameSendServerCommand(i, 0, (char*)"J 3693 04 4355 E803");
             SV_GameSendServerCommand(i, 0, (char*)"J 3688 04 4335 C409");
             SV_GameSendServerCommand(i, 0, (char*)"J 3689 04 4339 E803");
             SV_GameSendServerCommand(i, 0, (char*)"J 3694 04 4359 C409");

             SV_GameSendServerCommand(i, 0, (char*)"c \"^2Unlock All ^475 Percent Done!\"");
             SV_GameSendServerCommand(i, 0, (char*)"J 3695 04 4363 E803");
             SV_GameSendServerCommand(i, 0, (char*)"J 3700 04 4383 C409");
             SV_GameSendServerCommand(i, 0, (char*)"J 3701 04 4387 E803");
             SV_GameSendServerCommand(i, 0, (char*)"J 3696 04 4367 C409");
             SV_GameSendServerCommand(i, 0, (char*)"J 3697 04 4371 E803");
             SV_GameSendServerCommand(i, 0, (char*)"J 3698 04 4375 C409");
             SV_GameSendServerCommand(i, 0, (char*)"J 3699 04 4379 E803");
             SV_GameSendServerCommand(i, 0, (char*)"J 3704 04 4399 C409");
             SV_GameSendServerCommand(i, 0, (char*)"J 3705 04 4403 E803");
             SV_GameSendServerCommand(i, 0, (char*)"J 3702 04 4391 C409");
             SV_GameSendServerCommand(i, 0, (char*)"J 3703 04 4395 E803");
             SV_GameSendServerCommand(i, 0, (char*)"J 3708 04 4415 C409");
             SV_GameSendServerCommand(i, 0, (char*)"J 3709 04 4419 E803");
             SV_GameSendServerCommand(i, 0, (char*)"J 3706 04 4407 C409");
             SV_GameSendServerCommand(i, 0, (char*)"J 3707 04 4411 E803");
             SV_GameSendServerCommand(i, 0, (char*)"J 3712 04 4431 C409");
             SV_GameSendServerCommand(i, 0, (char*)"J 3713 04 4435 E803");
             SV_GameSendServerCommand(i, 0, (char*)"J 3710 04 4423 C409");
             SV_GameSendServerCommand(i, 0, (char*)"J 3711 04 4427 E803");
             SV_GameSendServerCommand(i, 0, (char*)"J 3718 04 4455 C409");
             SV_GameSendServerCommand(i, 0, (char*)"J 3719 04 4459 E803");
             SV_GameSendServerCommand(i, 0, (char*)"J 3720 04 4463 C409");
             SV_GameSendServerCommand(i, 0, (char*)"J 3721 04 4467 E803");
             SV_GameSendServerCommand(i, 0, (char*)"J 3722 04 4471 C409");
             SV_GameSendServerCommand(i, 0, (char*)"J 3723 04 4475 E803");
             SV_GameSendServerCommand(i, 0, (char*)"J 3724 04 4479 C409");
             SV_GameSendServerCommand(i, 0, (char*)"J 3725 04 4483 E803");
             SV_GameSendServerCommand(i, 0, (char*)"J 3726 05 4487 8813");
             SV_GameSendServerCommand(i, 0, (char*)"J 3727 04 4491 E803");
             SV_GameSendServerCommand(i, 0, (char*)"J 3927 07 5292 6108");
             SV_GameSendServerCommand(i, 0, (char*)"J 3931 07 5307 EE02");

             SV_GameSendServerCommand(i, 0, (char*)"J 3938 07 5335 F4O");
             SV_GameSendServerCommand(i, 0, (char*)"J 3932 07 5311 8403");
             SV_GameSendServerCommand(i, 0, (char*)"J 3935 07 5323 EE02");
             SV_GameSendServerCommand(i, 0, (char*)"J 3933 07 5315 E803");
             SV_GameSendServerCommand(i, 0, (char*)"J 3941 07 5347 402414");
             SV_GameSendServerCommand(i, 0, (char*)"J 3934 07 5319 FA");
             SV_GameSendServerCommand(i, 0, (char*)"J 3936 07 5327 FA");
             SV_GameSendServerCommand(i, 0, (char*)"J 3942 07 5351 F4O");

             SV_GameSendServerCommand(i, 0, (char*)"J 3939 07 5339 64");
             SV_GameSendServerCommand(i, 0, (char*)"J 3928 07 5295 F4O");
             SV_GameSendServerCommand(i, 0, (char*)"J 3930 07 5303 FA");
             SV_GameSendServerCommand(i, 0, (char*)"J 3929 07 5299 FA");
             SV_GameSendServerCommand(i, 0, (char*)"J 3940 07 5343 EE02");
             SV_GameSendServerCommand(i, 0, (char*)"J 3937 07 5331 64");
             SV_GameSendServerCommand(i, 0, (char*)"J 3943 04 5355 32");
             SV_GameSendServerCommand(i, 0, (char*)"J 3944 04 5359 32");
             SV_GameSendServerCommand(i, 0, (char*)"J 3945 04 5363 32");
             SV_GameSendServerCommand(i, 0, (char*)"J 3946 04 5367 32");
             SV_GameSendServerCommand(i, 0, (char*)"J 3947 04 5371 32");

             SV_GameSendServerCommand(i, 0, (char*)"J 3948 04 5375 32");
             SV_GameSendServerCommand(i, 0, (char*)"J 3949 04 5379 32");
             SV_GameSendServerCommand(i, 0, (char*)"J 3950 04 5383 32");
             SV_GameSendServerCommand(i, 0, (char*)"J 3951 04 5387 19");
             SV_GameSendServerCommand(i, 0, (char*)"J 3952 04 5391 19");
             SV_GameSendServerCommand(i, 0, (char*)"J 3953 04 5395 19");
             SV_GameSendServerCommand(i, 0, (char*)"J 3954 04 5399 19");
             SV_GameSendServerCommand(i, 0, (char*)"J 3955 04 5403 19");
             SV_GameSendServerCommand(i, 0, (char*)"J 3956 04 5407 0A");
             SV_GameSendServerCommand(i, 0, (char*)"J 3957 04 5411 0A");
             SV_GameSendServerCommand(i, 0, (char*)"J 3958 04 5415 E803");
             SV_GameSendServerCommand(i, 0, (char*)"J 3959 04 5419 E803");
             SV_GameSendServerCommand(i, 0, (char*)"J 3960 04 5423 E803");
             SV_GameSendServerCommand(i, 0, (char*)"J 3961 04 5427 E803");
             SV_GameSendServerCommand(i, 0, (char*)"J 3962 04 5431 32");
             SV_GameSendServerCommand(i, 0, (char*)"J 3963 04 5435 1E");
             SV_GameSendServerCommand(i, 0, (char*)"J 3964 04 5439 32");
             SV_GameSendServerCommand(i, 0, (char*)"J 3965 04 5443 1E");
             SV_GameSendServerCommand(i, 0, (char*)"J 3966 04 5447 32");
             SV_GameSendServerCommand(i, 0, (char*)"J 3967 04 5451 1E");
             SV_GameSendServerCommand(i, 0, (char*)"J 3968 04 5455 1E");
             SV_GameSendServerCommand(i, 0, (char*)"J 3969 02 5459 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 3970 02 5463 19");
             SV_GameSendServerCommand(i, 0, (char*)"J 3971 02 5467 19");
             SV_GameSendServerCommand(i, 0, (char*)"J 3972 02 5471 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 3973 02 5475 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 3974 05 5479 E803");
             SV_GameSendServerCommand(i, 0, (char*)"J 3975 05 5483 E803");

             SV_GameSendServerCommand(i, 0, (char*)"J 3976 05 5487 E803");
             SV_GameSendServerCommand(i, 0, (char*)"J 3977 05 5491 E803");
             SV_GameSendServerCommand(i, 0, (char*)"J 3978 05 5495 E803");
             SV_GameSendServerCommand(i, 0, (char*)"J 3979 05 5499 E803");
             SV_GameSendServerCommand(i, 0, (char*)"J 3980 05 5503 E803");
             SV_GameSendServerCommand(i, 0, (char*)"J 3981 05 5507 E803");
             SV_GameSendServerCommand(i, 0, (char*)"J 3982 05 5511 E803");
             SV_GameSendServerCommand(i, 0, (char*)"J 3983 02 5515 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 3984 02 5519 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 3985 02 5523 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 3986 02 5527 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 3987 02 5531 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 3988 02 5535 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 3989 02 5539 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 3990 02 5543 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 3991 02 5547 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 3992 02 5551 O");

             SV_GameSendServerCommand(i, 0, (char*)"J 3993 04 5555 14");
             SV_GameSendServerCommand(i, 0, (char*)"J 3994 02 5559 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 3995 02 5563 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 3996 02 5567 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 3997 02 5571 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 3998 04 5575 C8");
             SV_GameSendServerCommand(i, 0, (char*)"J 3999 03 5579 0A");
             SV_GameSendServerCommand(i, 0, (char*)"J 4000 03 5583 0A");
             SV_GameSendServerCommand(i, 0, (char*)"J 4001 02 5587 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 4002 02 5591 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 4003 02 5595 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 4004 02 5599 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 4005 02 5603 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 4006 02 5607 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 4007 02 5611 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 4008 02 5615 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 4009 02 5619 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 4010 02 5623 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 4011 02 5627 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 4012 02 5631 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 4013 02 5635 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 4014 02 5639 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 4015 02 5643 O");

             SV_GameSendServerCommand(i, 0, (char*)"J 4016 02 5647 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 4017 02 5651 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 4018 02 5655 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 4019 02 5659 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 4020 04 5663 1E");
             SV_GameSendServerCommand(i, 0, (char*)"J 4021 04 5667 1E");
             SV_GameSendServerCommand(i, 0, (char*)"J 4022 04 5671 1E");
             SV_GameSendServerCommand(i, 0, (char*)"J 4023 04 5675 0F");
             SV_GameSendServerCommand(i, 0, (char*)"J 4024 04 5679 0F");
             SV_GameSendServerCommand(i, 0, (char*)"J 4025 04 5683 0F");
             SV_GameSendServerCommand(i, 0, (char*)"J 4026 02 5687 O");

             SV_GameSendServerCommand(i, 0, (char*)"J 4027 02 5691 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 4028 04 5695 50C3");
             SV_GameSendServerCommand(i, 0, (char*)"J 4029 04 5699 50C3");
             SV_GameSendServerCommand(i, 0, (char*)"J 4030 04 5703 64");
             SV_GameSendServerCommand(i, 0, (char*)"J 4031 02 5707 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 4032 02 5711 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 4033 02 5715 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 4034 02 5719 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 4035 04 5723 32");
             SV_GameSendServerCommand(i, 0, (char*)"J 4036 04 5727 32");
             SV_GameSendServerCommand(i, 0, (char*)"J 4037 04 5731 32");

             SV_GameSendServerCommand(i, 0, (char*)"J 4038 04 5735 32");
             SV_GameSendServerCommand(i, 0, (char*)"J 4039 04 5739 32");
             SV_GameSendServerCommand(i, 0, (char*)"J 4040 04 5743 32");
             SV_GameSendServerCommand(i, 0, (char*)"J 4041 04 5747 32");
             SV_GameSendServerCommand(i, 0, (char*)"J 4042 02 5751 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 4043 02 5755 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 4044 02 5759 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 4045 02 5763 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 4046 02 5767 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 4047 02 5771 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 4048 02 5775 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 4049 02 5779 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 4050 03 5783 19");
             SV_GameSendServerCommand(i, 0, (char*)"J 4051 03 5787 19");
             SV_GameSendServerCommand(i, 0, (char*)"J 4052 02 5791 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 4053 02 5795 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 4054 02 5799 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 4055 03 5803 19");
             SV_GameSendServerCommand(i, 0, (char*)"J 4056 03 5807 19");
             SV_GameSendServerCommand(i, 0, (char*)"J 4057 02 5811 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 4058 03 5815 19");
             SV_GameSendServerCommand(i, 0, (char*)"J 4059 02 5819 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 4060 02 5823 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 4061 02 5827 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 4062 02 5831 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 4063 02 5835 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 4064 02 5839 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 4065 04 5843 14");
             SV_GameSendServerCommand(i, 0, (char*)"J 4066 02 5847 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 4067 02 5851 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 4068 04 5855 14");
             SV_GameSendServerCommand(i, 0, (char*)"J 4069 04 5859 14");
             SV_GameSendServerCommand(i, 0, (char*)"J 4070 02 5863 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 4071 02 5867 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 4072 02 5871 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 4073 02 5875 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 4074 02 5879 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 4075 02 5883 O");

             SV_GameSendServerCommand(i, 0, (char*)"J 4076 02 5887 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 4077 02 5891 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 4078 02 5895 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 4079 02 5899 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 4080 02 5903 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 4081 02 5907 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 4082 02 5911 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 4083 02 5915 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 4084 02 5919 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 4085 02 5923 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 4086 02 5927 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 4087 02 5931 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 4088 02 5935 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 4089 02 5939 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 4090 02 5943 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 4091 02 5947 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 4092 02 5951 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 4093 02 5955 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 4094 02 5959 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 4095 02 5963 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 4096 02 5967 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 4097 02 5971 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 4098 02 5975 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 4099 02 5979 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 4100 02 5983 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 4101 04 5987 C8");
             SV_GameSendServerCommand(i, 0, (char*)"J 4102 02 5991 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 4121 02 6067 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 4103 04 5995 0A");
             SV_GameSendServerCommand(i, 0, (char*)"J 4104 04 5999 1E");
             SV_GameSendServerCommand(i, 0, (char*)"J 4105 04 6003 1E");
             SV_GameSendServerCommand(i, 0, (char*)"J 4106 02 6007 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 4107 04 6011 0F");
             SV_GameSendServerCommand(i, 0, (char*)"J 4108 04 6015 32");
             SV_GameSendServerCommand(i, 0, (char*)"J 4109 02 6019 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 4110 02 6023 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 4111 03 6027 0A");
             SV_GameSendServerCommand(i, 0, (char*)"J 4112 03 6031 0A");
             SV_GameSendServerCommand(i, 0, (char*)"J 4113 03 6035 0A");
             SV_GameSendServerCommand(i, 0, (char*)"J 4114 02 6039 O");
             SV_GameSendServerCommand(i, 0, (char*)"J 4115 03 6043 0A");
             SV_GameSendServerCommand(i, 0, (char*)"J 4116 05 6047 FA");
             SV_GameSendServerCommand(i, 0, (char*)"J 4117 05 6051 64");
             SV_GameSendServerCommand(i, 0, (char*)"J 4118 05 6055 E803");
             SV_GameSendServerCommand(i, 0, (char*)"J 4119 05 6059 2CO");
             SV_GameSendServerCommand(i, 0, (char*)"J 4120 05 6063 2CO");
             SV_GameSendServerCommand(i, 0, (char*)"J 6525 40");
		}
		return queuedAny;
	}
	void DrawCrosshairOverlay() noexcept
	{
		if (!vars::enableCrosshair)
			return;
		if (!ImGui::GetCurrentContext())
			return;

		ImGuiIO& io = ImGui::GetIO();
		ImDrawList* dl = ImGui::GetBackgroundDrawList();
		const float cx = io.DisplaySize.x * 0.5f;
		const float cy = io.DisplaySize.y * 0.5f;

		const float scale = (io.DisplaySize.y / 480.f) * vars::crosshairScale;
		const float th = vars::crosshairThickness * scale;
		const float gap = vars::crosshairGap * scale * vars::crosshairGapScale;
		const float len = vars::crosshairLength * scale * vars::crosshairLengthScale;
		const float olTh = vars::crosshairOutlineThickness * scale;
		const float inner = gap;
		const float outer = gap + len;

		auto drawArms = [&](ImU32 c, float t) {
			dl->AddLine(ImVec2(cx - outer, cy), ImVec2(cx - inner, cy), c, t);
			dl->AddLine(ImVec2(cx + inner, cy), ImVec2(cx + outer, cy), c, t);
			dl->AddLine(ImVec2(cx, cy + inner), ImVec2(cx, cy + outer), c, t);
			if (!vars::crosshairTStyle)
				dl->AddLine(ImVec2(cx, cy - outer), ImVec2(cx, cy - inner), c, t);
		};

		if (vars::crosshairOutline)
			drawArms(IM_COL32(0, 0, 0, 255), th + olTh);

		drawArms(ImGui::GetColorU32(vars::crosshair_color), th);

		if (vars::crosshairCenterDot)
		{
			float dotR = th * 0.5f;
			if (dotR < 1.f) dotR = 1.f;
			if (vars::crosshairOutline)
				dl->AddCircleFilled(ImVec2(cx, cy), dotR + olTh * 0.5f, IM_COL32(0, 0, 0, 255));
			dl->AddCircleFilled(ImVec2(cx, cy), dotR, ImGui::GetColorU32(vars::crosshair_color));
		}
	}

	bool isInGameNotSpectating()
	{
		// cg.predictedPlayerState.otherFlags (CG + 0x10) - re-derived and [verified] for x64;
		// the OTHER_FLAG_SPECTATING (0x800) test in the engine at 0x140081957 is what pinned
		// the CG base down in the first place. See offsets.hpp.
		const std::int32_t* const flagsPtr = iw4::ptr<std::int32_t>(iw4::offsets::CG_OTHER_FLAGS);
		if (!flagsPtr)
		{
			return false;
		}
		const std::int32_t flags = *flagsPtr;
		return (flags & iw4::offsets::OTHER_FLAG_ISINGAME) && !(flags & iw4::offsets::OTHER_FLAG_SPECTATING);
	}

	bool isInKillcam() noexcept
	{
		// Game sets this flag non-zero while playing back a killcam (after we die, while
		// spectating the killer). Not re-derived on x64 - reports false rather than reading
		// a null pointer. Callers treat that as "not in a killcam", which is the safe default.
		const volatile std::int32_t* const p =
			iw4::ptr<const volatile std::int32_t>(iw4::offsets::cg_inKillcam);
		return p && *p != 0;
	}

	void applyMenuFogColor() noexcept
	{
		if (!features::menuFogColor)
			return;

		// Fog color globals are unresolved on x64 (see offsets.hpp) - no-op until re-derived.
		if (!iw4::resolved(iw4::offsets::fog_color_live) ||
			!iw4::resolved(iw4::offsets::fog_color_target))
			return;

		// Only recolor the menu/background fog; leave actual in-game fog untouched.
		if (isInGameNotSpectating())
			return;

		const ImVec4& c = features::menu_fog_color;
		const auto toByte = [](float v) noexcept -> std::uint32_t
		{
			const int i = static_cast<int>(v * 255.f + 0.5f);
			return static_cast<std::uint32_t>(i < 0 ? 0 : (i > 255 ? 255 : i));
		};

		// Renderer reads the bytes as B,G,R,A -> pack 0xAARRGGBB (little-endian).
		const std::uint32_t packed =
			(toByte(c.w) << 24) | (toByte(c.x) << 16) | (toByte(c.y) << 8) | toByte(c.z);

		// Write the live color and the fog-lerp "to" source so it sticks across frames
		// (the lerp copies the target into the live color every frame).
		*iw4::ptr<volatile std::uint32_t>(iw4::offsets::fog_color_live)   = packed;
		*iw4::ptr<volatile std::uint32_t>(iw4::offsets::fog_color_target) = packed;
	}

}
