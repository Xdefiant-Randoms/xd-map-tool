#include "nav/waypoints.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace map_tool::nav
{
	namespace
	{
		constexpr uint8_t k_blocks_players = 2;
		const vec3 k_down{0, -1, 0};
		const vec3 k_up{0, 1, 0};

		bool blocked(const geometry::bvh& world, const vec3& a, const vec3& b)
		{
			const vec3 d = b - a;
			const double len = length(d);
			if (len < 1e-6)
			{
				return false;
			}
			return world.cast(a, d / len, len, k_blocks_players).has_value();
		}

		bool hugging_wall(const geometry::bvh& world, const vec3& p, const double radius)
		{
			for (int i = 0; i < 8; ++i)
			{
				const double angle = i * std::numbers::pi / 4.0;
				const vec3 dir{std::cos(angle), 0, std::sin(angle)};
				if (world.cast(p, dir, radius, k_blocks_players))
				{
					return true;
				}
			}
			return false;
		}
	}

	waypoint_graph generate(const geometry::bvh& world, const waypoint_options& options)
	{
		waypoint_graph graph;
		if (world.empty() || options.cell <= 0.05)
		{
			return graph;
		}
		const double min_up = std::cos(options.max_slope_deg * std::numbers::pi / 180.0);
		const int columns_x = std::max(1, static_cast<int>((options.bounds_max.x - options.bounds_min.x) / options.cell) + 1);
		const int columns_z = std::max(1, static_cast<int>((options.bounds_max.z - options.bounds_min.z) / options.cell) + 1);
		const double top = options.bounds_max.y + 2.0;
		const double depth = top - options.bounds_min.y + 2.0;

		std::vector<std::vector<uint32_t>> column_nodes(static_cast<size_t>(columns_x) * columns_z);

		for (int cz = 0; cz < columns_z; ++cz)
		{
			for (int cx = 0; cx < columns_x; ++cx)
			{
				const double x = options.bounds_min.x + cx * options.cell;
				const double z = options.bounds_min.z + cz * options.cell;
				vec3 origin{x, top, z};
				double remaining = depth;
				for (int floor = 0; floor < options.max_floors && remaining > 0; ++floor)
				{
					const auto hit = world.cast(origin, k_down, remaining, k_blocks_players);
					if (!hit)
					{
						break;
					}
					const vec3 ground = hit->point;
					const bool walkable = std::fabs(hit->normal.y) >= min_up;
					if (walkable)
					{
						const vec3 feet = ground + vec3{0, 0.05, 0};
						const bool headroom = !world.cast(feet, k_up, options.agent_height, k_blocks_players);
						const vec3 waist = ground + vec3{0, 0.9, 0};
						if (headroom && !hugging_wall(world, waist, options.agent_radius))
						{
							column_nodes[static_cast<size_t>(cz) * columns_x + cx].push_back(static_cast<uint32_t>(graph.nodes.size()));
							graph.nodes.push_back(ground);
						}
					}
					const double advance = hit->t + 0.25;
					origin = origin + k_down * advance;
					remaining -= advance;
				}
			}
		}

		const int offsets[4][2] = {{1, 0}, {0, 1}, {1, 1}, {-1, 1}};
		for (int cz = 0; cz < columns_z; ++cz)
		{
			for (int cx = 0; cx < columns_x; ++cx)
			{
				for (const uint32_t a : column_nodes[static_cast<size_t>(cz) * columns_x + cx])
				{
					for (const auto& offset : offsets)
					{
						const int nx = cx + offset[0];
						const int nz = cz + offset[1];
						if (nx < 0 || nz < 0 || nx >= columns_x || nz >= columns_z)
						{
							continue;
						}
						uint32_t best = UINT32_MAX;
						double best_dy = options.step_height;
						for (const uint32_t b : column_nodes[static_cast<size_t>(nz) * columns_x + nx])
						{
							const double dy = std::fabs(graph.nodes[b].y - graph.nodes[a].y);
							if (dy <= best_dy)
							{
								best_dy = dy;
								best = b;
							}
						}
						if (best == UINT32_MAX)
						{
							continue;
						}
						const vec3& pa = graph.nodes[a];
						const vec3& pb = graph.nodes[best];
						const vec3 knee{0, std::max(0.45, options.step_height + 0.05), 0};
						const vec3 head{0, options.agent_height - 0.2, 0};
						if (!blocked(world, pa + knee, pb + knee) && !blocked(world, pa + head, pb + head))
						{
							graph.links.emplace_back(a, best);
						}
					}
				}
			}
		}

		std::vector<int> degree(graph.nodes.size(), 0);
		for (const auto& [a, b] : graph.links)
		{
			++degree[a];
			++degree[b];
		}
		std::vector<uint32_t> remap(graph.nodes.size(), UINT32_MAX);
		std::vector<vec3> kept;
		for (size_t i = 0; i < graph.nodes.size(); ++i)
		{
			if (degree[i] > 0)
			{
				remap[i] = static_cast<uint32_t>(kept.size());
				kept.push_back(graph.nodes[i]);
			}
		}
		for (auto& [a, b] : graph.links)
		{
			a = remap[a];
			b = remap[b];
		}
		graph.nodes = std::move(kept);
		return graph;
	}
}
