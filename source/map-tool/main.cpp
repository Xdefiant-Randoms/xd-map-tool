#include <filesystem>
#include <string>

#include <windows.h>

#include <shellapi.h>

#include "app/window.hpp"
#include "core/crash_handler.hpp"
#include "core/log.hpp"
#include "core/settings.hpp"

namespace
{
	struct command_line
	{
		std::wstring ui_directory;
		bool dev_tools = false;
		int debug_port = 0;
	};

	command_line parse_command_line()
	{
		command_line out;
		int count = 0;
		LPWSTR* parts = CommandLineToArgvW(GetCommandLineW(), &count);
		if (!parts)
		{
			return out;
		}
		for (int i = 1; i < count; ++i)
		{
			const std::wstring argument = parts[i];
			if (argument == L"--ui-dir" && i + 1 < count)
			{
				out.ui_directory = parts[++i];
			}
			else if (argument == L"--dev")
			{
				out.dev_tools = true;
			}
			else if (argument == L"--debug-port" && i + 1 < count)
			{
				out.debug_port = _wtoi(parts[++i]);
			}
		}
		LocalFree(parts);
		return out;
	}

	std::filesystem::path exe_directory()
	{
		wchar_t buffer[MAX_PATH]{};
		const DWORD length = GetModuleFileNameW(nullptr, buffer, MAX_PATH);
		return std::filesystem::path(std::wstring(buffer, length)).parent_path();
	}
}

int main()
{
	const auto root = exe_directory();
	SetCurrentDirectoryW(root.c_str());
	SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
	CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

	map_tool::log::init(root / "logs" / "map_tool.log");
	map_tool::crash_handler::install(root / "logs");
	map_tool::settings::load(root / "settings" / "map_tool.cfg");
	map_tool::log::info("xd_map_tool starting in {}", root.string());

	const auto args = parse_command_line();
	map_tool::app::window main_window;
	map_tool::app::window::options options;
	options.ui_directory = args.ui_directory;
	options.dev_tools = args.dev_tools;
	options.debug_port = args.debug_port;
	if (!main_window.create(GetModuleHandleW(nullptr), options))
	{
		return 1;
	}
	return main_window.run();
}
