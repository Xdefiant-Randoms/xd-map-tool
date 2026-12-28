#pragma once
#include <filesystem>
#include <string>

#include "capture/capture_job.hpp"
#include "capture/t9/assets.hpp"
#include "capture/t9/xpak.hpp"

namespace map_tool::capture::t9
{
	bool capture_placements(context& ctx, const asset_names& names, std::string& detail);
	bool capture_splines(context& ctx, std::string& detail);
	bool capture_terrain(context& ctx, const xpak_set& packs, const asset_names& names, std::string& detail);

	std::filesystem::path latest_run(const std::filesystem::path& capture);
}
