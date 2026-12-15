#include "crash_log.hpp"

#define WIN32_LEAN_AND_MEAN
#include <Windows.h>
#include <psapi.h>

#include <cstdarg>
#include <cstdio>
#include <intrin.h>

// Runs inside a crashed process, so it avoids the heap and C++ objects: fixed
// buffers on the stack or in static storage, Win32 file I/O, and __try around
// every read of possibly corrupt memory.
namespace
{
	constexpr ULONG_PTR iw4ImageBase = 0x140000000;  // IDA's base for iw4mp.exe

	char logDirectory[MAX_PATH];
	HMODULE thisModule = nullptr;
	LPTOP_LEVEL_EXCEPTION_FILTER previousFilter = nullptr;
	volatile LONG handling = 0;
	volatile DWORD chainingThread = 0;
	DWORD crashedThread = 0;
	char fatalMessage[1024];  // set for engine fatal errors instead of exceptions

	struct Log
	{
		HANDLE file;

		void write(const char* format, ...)
		{
			char line[512];
			va_list args;
			va_start(args, format);
			const int length = _vsnprintf_s(line, sizeof(line), _TRUNCATE, format, args);
			va_end(args);
			DWORD written;
			WriteFile(file, line, length < 0 ? static_cast<DWORD>(sizeof(line) - 1) : static_cast<DWORD>(length),
				&written, nullptr);
		}
	};

	const char* exceptionName(DWORD code)
	{
		switch (code)
		{
		case EXCEPTION_ACCESS_VIOLATION: return "ACCESS_VIOLATION";
		case EXCEPTION_ARRAY_BOUNDS_EXCEEDED: return "ARRAY_BOUNDS_EXCEEDED";
		case EXCEPTION_BREAKPOINT: return "BREAKPOINT";
		case EXCEPTION_DATATYPE_MISALIGNMENT: return "DATATYPE_MISALIGNMENT";
		case EXCEPTION_FLT_DIVIDE_BY_ZERO: return "FLT_DIVIDE_BY_ZERO";
		case EXCEPTION_FLT_INVALID_OPERATION: return "FLT_INVALID_OPERATION";
		case EXCEPTION_ILLEGAL_INSTRUCTION: return "ILLEGAL_INSTRUCTION";
		case EXCEPTION_IN_PAGE_ERROR: return "IN_PAGE_ERROR";
		case EXCEPTION_INT_DIVIDE_BY_ZERO: return "INT_DIVIDE_BY_ZERO";
		case EXCEPTION_PRIV_INSTRUCTION: return "PRIV_INSTRUCTION";
		case EXCEPTION_STACK_OVERFLOW: return "STACK_OVERFLOW";
		case 0xC0000374: return "HEAP_CORRUPTION";
		case 0xE06D7363: return "C++ exception (uncaught throw)";
		default: return "unknown";
		}
	}

