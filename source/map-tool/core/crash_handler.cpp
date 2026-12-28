#include "core/crash_handler.hpp"

#include <csignal>
#include <cstdio>
#include <ctime>
#include <format>
#include <fstream>
#include <mutex>
#include <string>

#include <windows.h>
#include <dbghelp.h>

#include "core/log.hpp"

#pragma comment(lib, "dbghelp.lib")

namespace map_tool::crash_handler
{
	namespace
	{
		std::filesystem::path folder;
		DWORD main_thread = 0;
		std::once_flag reported;

		std::string timestamp()
		{
			tm local{};
			const auto now = _time64(nullptr);
			_localtime64_s(&local, &now);
			char text[64]{};
			strftime(text, sizeof(text), "%Y-%m-%d-%H-%M-%S", &local);
			return text;
		}

		const char* exception_name(const DWORD code)
		{
			switch (code)
			{
			case EXCEPTION_ACCESS_VIOLATION: return "ACCESS_VIOLATION";
			case EXCEPTION_STACK_OVERFLOW: return "STACK_OVERFLOW";
			case EXCEPTION_INT_DIVIDE_BY_ZERO: return "INT_DIVIDE_BY_ZERO";
			case EXCEPTION_ILLEGAL_INSTRUCTION: return "ILLEGAL_INSTRUCTION";
			case EXCEPTION_IN_PAGE_ERROR: return "IN_PAGE_ERROR";
			case EXCEPTION_PRIV_INSTRUCTION: return "PRIV_INSTRUCTION";
			case EXCEPTION_ARRAY_BOUNDS_EXCEEDED: return "ARRAY_BOUNDS_EXCEEDED";
			case EXCEPTION_DATATYPE_MISALIGNMENT: return "DATATYPE_MISALIGNMENT";
			case EXCEPTION_BREAKPOINT: return "BREAKPOINT";
			case 0xC0000409: return "STACK_BUFFER_OVERRUN / FAST_FAIL (abort)";
			case 0xE06D7363: return "C++ EXCEPTION";
			default: return "UNKNOWN";
			}
		}

