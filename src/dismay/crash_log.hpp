#pragma once

// Writes crash_<date>_<time>.txt next to the DLL when the game crashes with an
// unhandled exception, then hands the crash to the previous filter.
namespace crash_log
{
	// Call once, as early as possible.
	void install() noexcept;

	// Call periodically: re-installs the filter if something replaced it,
	// chaining to the replacement.
	void keepInstalled() noexcept;

	// Engine fatal errors (Sys_Error message boxes) are not exceptions; the
	// Sys_Error detour reports them through this, with the caller's stack.
	void writeFatalError(const char* message, void* caller = nullptr) noexcept;

	// Sys_Error(fmt, ...), verified against iw4mp 2.0.14 (MCP :13337, 2026-10-04).
	inline constexpr unsigned long long sysErrorRva = 0x2939B0;
	inline constexpr unsigned char sysErrorSignature[] = {
		0x48, 0x89, 0x4C, 0x24, 0x08, 0x48, 0x89, 0x54, 0x24, 0x10, 0x4C, 0x89,
		0x44, 0x24, 0x18, 0x4C, 0x89, 0x4C, 0x24, 0x20, 0xB8, 0x58, 0x10, 0x00, 0x00
	};
	using SysErrorFn = void (*)(const char* format, ...);
	inline SysErrorFn sysErrorOriginal = nullptr;
	void sysErrorHook(const char* format, ...);
}
