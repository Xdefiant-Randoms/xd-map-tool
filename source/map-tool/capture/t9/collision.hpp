#pragma once
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "capture/capture_job.hpp"
#include "capture/t9/assets.hpp"

namespace map_tool::capture::t9
{
	struct collision_mesh
	{
		std::vector<float> triangles;
		std::vector<uint8_t> flags;
		size_t shape_triangles = 0;
		size_t shapes = 0, hull_parts = 0;
		bool multi_bone = false;
		size_t layout_end = 0;
	};

	bool decode_collision(std::span<const uint8_t> block, collision_mesh& out, std::string& error);

	bool capture_collision(context& ctx, const asset_names& names, std::string& detail);
}