	// "module+0xRVA", plus the IDA address for iw4mp.exe.
	void describeAddress(Log& log, ULONG_PTR address)
	{
		HMODULE module = nullptr;
		char path[MAX_PATH] = "?";
		if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
				reinterpret_cast<LPCSTR>(address), &module) && module)
		{
			GetModuleFileNameA(module, path, sizeof(path));
			const char* name = path;
			for (const char* p = path; *p; ++p)
				if (*p == '\\' || *p == '/')
					name = p + 1;
			const ULONG_PTR rva = address - reinterpret_cast<ULONG_PTR>(module);
			if (module == GetModuleHandleA(nullptr))
				log.write("0x%016llX  %s+0x%llX  (IDA 0x%llX)\r\n", static_cast<unsigned long long>(address), name,
					static_cast<unsigned long long>(rva), static_cast<unsigned long long>(iw4ImageBase + rva));
			else
				log.write("0x%016llX  %s+0x%llX\r\n", static_cast<unsigned long long>(address), name,
					static_cast<unsigned long long>(rva));
			return;
		}
		log.write("0x%016llX  (no module)\r\n", static_cast<unsigned long long>(address));
	}

	bool isCode(ULONG_PTR address)
	{
		MEMORY_BASIC_INFORMATION info;
		if (!VirtualQuery(reinterpret_cast<LPCVOID>(address), &info, sizeof(info)) || info.State != MEM_COMMIT
			|| info.Type != MEM_IMAGE)
			return false;
		return (info.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)) != 0;
	}

	void writeStackTrace(Log& log, const CONTEXT& start)
	{
		CONTEXT context = start;
		__try
		{
			for (int frame = 0; frame < 48 && context.Rip; ++frame)
			{
				log.write("  #%02d ", frame);
				describeAddress(log, context.Rip);
				DWORD64 imageBase = 0;
				auto* function = RtlLookupFunctionEntry(context.Rip, &imageBase, nullptr);
				if (function)
				{
					void* handlerData = nullptr;
					DWORD64 establisher = 0;
					RtlVirtualUnwind(UNW_FLAG_NHANDLER, imageBase, context.Rip, function, &context,
						&handlerData, &establisher, nullptr);
				}
				else
				{
					// Leaf function, or code without unwind data (e.g. a hook
					// trampoline): the return address is on top of the stack.
					context.Rip = *reinterpret_cast<DWORD64*>(context.Rsp);
					context.Rsp += 8;
				}
			}
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
			log.write("  (stack walk stopped: unreadable frame)\r\n");
		}
	}

	// Backup for when the unwinder gets lost: code addresses found on the stack.
	void writeStackScan(Log& log, ULONG_PTR rsp)
	{
		int found = 0;
		__try
		{
			for (int slot = 0; slot < 512 && found < 32; ++slot)
			{
				const ULONG_PTR value = reinterpret_cast<const ULONG_PTR*>(rsp)[slot];
				if (isCode(value))
				{
					log.write("  [rsp+0x%03X] ", slot * 8);
					describeAddress(log, value);
					++found;
				}
			}
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
			log.write("  (end of readable stack)\r\n");
		}
	}

	void writeModules(Log& log)
	{
		HMODULE modules[256];
		DWORD needed = 0;
		if (!K32EnumProcessModules(GetCurrentProcess(), modules, sizeof(modules), &needed))
			return;
		const DWORD count = needed / sizeof(HMODULE) < 256 ? needed / sizeof(HMODULE) : 256;
		for (DWORD i = 0; i < count; ++i)
		{
			char path[MAX_PATH] = "?";
			MODULEINFO info{};
			GetModuleFileNameA(modules[i], path, sizeof(path));
			K32GetModuleInformation(GetCurrentProcess(), modules[i], &info, sizeof(info));
			log.write("  0x%016llX - 0x%016llX  %s\r\n",
				static_cast<unsigned long long>(reinterpret_cast<ULONG_PTR>(info.lpBaseOfDll)),
				static_cast<unsigned long long>(reinterpret_cast<ULONG_PTR>(info.lpBaseOfDll) + info.SizeOfImage), path);
		}
	}

	void writeReport(EXCEPTION_POINTERS* pointers)
	{
		SYSTEMTIME time;
		GetLocalTime(&time);
		char path[MAX_PATH + 64];
		_snprintf_s(path, sizeof(path), _TRUNCATE, "%scrash_%04u-%02u-%02u_%02u-%02u-%02u.txt", logDirectory,
			time.wYear, time.wMonth, time.wDay, time.wHour, time.wMinute, time.wSecond);
		Log log{ CreateFileA(path, GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr) };
		if (log.file == INVALID_HANDLE_VALUE)
			return;

		const EXCEPTION_RECORD& record = *pointers->ExceptionRecord;
		const CONTEXT& c = *pointers->ContextRecord;
		log.write("mw2degentool crash report\r\n");
		log.write("Time:      %04u-%02u-%02u %02u:%02u:%02u\r\n", time.wYear, time.wMonth, time.wDay,
			time.wHour, time.wMinute, time.wSecond);
		log.write("DLL built: %s %s\r\n", __DATE__, __TIME__);
		log.write("Thread:    %lu\r\n\r\n", crashedThread);

		if (fatalMessage[0])
		{
			log.write("Engine fatal error (Sys_Error): %s\r\n", fatalMessage);
			log.write("Called from: ");
		}
		else
		{
			log.write("Exception: 0x%08lX %s\r\n", record.ExceptionCode, exceptionName(record.ExceptionCode));
			log.write("Address:   ");
		}
		describeAddress(log, reinterpret_cast<ULONG_PTR>(record.ExceptionAddress));
		if ((record.ExceptionCode == EXCEPTION_ACCESS_VIOLATION || record.ExceptionCode == EXCEPTION_IN_PAGE_ERROR)
			&& record.NumberParameters >= 2)
		{
			const ULONG_PTR kind = record.ExceptionInformation[0];
			log.write("Fault:     %s 0x%016llX\r\n",
				kind == 0 ? "read of" : kind == 1 ? "write to" : kind == 8 ? "execute at" : "access to",
				static_cast<unsigned long long>(record.ExceptionInformation[1]));
		}

		log.write("\r\nRegisters:\r\n");
		log.write("  RAX %016llX  RBX %016llX  RCX %016llX  RDX %016llX\r\n", c.Rax, c.Rbx, c.Rcx, c.Rdx);
		log.write("  RSI %016llX  RDI %016llX  RBP %016llX  RSP %016llX\r\n", c.Rsi, c.Rdi, c.Rbp, c.Rsp);
		log.write("  R8  %016llX  R9  %016llX  R10 %016llX  R11 %016llX\r\n", c.R8, c.R9, c.R10, c.R11);
		log.write("  R12 %016llX  R13 %016llX  R14 %016llX  R15 %016llX\r\n", c.R12, c.R13, c.R14, c.R15);
		log.write("  RIP %016llX  EFLAGS %08lX\r\n", c.Rip, c.EFlags);

		log.write("\r\nStack trace:\r\n");
		writeStackTrace(log, c);
		log.write("\r\nCode addresses on the stack:\r\n");
		writeStackScan(log, static_cast<ULONG_PTR>(c.Rsp));
		log.write("\r\nModules:\r\n");
		writeModules(log);
		log.write("\r\nmw2degentool.dll addresses are RVAs: open Build\\mw2degentool.pdb to resolve them.\r\n");

		FlushFileBuffers(log.file);
		CloseHandle(log.file);
	}

	DWORD WINAPI reportThread(void* pointers)
	{
		__try
		{
			writeReport(static_cast<EXCEPTION_POINTERS*>(pointers));
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
		}
		return 0;
	}

	LONG WINAPI filter(EXCEPTION_POINTERS* pointers)
	{
		// Another filter that chains back to this one would otherwise loop.
		if (chainingThread == GetCurrentThreadId())
			return EXCEPTION_CONTINUE_SEARCH;

		// One report per process: a second fault while reporting, or on
		// another thread, goes straight to the previous filter.
		if (InterlockedExchange(&handling, 1) == 0 && pointers && pointers->ExceptionRecord && pointers->ContextRecord)
		{
			crashedThread = GetCurrentThreadId();
			// Report from a fresh stack so a stack overflow can still be
			// logged. The timeout covers a crash while the loader lock is held.
			if (HANDLE thread = CreateThread(nullptr, 256 * 1024, &reportThread, pointers, 0, nullptr))
			{
				WaitForSingleObject(thread, 10000);
				CloseHandle(thread);
			}
			else
			{
				reportThread(pointers);
			}
		}

		if (!previousFilter)
			return EXCEPTION_CONTINUE_SEARCH;
		chainingThread = GetCurrentThreadId();
		const LONG result = previousFilter(pointers);
		chainingThread = 0;
		return result;
	}
}

