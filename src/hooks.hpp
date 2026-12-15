#pragma once
#include "menu/gui.hpp"
#include "framework/notify.hpp"
#include "framework/settings.h"
#include "game/offsets.hpp"
#include "game/iw4hooks.h"
#include "game/red_dot.hpp"
#include "game/campaign_model.hpp"
#include "framework/parallaxhud.hpp"
#include "dismay/functions.hpp"
#include "dismay/watermark.hpp"
#include "dismay/brainrot.hpp"
#include "dismay/crash_log.hpp"
#include "dismay/dedigamer/dedigamer.hpp"
#include <atomic>
#include <stdexcept>
#include <intrin.h>

#include "../ext/minhook/minhook.h"

#include "../ext/imgui/imgui.h"
#include "../ext/imgui/imgui_impl_win32.h"
#include "../ext/imgui/imgui_impl_dx9.h"

namespace hooks
{
	inline std::atomic<bool> backgroundServicesStarted{ false };

	inline void Setup();
	inline void TryStartBackgroundServices() noexcept;

	constexpr void* VirtualFunction(void* thisptr, size_t index) noexcept
	{
		return (*static_cast<void***>(thisptr))[index];
	}

	using EndSceneFn = long(__stdcall*)(IDirect3DDevice9*) noexcept;
	inline EndSceneFn EndSceneOriginal = nullptr;
	inline long __stdcall EndScene(IDirect3DDevice9* device) noexcept;
	inline bool IsPerFrameEndScene() noexcept;

	using ResetFn = HRESULT(__stdcall*)(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*) noexcept;
	inline ResetFn ResetOriginal = nullptr;
	inline HRESULT __stdcall Reset(IDirect3DDevice9* device, D3DPRESENT_PARAMETERS* params) noexcept;

	// CL_DrawStretchPicPhysical(x,y,w,h, s0,t0,s1,t1, const float* color, Material*) - the
	// low-level 2D UI quad draw. Hooked to recolor the menu's fullscreen background quad.
	// x64 has a single calling convention, so the __cdecl specifiers that used to be here
	// are gone - they described an x86-only convention and would just be a lie now.
	using DrawStretchPicFn = int(*)(float, float, float, float, float, float, float, float, const float*, void*);
	inline DrawStretchPicFn DrawStretchPicOriginal = nullptr;
	inline int DrawStretchPicHook(float, float, float, float, float, float, float, float, const float*, void*);

	// Com_Frame() - one call per frame. Hooked to run functions::paceFrame ahead of the
	// engine's own millisecond limiter, which can only express 1000/m caps and loses any
	// frame that overruns. See functions::paceFrame for the full reasoning.
	using ComFrameFn = void(*)();
	inline ComFrameFn ComFrameOriginal = nullptr;
	inline void ComFrameHook();
}

