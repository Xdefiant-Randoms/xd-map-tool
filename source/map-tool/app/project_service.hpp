#pragma once
#include <filesystem>
#include <memory>
#include <string>

#include "app/bridge.hpp"
#include "scene/scene.hpp"

namespace map_tool::app::project_service
{
	void open_for_scene(const std::shared_ptr<const scene::scene>& scene, const std::filesystem::path& exe_dir);

	bool handles(const std::string& method, const std::string& path);
	bool is_async(const std::string& method, const std::string& path);
	bridge::result handle(const std::shared_ptr<const scene::scene>& scene, const std::string& method, const std::string& path,
	                      const std::string& body, const std::filesystem::path& exe_dir);

	bool dirty();
	std::string file_name();
}
