#pragma once

// ---------------------------------------------------------------------------
// ASLR-aware addressing for the x64 iw4mp.exe (2026-08 build).
//
// The pre-2026-09 x86 binary had a fixed ImageBase (0x400000) with no ASLR, so
// every entry in offsets.hpp could be a raw VA that was literally correct at
// runtime. The x64 rebuild sets DYNAMIC_BASE + HIGH_ENTROPY_VA (confirmed in
// notes/x64-migration-phase0-results.md), so the module loads somewhere new on
// every launch and a hardcoded VA is meaningless.
//
// The rule for this codebase is therefore:
//
//   *** EVERY constant in iw4::offsets is an RVA (offset from the PE
//   *** ImageBase 0x140000000), NEVER a runtime address. Resolve it with
//   *** iw4::va() before dereferencing, calling, or patching.
//
// iw4::InitBase() must run before anything touches an address; hooks::Setup()
// calls it first.
//
// Unresolved offsets
// ------------------
// Phase 2 of the x64 migration re-derived the addresses the tool actually
// needs, but not every one of them - some belong to features outside the
// migration's scope, and some could not be pinned down from static analysis
// with enough confidence to be safe (see notes/phase2-results.md). Those are
// deliberately left as iw4::kUnresolved rather than carrying a stale x86 value
// or a guess.
//
// kUnresolved is 0, and va() maps it to 0 rather than to baseAddress. That
// makes an unresolved offset an obvious null pointer - so a guarded call site
// no-ops instead of reading, writing, or byte-patching an address that means
// nothing in this binary. Guessing here is not a neutral choice: several of
// these offsets are used as byte-patch targets in the middle of the engine's
// instruction stream, where a wrong address is a crash or silent code
// corruption, not a feature that quietly fails.
// ---------------------------------------------------------------------------

#define WIN32_LEAN_AND_MEAN
#include <Windows.h>

#include <cstdint>
#include <cstring>

namespace iw4
{
	// Sentinel for "not re-derived for the x64 binary yet". See the note above.
	inline constexpr std::uintptr_t kUnresolved = 0;

	// Runtime load address of iw4mp.exe, set once by InitBase().
	inline std::uintptr_t baseAddress = 0;

	inline bool baseReady() noexcept
	{
		return baseAddress != 0;
	}

	// True when `rva` is a real re-derived offset and the module base is known.
	inline bool resolved(std::uintptr_t rva) noexcept
	{
		return rva != kUnresolved && baseAddress != 0;
	}

	// RVA -> runtime VA. Returns 0 (not baseAddress) for an unresolved offset so
	// that callers which forget to check still fault on an obvious null rather
	// than quietly poking the PE header.
	inline std::uintptr_t va(std::uintptr_t rva) noexcept
	{
		return resolved(rva) ? baseAddress + rva : 0;
	}

	template <typename T>
	inline T* ptr(std::uintptr_t rva) noexcept
	{
		return reinterpret_cast<T*>(va(rva));
	}

	// Resolve the game module. Safe to call more than once.
	inline bool InitBase() noexcept
	{
		if (baseAddress != 0)
		{
			return true;
		}
		// The injected DLL lives inside iw4mp.exe, so the main module handle is
		// the game's own load base. GetModuleHandleA(nullptr) is used as a
		// fallback in case the executable is ever renamed.
		HMODULE module = GetModuleHandleA("iw4mp.exe");
		if (!module)
		{
			module = GetModuleHandleA(nullptr);
		}
		baseAddress = reinterpret_cast<std::uintptr_t>(module);
		return baseAddress != 0;
	}

	// Byte-signature guard. CLAUDE.md requires every call into an engine
	// function to be signature-checked at init - that matters more than ever
	// now, because there is no pre-patch binary left to fall back on if a
	// future update moves things again (see the phase 0 notes).
	//
	// Returns false for an unresolved offset, so an unresolved function can
	// never pass the guard.
	inline bool signatureMatches(std::uintptr_t rva, const unsigned char* signature, std::size_t length) noexcept
	{
		if (!resolved(rva) || !signature || length == 0)
		{
			return false;
		}
		const void* const site = reinterpret_cast<const void*>(va(rva));
		__try
		{
			return std::memcmp(site, signature, length) == 0;
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
			return false;
		}
	}
}