namespace crash_log
{
	void install() noexcept
	{
		if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
				reinterpret_cast<LPCSTR>(&install), &thisModule)
			|| !GetModuleFileNameA(thisModule, logDirectory, sizeof(logDirectory)))
		{
			logDirectory[0] = '\0';  // fall back to the working directory
		}
		else
		{
			char* slash = nullptr;
			for (char* p = logDirectory; *p; ++p)
				if (*p == '\\' || *p == '/')
					slash = p;
			if (slash)
				slash[1] = '\0';
			else
				logDirectory[0] = '\0';
		}
		keepInstalled();
	}

	void writeFatalError(const char* message, void* caller) noexcept
	{
		if (InterlockedExchange(&handling, 1) != 0)
			return;
		strncpy_s(fatalMessage, message && *message ? message : "(no message)", _TRUNCATE);
		CONTEXT context{};
		RtlCaptureContext(&context);
		EXCEPTION_RECORD record{};
		record.ExceptionAddress = caller ? caller : _ReturnAddress();
		EXCEPTION_POINTERS pointers{ &record, &context };
		crashedThread = GetCurrentThreadId();
		reportThread(&pointers);
	}

	void sysErrorHook(const char* format, ...)
	{
		char message[1024];
		va_list args;
		va_start(args, format);
		_vsnprintf_s(message, sizeof(message), _TRUNCATE, format ? format : "", args);
		va_end(args);
		writeFatalError(message, _ReturnAddress());
		sysErrorOriginal("%s", message);
	}

	void keepInstalled() noexcept
	{
		const auto previous = SetUnhandledExceptionFilter(&filter);
		if (previous != &filter)
			previousFilter = previous;
	}
}
