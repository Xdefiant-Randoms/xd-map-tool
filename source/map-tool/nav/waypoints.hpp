#pragma once
#include <cstdint>
#include <vector>

#include "core/math.hpp"
#include "geometry/bvh.hpp"

namespace map_tool::nav
{
	struct waypoint_options
	{
		double cell = 2.0;
		double agent_height = 1.8;
		double agent_radius = 0.35;
		double step_height = 0.55;
		double max_slope_deg = 46.0;
		int max_floors = 6;
		vec3 bounds_min, bounds_max;
	};

	struct waypoint_graph
	{
		std::vector<vec3> nodes;
		std::vector<std::pair<uint32_t, uint32_t>> links;
	};

	waypoint_graph generate(const geometry::bvh& world, const waypoint_options& options);
}
