#pragma once
#include <cstdint>
#include <optional>
#include <vector>

#include "core/math.hpp"

namespace map_tool::geometry
{
	struct ray_hit
	{
		double t = 0.0;
		uint32_t triangle = 0;
		vec3 point;
		vec3 normal;
	};

	class bvh
	{
	public:
		void build(const std::vector<vec3>& vertices, const std::vector<uint32_t>& indices, const std::vector<uint8_t>& flags);

		std::optional<ray_hit> cast(const vec3& origin, const vec3& direction, double max_t, uint8_t mask = 0) const;

		bool empty() const { return nodes_.empty(); }
		size_t triangle_count() const { return tri_a_.size(); }

	private:
		struct node
		{
			float lo[3], hi[3];
			uint32_t first = 0;
			uint32_t count = 0;
		};

		uint32_t build_node(uint32_t first, uint32_t count, int depth);

		std::vector<node> nodes_;
		std::vector<uint32_t> order_;
		std::vector<vec3> tri_a_, tri_b_, tri_c_;
		std::vector<vec3> centroid_;
		std::vector<uint8_t> flags_;
	};
}
