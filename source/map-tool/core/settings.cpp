#include "core/settings.hpp"

#include <fstream>
#include <mutex>

namespace map_tool::settings
{
	namespace
	{
		std::mutex mutex;
		std::filesystem::path file_path;
		values current;

		std::filesystem::path default_gatekept()
		{
			const std::filesystem::path guess = "../xd-server";
			std::error_code ignored;
			return std::filesystem::exists(guess / "htdocs", ignored) ? guess : std::filesystem::path{};
		}
	}

	void load(const std::filesystem::path& file)
	{
		std::lock_guard lock(mutex);
		file_path = file;
		current = values{};
		std::ifstream stream(file);
		std::string line;
		while (std::getline(stream, line))
		{
			if (!line.empty() && line.back() == '\r')
			{
				line.pop_back();
			}
			const auto eq = line.find('=');
			if (eq == std::string::npos)
			{
				continue;
			}
			const auto key = line.substr(0, eq);
			const auto value = line.substr(eq + 1);
			if (key == "pack_root")
			{
				current.pack_root = std::filesystem::path(value);
			}
			else if (key == "gatekept_root")
			{
				current.gatekept_root = std::filesystem::path(value);
			}
			else if (key == "last_map")
			{
				current.last_map = value;
			}
			else if (key == "captures_root")
			{
				current.captures_root = std::filesystem::path(value);
			}
			else if (key == "greyhound_exe")
			{
				current.greyhound_exe = std::filesystem::path(value);
			}
			else if (key == "python_exe")
			{
				current.python_exe = std::filesystem::path(value);
			}
		}
		if (current.gatekept_root.empty())
		{
			current.gatekept_root = default_gatekept();
		}
	}

	void save()
	{
		std::lock_guard lock(mutex);
		if (file_path.empty())
		{
			return;
		}
		std::error_code ignored;
		std::filesystem::create_directories(file_path.parent_path(), ignored);
		std::ofstream stream(file_path, std::ios::trunc);
		stream << "pack_root=" << current.pack_root.string() << '\n';
		stream << "gatekept_root=" << current.gatekept_root.string() << '\n';
		stream << "last_map=" << current.last_map << '\n';
		stream << "captures_root=" << current.captures_root.string() << '\n';
		stream << "greyhound_exe=" << current.greyhound_exe.string() << '\n';
		stream << "python_exe=" << current.python_exe.string() << '\n';
	}

	values& get() { return current; }

	std::filesystem::path scene_dir() { return current.gatekept_root / "htdocs" / "assets" / "scene"; }
	std::filesystem::path atlas_dir() { return current.gatekept_root / "htdocs" / "assets" / "atlas"; }
	std::filesystem::path collision_dir() { return current.gatekept_root / "data" / "collision"; }
}