inline void hooks::Setup()
{
	// ASLR: resolve the game module base before ANYTHING touches an address.
	// Every constant in offsets.hpp is an RVA and iw4::va() returns 0 until
	// this has run, so this must stay the first statement in Setup().
	if (!iw4::InitBase())
		throw std::runtime_error("Unable to locate iw4mp.exe module base");

	if (MH_Initialize())
		throw std::runtime_error("Unable to initialize minhook");

	if (!gui::device)
		throw std::runtime_error("DirectX device not initialized");

	if (MH_CreateHook(
		VirtualFunction(gui::device, 42),
		&EndScene,
		reinterpret_cast<void**>(&EndSceneOriginal)
	)) throw std::runtime_error("Unable to hook EndScene()");

	if (MH_CreateHook(
		VirtualFunction(gui::device, 16),
		&Reset,
		reinterpret_cast<void**>(&ResetOriginal)
	)) throw std::runtime_error("Unable to hook Reset()");

	// Optional menu-background tint; non-fatal if it can't be created so the rest still loads.
	// CL_DrawStretchPicPhysical was NOT re-derived for the x64 binary (it has no name string
	// and no behavioural anchor to scan for - see offsets.hpp), so this resolves to null and
	// the hook is skipped cleanly instead of being installed on address 0.
	if (iw4::resolved(iw4::offsets::CL_DrawStretchPicPhysical))
	{
		MH_CreateHook(
			reinterpret_cast<LPVOID>(iw4::va(iw4::offsets::CL_DrawStretchPicPhysical)),
			&DrawStretchPicHook,
			reinterpret_cast<void**>(&DrawStretchPicOriginal)
		);
	}

	// Frame pacer. Also non-fatal - if it can't be created, sendFPSandFOV is told to fall
	// back to driving the engine's own limiter through com_maxfps instead.
	//
	// Signature-guarded per CLAUDE.md: a future Steam update that moves Com_Frame must not
	// be allowed to install a detour in the middle of some unrelated function. There is no
	// pre-patch binary left to fall back on any more, so this guard matters more than it did.
	const bool comFrameOk = iw4::signatureMatches(
		iw4::offsets::Com_Frame,
		iw4::offsets::Com_FrameSignature,
		sizeof(iw4::offsets::Com_FrameSignature));

	const bool pacerHooked = comFrameOk && MH_CreateHook(
		reinterpret_cast<LPVOID>(iw4::va(iw4::offsets::Com_Frame)),
		&ComFrameHook,
		reinterpret_cast<void**>(&ComFrameOriginal)
	) == MH_OK;
	functions::setFramePacerActive(pacerHooked);
	iw4hooks::setServerCommandQueueActive(pacerHooked);

	// Red dot Intervention: non-fatal, and both detours or neither. The toggle is
	// driven from ComFrameHook, so it also needs the frame hook - see
	// notes/red-dot-intervention.md.
	if (pacerHooked && iw4::red_dot::bindingsMatch())
	{
		const auto create = reinterpret_cast<LPVOID>(iw4::va(iw4::red_dot::clientDObjCreateRva));
		if (MH_CreateHook(create, &iw4::red_dot::clientDObjCreateHook,
			reinterpret_cast<void**>(&iw4::red_dot::clientDObjCreateOriginal)) == MH_OK)
		{
			if (MH_CreateHook(
				reinterpret_cast<LPVOID>(iw4::va(iw4::red_dot::updateHidePartBitsRva)),
				&iw4::red_dot::updateHidePartBitsHook,
				reinterpret_cast<void**>(&iw4::red_dot::updateHidePartBitsOriginal)) != MH_OK)
			{
				MH_RemoveHook(create);
				iw4::red_dot::clientDObjCreateOriginal = nullptr;
				iw4::red_dot::updateHidePartBitsOriginal = nullptr;
			}
		}
	}

	// R700 Intervention: the model swap uses the red dot DObj hook, and the
	// generated zone is unsigned, so it also needs the inflate detour (scoped to
	// that zone's name) - see notes/campaign-viewmodels.md. Without it the
	// feature stays off instead of hitting "Disc read error.".
	if (iw4::red_dot::clientDObjCreateOriginal && iw4::campaign_model::inflateBindingsMatch())
	{
		MH_CreateHook(
			reinterpret_cast<LPVOID>(iw4::va(iw4::campaign_model::inflateInitRva)),
			&iw4::campaign_model::inflateInitHook,
			reinterpret_cast<void**>(&iw4::campaign_model::inflateInitOriginal));
	}

	// Engine fatal errors (message boxes such as "Disc read error.") are not
	// exceptions, so the crash logger also needs Sys_Error. Non-fatal.
	if (iw4::signatureMatches(crash_log::sysErrorRva, crash_log::sysErrorSignature, sizeof(crash_log::sysErrorSignature)))
	{
		MH_CreateHook(
			reinterpret_cast<LPVOID>(iw4::va(crash_log::sysErrorRva)),
			&crash_log::sysErrorHook,
			reinterpret_cast<void**>(&crash_log::sysErrorOriginal));
	}

	// Parallax HUD: call-site patches (not MinHook), each checked against this
	// build before anything is written; stays off if any differs.
	iw4::parallaxhud::Install();

	if (MH_EnableHook(MH_ALL_HOOKS))
		throw std::runtime_error("Unable to enable hooks");
}

inline void hooks::ComFrameHook()
{
	functions::paceFrame();
	functions::doIronSight();
	iw4::parallaxhud::Frame();
	functions::applyPendingKillstreaks();
	functions::applyPendingProfileStats();
	iw4hooks::applyPendingServerCommands();
	// Practice-mode Stage 1: the only place a queued save/load teleport is allowed to actually
	// call into the engine - see the threading rule in CLAUDE.md and applyPendingPracticeTeleport.
	functions::applyPendingPracticeTeleport();
	// Kills the visual warp on load - must run every frame, not just on the load frame itself,
	// see notes/save-load-position.md section 7.
	functions::clearPendingPracticePredictionError();
	// Network optimisation re-assert + measured pps sampling, throttled internally to ~1x/sec -
	// see notes/net-settings-implementation.md.
	functions::tickNetSettings();
	// Filmtweak preset re-assert, throttled internally to ~1x/sec - see notes/filmtweak-visuals.md.
	functions::tickFilmtweakReassert();
	// O/P elevator tap-move (wait-bind workaround) - must run every frame, not just on the tap
	// frame, so the release half of the pulse actually fires one frame after the press half.
	functions::applyPendingElevatorTaps();
	ComFrameOriginal();
}

inline void hooks::TryStartBackgroundServices() noexcept
{
	if (backgroundServicesStarted.load(std::memory_order_acquire))
	{
		return;
	}

	if (!gui::setup)
	{
		return;
	}

	const bool alreadyStarted = backgroundServicesStarted.exchange(true, std::memory_order_acq_rel);
	if (alreadyStarted)
	{
		return;
	}

	functions::startFeatureWorker();
	dedigamer::Init();
}

