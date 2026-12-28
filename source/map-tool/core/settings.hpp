#pragma once
#include <filesystem>
#include <string>

namespace map_tool::settings
{
	struct values
	{
		std::filesystem::path pack_root;
		std::filesystem::path gatekept_root;
		std::string last_map;
		std::filesystem::path captures_root;
		std::filesystem::path greyhound_exe;
		std::filesystem::path python_exe;
	};

	void load(const std::filesystem::path& file);
	void save();
	values& get();

	std::filesystem::path scene_dir();
	std::filesystem::path atlas_dir();
	std::filesystem::path collision_dir();
}
