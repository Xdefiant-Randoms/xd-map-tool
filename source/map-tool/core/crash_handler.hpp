#pragma once
#include <filesystem>

namespace map_tool::crash_handler
{
	void install(const std::filesystem::path& log_directory);
}