// Whether this EndScene call is the game's per-frame one (see
// iw4::offsets::EndScenePerFrameCall). Its return address is looked for in the
// first few stack frames rather than only as the immediate caller, so it is
// still found when an overlay hooks EndScene and calls through.
inline bool hooks::IsPerFrameEndScene() noexcept
{
	static const std::uintptr_t perFrameReturn =
		iw4::signatureMatches(iw4::offsets::EndScenePerFrameCall,
			iw4::offsets::EndScenePerFrameSignature, sizeof(iw4::offsets::EndScenePerFrameSignature))
		? iw4::va(iw4::offsets::EndScenePerFrameReturn) : 0;
	void* frames[8];
	const USHORT count = RtlCaptureStackBackTrace(0, 8, frames, nullptr);
	for (USHORT i = 0; i < count; ++i)
	{
		if (reinterpret_cast<std::uintptr_t>(frames[i]) == perFrameReturn)
		{
			return true;
		}
	}
	return false;
}

inline long __stdcall hooks::EndScene(IDirect3DDevice9* device) noexcept
{
	// The menu draws for the game's per-frame EndScene only, never for the GPU
	// flushes during startup and map loads or the error path. This used to skip
	// whichever call came first, which depended on when the DLL loaded: loaded at
	// process start it usually saw a startup flush first and worked, but if the
	// per-frame call came first (later load, overlays hooking DirectX first) the
	// menu was skipped forever. That filter is kept only for a build where the
	// per-frame call site is not recognised.
	static const bool perFrameKnown = iw4::signatureMatches(iw4::offsets::EndScenePerFrameCall,
		iw4::offsets::EndScenePerFrameSignature, sizeof(iw4::offsets::EndScenePerFrameSignature));
	static const auto returnAddress = _ReturnAddress();

	const long result = EndSceneOriginal(device);

	if (perFrameKnown ? !IsPerFrameEndScene() : _ReturnAddress() == returnAddress)
	{
		return result;
	}

	const bool was_setup = gui::setup;
	if (!gui::setup)
	{
		gui::SetupMenu(device);
	}

	if (!gui::setup)
	{
		return result;
	}

	if (!was_setup && gui::setup)
	{
		TryStartBackgroundServices();
		return result;
	}

	if (!ImGui::GetCurrentContext())
	{
		return result;
	}

	ImGuiIO& io = ImGui::GetIO();
	if (io.BackendRendererUserData == nullptr)
	{
		if (!ImGui_ImplDX9_Init(device))
		{
			return result;
		}
	}
	if (io.BackendPlatformUserData == nullptr)
	{
		if (!ImGui_ImplWin32_Init(gui::window))
		{
			return result;
		}
	}

	ImGui_ImplDX9_NewFrame();
	ImGui_ImplWin32_NewFrame();
	ImGui::NewFrame();

	// Wires up syncGameMouseCapture() alongside the ImGui cursor sync it was always meant
	// to run next to - see functions::handleMouseCursor / mouse_enable in offsets.hpp. Was
	// scaffolded but never actually called (true on x86 too, not an x64 regression) until
	// the mouse_enable RVA was re-derived 2026-09-04. Safe here: this is the main thread
	// (EndScene), and the write is a single guarded BYTE per frame, not the IAT/ShowCursor
	// hooking approach that hung boot in an earlier attempt - see notes/what grok did.md.
	functions::handleMouseCursor();
	functions::DrawCrosshairOverlay();
	functions::DrawFilmtweakIndicator();
	watermark::render();
	brainrot::render();

	if (const char* message = functions::consumeKillstreakResult())
		SendNotify(message, 2.0f);
	if (const char* message = functions::consumeProfileStatsResult())
		SendNotify(message, 2.0f);
	notify::setupNotify();

	if (gui::open)
	{
		gui::Render();
	}

	ImGui::EndFrame();
	ImGui::Render();
	ImGui_ImplDX9_RenderDrawData(ImGui::GetDrawData());

	return result;
}

inline HRESULT __stdcall hooks::Reset(IDirect3DDevice9* device, D3DPRESENT_PARAMETERS* params) noexcept
{
	if (!ResetOriginal || !device || !params)
	{
		return D3DERR_INVALIDCALL;
	}

	if (!gui::setup)
	{
		return ResetOriginal(device, params);
	}

	ImGui_ImplDX9_InvalidateDeviceObjects();

	const HRESULT result = ResetOriginal(device, params);

	if (SUCCEEDED(result))
	{
		ImGui_ImplDX9_CreateDeviceObjects();
	}

	return result;
}

inline int hooks::DrawStretchPicHook(
	float x, float y, float w, float h,
	float s0, float t0, float s1, float t1,
	const float* color, void* material)
{
	if (features::menuBgTint && !functions::isInGameNotSpectating() && ImGui::GetCurrentContext())
	{
		const ImVec2 disp = ImGui::GetIO().DisplaySize;
		// The frontend's smoke background is one fullscreen quad anchored at the origin.
		if (disp.x > 0.f && disp.y > 0.f &&
			x <= 2.f && y <= 2.f &&
			w >= disp.x * 0.90f && h >= disp.y * 0.90f)
		{
			const ImVec4& c = features::menu_bg_color;
			const float tint[4] = { c.x, c.y, c.z, color ? color[3] : 1.0f };
			return DrawStretchPicOriginal(x, y, w, h, s0, t0, s1, t1, tint, material);
		}
	}

	return DrawStretchPicOriginal(x, y, w, h, s0, t0, s1, t1, color, material);
}
