#include "capture/game_process.hpp"

#include <algorithm>

#include <psapi.h>
#include <tlhelp32.h>

#pragma comment(lib, "psapi.lib")

namespace map_tool::capture
{
	namespace
	{
		std::string narrow(const wchar_t* text)
		{
			const int length = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
			std::string out(length > 0 ? length - 1 : 0, '\0');
			if (length > 1)
			{
				WideCharToMultiByte(CP_UTF8, 0, text, -1, out.data(), length, nullptr, nullptr);
			}
			return out;
		}

		struct window_search
		{
			DWORD pid;
			std::string title;
		};

		BOOL CALLBACK find_window(HWND window, LPARAM param)
		{
			auto* search = reinterpret_cast<window_search*>(param);
			DWORD owner = 0;
			GetWindowThreadProcessId(window, &owner);
			if (owner != search->pid || !IsWindowVisible(window) || GetWindow(window, GW_OWNER))
			{
				return TRUE;
			}
			wchar_t title[256]{};
			if (GetWindowTextW(window, title, 256) > 0)
			{
				search->title = narrow(title);
				return FALSE;
			}
			return TRUE;
		}
	}

	std::vector<process_info> list_processes()
	{
		std::vector<process_info> out;
		const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
		if (snapshot == INVALID_HANDLE_VALUE)
		{
			return out;
		}
		PROCESSENTRY32W entry{};
		entry.dwSize = sizeof(entry);
		for (BOOL ok = Process32FirstW(snapshot, &entry); ok; ok = Process32NextW(snapshot, &entry))
		{
			window_search search{entry.th32ProcessID, {}};
			EnumWindows(find_window, reinterpret_cast<LPARAM>(&search));
			if (search.title.empty())
			{
				continue;
			}
			process_info info;
			info.pid = entry.th32ProcessID;
			info.exe = narrow(entry.szExeFile);
			info.title = search.title;
			if (const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, entry.th32ProcessID))
			{
				PROCESS_MEMORY_COUNTERS counters{};
				if (GetProcessMemoryInfo(process, &counters, sizeof(counters)))
				{
					info.memory_mb = counters.WorkingSetSize / (1024 * 1024);
				}
				CloseHandle(process);
			}
			out.push_back(std::move(info));
		}
		CloseHandle(snapshot);
		std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) { return a.memory_mb > b.memory_mb; });
		return out;
	}

	game_process::~game_process()
	{
		if (handle_)
		{
			CloseHandle(handle_);
		}
	}

	bool game_process::open(const uint32_t pid, std::string& error)
	{
		handle_ = OpenProcess(PROCESS_VM_READ | PROCESS_QUERY_INFORMATION, FALSE, pid);
		if (!handle_)
		{
			error = "cannot open the process for reading (error " + std::to_string(GetLastError()) + ")";
			return false;
		}
		pid_ = pid;
		const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
		MODULEENTRY32W module{};
		module.dwSize = sizeof(module);
		if (snapshot == INVALID_HANDLE_VALUE || !Module32FirstW(snapshot, &module))
		{
			error = "cannot list the process's modules";
			if (snapshot != INVALID_HANDLE_VALUE)
			{
				CloseHandle(snapshot);
			}
			return false;
		}
		exe_ = narrow(module.szModule);
		image_path_ = module.szExePath;
		base_ = reinterpret_cast<uint64_t>(module.modBaseAddr);
		size_ = module.modBaseSize;
		CloseHandle(snapshot);
		return true;
	}

	bool game_process::alive() const
	{
		DWORD code = 0;
		return handle_ && GetExitCodeProcess(handle_, &code) && code == STILL_ACTIVE;
	}

	bool game_process::read(const uint64_t address, void* out, const size_t size)
	{
		SIZE_T done = 0;
		if (!ReadProcessMemory(handle_, reinterpret_cast<LPCVOID>(address), out, size, &done) || done != size)
		{
			return false;
		}
		bytes_read_ += size;
		return true;
	}

	std::vector<uint8_t> game_process::read_bytes(const uint64_t address, const size_t size)
	{
		std::vector<uint8_t> out(size);
		for (size_t done = 0; done < size;)
		{
			const size_t chunk = std::min<size_t>(size - done, 1 << 20);
			if (!read(address + done, out.data() + done, chunk))
			{
				return {};
			}
			done += chunk;
		}
		return out;
	}

	std::optional<uint32_t> game_process::u32(const uint64_t address)
	{
		uint32_t v = 0;
		return read(address, &v, 4) ? std::optional(v) : std::nullopt;
	}

	std::optional<uint64_t> game_process::u64(const uint64_t address)
	{
		uint64_t v = 0;
		return read(address, &v, 8) ? std::optional(v) : std::nullopt;
	}

	bool game_process::readable(const uint64_t address, const size_t size) const
	{
		MEMORY_BASIC_INFORMATION info{};
		if (!VirtualQueryEx(handle_, reinterpret_cast<LPCVOID>(address), &info, sizeof(info)) || info.State != MEM_COMMIT ||
		    (info.Protect & (PAGE_NOACCESS | PAGE_GUARD)))
		{
			return false;
		}
		return address + size <= reinterpret_cast<uint64_t>(info.BaseAddress) + info.RegionSize;
	}
}
