#pragma once

#include <cstdint>

#include "addressing.hpp"
#include "offsets.hpp"

// ---------------------------------------------------------------------------
// Engine function entry points.
//
// These used to be file-scope function POINTERS initialised from literal x86
// addresses at static-init time. That cannot work on the x64 build for two
// independent reasons:
//   1. ASLR - there is no address to bake in; the base is only known once the
//      module is loaded, which is after static initialisers have run.
//   2. Every one of those literals is a dead x86 address anyway.
//
// Verified wrappers resolve an RVA through iw4::va() at the call. The server
// command wrapper queues an owned copy for game-thread dispatch instead.
// That keeps all ~500 existing call sites compiling unchanged while making an
// unresolved function a silent no-op instead of a call through a wild pointer.
//
// x64 has a single calling convention, so the __cdecl specifiers that used to
// be on these typedefs are gone - they described an x86-only convention.
// ---------------------------------------------------------------------------

namespace iw4hooks
{
	// Cbuf_AddText was re-derived for x64 (see the derivation comment on
	// iw4::offsets::Cbuf_AddText). The
	// signature guard runs once, lazily, and a mismatch permanently disables
	// the call rather than letting it fire into a moved function.
	inline bool cbufAddTextUsable() noexcept
	{
		static const bool ok = iw4::signatureMatches(
			iw4::offsets::Cbuf_AddText,
			iw4::offsets::Cbuf_AddTextSignature,
			sizeof(iw4::offsets::Cbuf_AddTextSignature));
		return ok;
	}

	// Setup enables this only when Com_Frame and all server bindings are usable.
	void setServerCommandQueueActive(bool active);
	void applyPendingServerCommands(); // Com_Frame only, including idle frames.
	bool serverCommandsReady();
	// Reads a thread-safe status snapshot; does not access engine memory.
	const char* serverCommandUnavailableReason();
	std::size_t pendingServerCommands();
}

using Cbuf_AddText_t = void(*)(int localClientNum, const char* text);

inline void Cbuf_AddText(int localClientNum, const char* text)
{
	if (!text || !iw4hooks::cbufAddTextUsable())
	{
		return;
	}
	reinterpret_cast<Cbuf_AddText_t>(iw4::va(iw4::offsets::Cbuf_AddText))(localClientNum, text);
}

// Returns whether a copy was queued, not confirmation of client execution.
// clientNum -1 broadcasts to the connected-client snapshot; 0..17 selects one.
// commandType is the native 0 (can-ignore) or 1 (reliable) enum value.
bool SV_GameSendServerCommand(int clientNum, int commandType, const char* command);

// ---------------------------------------------------------------------------
// NOT RE-DERIVED for the x64 binary.
//
// These belong to Host-page / Dedigamer features that are outside the Phase 2
// tier list (which covers the tool booting, the dvar path, and the movement
// features that already worked: elevators, bounces, noclip, save/load, network
// optimisation). None of them has a name string in the binary, so each needs
// its own xref hunt; that is follow-up work, not a guess to make now.
//
// Each is a no-op until re-derived. See notes/phase2-results.md.
// ---------------------------------------------------------------------------

inline void Cbuf_AddCall(int /*localClientNum*/, void* /*func*/) {}
inline void OpenMenu(int /*localClientNum*/, const char* /*menuName*/) {}
inline void SV_SpawnServer(char* /*name*/, int /*a*/, int /*b*/) {}
inline void BalanceTeams(void* /*party*/) {}
inline void MapRestart(int /*fastRestart*/, int /*unknown*/) {}
inline void CL_AddReliableCommand(int /*localClientNum*/, const char* /*command*/) {}
