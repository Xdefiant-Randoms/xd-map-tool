#pragma once
#include <string>

#include "capture/capture_job.hpp"
#include "capture/t9/assets.hpp"
#include "capture/t9/xpak.hpp"

namespace map_tool::capture::t9
{
	bool capture_models(context& ctx, const xpak_set& packs, const asset_names& names, std::string& detail);

	bool capture_world_images(context& ctx, const xpak_set& packs, const asset_names& names, std::string& detail);
}