		std::string module_of(const DWORD64 address)
		{
			HMODULE module = nullptr;
			if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
			        reinterpret_cast<LPCSTR>(address), &module) || !module)
			{
				return "?";
			}
			char path[MAX_PATH]{};
			GetModuleFileNameA(module, path, MAX_PATH);
			return std::format("{}+0x{:X}", std::filesystem::path(path).filename().string(), address - reinterpret_cast<DWORD64>(module));
		}

		std::string call_stack(CONTEXT context)
		{
			const HANDLE process = GetCurrentProcess();
			const HANDLE thread = GetCurrentThread();
			SymSetOptions(SYMOPT_LOAD_LINES | SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS);
			char exe[MAX_PATH]{};
			GetModuleFileNameA(nullptr, exe, MAX_PATH);
			const auto exe_dir = std::filesystem::path(exe).parent_path();
			const auto search = (exe_dir.string() + ";" + (exe_dir / "build_comps").string());
			SymInitialize(process, search.c_str(), TRUE);

			STACKFRAME64 frame{};
			frame.AddrPC.Offset = context.Rip;
			frame.AddrPC.Mode = AddrModeFlat;
			frame.AddrFrame.Offset = context.Rbp;
			frame.AddrFrame.Mode = AddrModeFlat;
			frame.AddrStack.Offset = context.Rsp;
			frame.AddrStack.Mode = AddrModeFlat;

			std::string out;
			for (int depth = 0; depth < 48; ++depth)
			{
				if (!StackWalk64(IMAGE_FILE_MACHINE_AMD64, process, thread, &frame, &context, nullptr, SymFunctionTableAccess64,
				        SymGetModuleBase64, nullptr) || !frame.AddrPC.Offset)
				{
					break;
				}
				const DWORD64 address = frame.AddrPC.Offset;
				alignas(SYMBOL_INFO) char buffer[sizeof(SYMBOL_INFO) + 512]{};
				auto* symbol = reinterpret_cast<SYMBOL_INFO*>(buffer);
				symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
				symbol->MaxNameLen = 511;
				DWORD64 displacement = 0;
				std::string name = SymFromAddr(process, address, &displacement, symbol) ? std::format("{}+0x{:X}", symbol->Name, displacement) : "?";
				IMAGEHLP_LINE64 line{};
				line.SizeOfStruct = sizeof(line);
				DWORD line_displacement = 0;
				std::string where;
				if (SymGetLineFromAddr64(process, address, &line_displacement, &line))
				{
					where = std::format("  {}:{}", std::filesystem::path(line.FileName).filename().string(), line.LineNumber);
				}
				out += std::format("  #{:02} {}  {}{}\r\n", depth, module_of(address), name, where);
			}
			SymCleanup(process);
			return out;
		}

		void report(EXCEPTION_POINTERS* info, const char* origin)
		{
			std::call_once(reported, [&] {
				const auto stamp = timestamp();
				const auto* record = info->ExceptionRecord;
				const auto* ctx = info->ContextRecord;
				std::string text = std::format("xd_map_tool crash report ({})\r\n\r\n", origin);
				text += std::format("Exception: 0x{:08X} ({})\r\n", record->ExceptionCode, exception_name(record->ExceptionCode));
				text += std::format("Address:   0x{:X} [{}]\r\n", reinterpret_cast<DWORD64>(record->ExceptionAddress),
				    module_of(reinterpret_cast<DWORD64>(record->ExceptionAddress)));
				text += std::format("Thread:    {} ({})\r\n", GetCurrentThreadId(), GetCurrentThreadId() == main_thread ? "UI thread" : "worker / render thread");
				if (record->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && record->NumberParameters >= 2)
				{
					text += std::format("Access:    {} 0x{:X}\r\n", record->ExceptionInformation[0] == 1 ? "write to" : "read from", record->ExceptionInformation[1]);
				}
				text += "\r\nCall stack:\r\n" + call_stack(*ctx);
				text += std::format("\r\nRegisters:\r\n  rax={:016X} rbx={:016X} rcx={:016X} rdx={:016X}\r\n  rsi={:016X} rdi={:016X} rbp={:016X} rsp={:016X}\r\n"
				                    "  r8 ={:016X} r9 ={:016X} r10={:016X} r11={:016X}\r\n  r12={:016X} r13={:016X} r14={:016X} r15={:016X}\r\n  rip={:016X}\r\n",
				    ctx->Rax, ctx->Rbx, ctx->Rcx, ctx->Rdx, ctx->Rsi, ctx->Rdi, ctx->Rbp, ctx->Rsp, ctx->R8, ctx->R9, ctx->R10, ctx->R11, ctx->R12,
				    ctx->R13, ctx->R14, ctx->R15, ctx->Rip);

				std::error_code ignored;
				std::filesystem::create_directories(folder, ignored);
				const auto txt = folder / ("crash-" + stamp + ".txt");
				const auto dmp = folder / ("crash-" + stamp + ".dmp");
				std::ofstream(txt, std::ios::binary) << text;
				const HANDLE file = CreateFileW(dmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
				if (file != INVALID_HANDLE_VALUE)
				{
					MINIDUMP_EXCEPTION_INFORMATION exception{GetCurrentThreadId(), info, FALSE};
					MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), file,
					    static_cast<MINIDUMP_TYPE>(MiniDumpWithIndirectlyReferencedMemory | MiniDumpWithThreadInfo | MiniDumpWithUnloadedModules |
					        MiniDumpWithProcessThreadData | MiniDumpIgnoreInaccessibleMemory),
					    &exception, nullptr, nullptr);
					CloseHandle(file);
				}
				log::error("CRASH: {} - report {}", text.substr(0, text.find("\r\n\r\nRegisters")), txt.string());
				std::fflush(stderr);
				const auto message = std::format("The map tool crashed ({}).\n\nA report was written to:\n{}\n\nSend that file (and the .dmp beside it) to get it fixed.",
				    exception_name(record->ExceptionCode), txt.string());
				MessageBoxA(nullptr, message.c_str(), "XDefiant Map Tool crashed", MB_ICONERROR | MB_OK | MB_TOPMOST);
			});
		}

		LONG WINAPI unhandled(EXCEPTION_POINTERS* info)
		{
			report(info, "unhandled exception");
			return EXCEPTION_EXECUTE_HANDLER;
		}

		void on_abort(int)
		{
			CONTEXT context{};
			RtlCaptureContext(&context);
			EXCEPTION_RECORD record{};
			record.ExceptionCode = 0xC0000409;
			record.ExceptionAddress = reinterpret_cast<PVOID>(context.Rip);
			EXCEPTION_POINTERS info{&record, &context};
			report(&info, "abort()");
			TerminateProcess(GetCurrentProcess(), 3);
		}
	}

	void install(const std::filesystem::path& log_directory)
	{
		folder = log_directory;
		main_thread = GetCurrentThreadId();
		std::error_code ignored;
		std::filesystem::create_directories(folder, ignored);
		FILE* redirected = nullptr;
		_wfreopen_s(&redirected, (folder / "stderr.log").c_str(), L"w", stderr);
		std::setvbuf(stderr, nullptr, _IONBF, 0);
		SetUnhandledExceptionFilter(unhandled);
		std::signal(SIGABRT, on_abort);
		_set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
		std::set_terminate([] { on_abort(SIGABRT); });
		log::info("crash handler installed (reports in {})", folder.string());
	}
}
