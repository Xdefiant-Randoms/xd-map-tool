#include "geometry/bvh.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace map_tool::geometry
{
	namespace
	{
		constexpr uint32_t k_leaf_size = 6;
		constexpr int k_max_depth = 48;

		bool ray_box(const float lo[3], const float hi[3], const vec3& origin, const vec3& inverse, const double max_t, double& t_enter)
		{
			const double o[3] = {origin.x, origin.y, origin.z};
			const double inv[3] = {inverse.x, inverse.y, inverse.z};
			double t0 = 0.0, t1 = max_t;
			for (int axis = 0; axis < 3; ++axis)
			{
				double a = (lo[axis] - o[axis]) * inv[axis];
				double b = (hi[axis] - o[axis]) * inv[axis];
				if (a > b)
				{
					std::swap(a, b);
				}
				t0 = std::max(t0, a);
				t1 = std::min(t1, b);
				if (t0 > t1)
				{
					return false;
				}
			}
			t_enter = t0;
			return true;
		}

		bool ray_triangle(const vec3& origin, const vec3& direction, const vec3& a, const vec3& b, const vec3& c, double& t)
		{
			const vec3 e1 = b - a;
			const vec3 e2 = c - a;
			const vec3 p = cross(direction, e2);
			const double det = dot(e1, p);
			if (std::fabs(det) < 1e-12)
			{
				return false;
			}
			const double inv = 1.0 / det;
			const vec3 s = origin - a;
			const double u = dot(s, p) * inv;
			if (u < 0.0 || u > 1.0)
			{
				return false;
			}
			const vec3 q = cross(s, e1);
			const double v = dot(direction, q) * inv;
			if (v < 0.0 || u + v > 1.0)
			{
				return false;
			}
			t = dot(e2, q) * inv;
			return t > 1e-7;
		}
	}

	void bvh::build(const std::vector<vec3>& vertices, const std::vector<uint32_t>& indices, const std::vector<uint8_t>& flags)
	{
		nodes_.clear();
		const size_t count = indices.size() / 3;
		tri_a_.resize(count);
		tri_b_.resize(count);
		tri_c_.resize(count);
		centroid_.resize(count);
		flags_.assign(count, 0xFF);
		order_.resize(count);
		for (size_t i = 0; i < count; ++i)
		{
			tri_a_[i] = vertices[indices[i * 3]];
			tri_b_[i] = vertices[indices[i * 3 + 1]];
			tri_c_[i] = vertices[indices[i * 3 + 2]];
			centroid_[i] = (tri_a_[i] + tri_b_[i] + tri_c_[i]) / 3.0;
			if (i < flags.size())
			{
				flags_[i] = flags[i];
			}
			order_[i] = static_cast<uint32_t>(i);
		}
		if (count)
		{
			nodes_.reserve(count / k_leaf_size * 2 + 1);
			build_node(0, static_cast<uint32_t>(count), 0);
		}
	}

	uint32_t bvh::build_node(const uint32_t first, const uint32_t count, const int depth)
	{
		const auto index = static_cast<uint32_t>(nodes_.size());
		nodes_.push_back({});
		vec3 lo{1e30, 1e30, 1e30}, hi{-1e30, -1e30, -1e30};
		vec3 clo = lo, chi = hi;
		for (uint32_t i = first; i < first + count; ++i)
		{
			const uint32_t t = order_[i];
			lo = vmin(lo, vmin(tri_a_[t], vmin(tri_b_[t], tri_c_[t])));
			hi = vmax(hi, vmax(tri_a_[t], vmax(tri_b_[t], tri_c_[t])));
			clo = vmin(clo, centroid_[t]);
			chi = vmax(chi, centroid_[t]);
		}
		auto& n = nodes_[index];
		n.lo[0] = static_cast<float>(lo.x) - 1e-3f;
		n.lo[1] = static_cast<float>(lo.y) - 1e-3f;
		n.lo[2] = static_cast<float>(lo.z) - 1e-3f;
		n.hi[0] = static_cast<float>(hi.x) + 1e-3f;
		n.hi[1] = static_cast<float>(hi.y) + 1e-3f;
		n.hi[2] = static_cast<float>(hi.z) + 1e-3f;

		const vec3 extent = chi - clo;
		if (count <= k_leaf_size || depth >= k_max_depth || (extent.x < 1e-9 && extent.y < 1e-9 && extent.z < 1e-9))
		{
			nodes_[index].first = first;
			nodes_[index].count = count;
			return index;
		}
		const int axis = extent.x >= extent.y && extent.x >= extent.z ? 0 : extent.y >= extent.z ? 1 : 2;
		const uint32_t mid = first + count / 2;
		std::nth_element(order_.begin() + first, order_.begin() + mid, order_.begin() + first + count,
		    [&](const uint32_t a, const uint32_t b)
		    {
			    const vec3& ca = centroid_[a];
			    const vec3& cb = centroid_[b];
			    return axis == 0 ? ca.x < cb.x : axis == 1 ? ca.y < cb.y : ca.z < cb.z;
		    });
		build_node(first, mid - first, depth + 1);
		const uint32_t right = build_node(mid, first + count - mid, depth + 1);
		nodes_[index].first = right;
		nodes_[index].count = 0;
		return index;
	}

	std::optional<ray_hit> bvh::cast(const vec3& origin, const vec3& direction, const double max_t, const uint8_t mask) const
	{
		if (nodes_.empty())
		{
			return std::nullopt;
		}
		const vec3 inverse{direction.x != 0 ? 1.0 / direction.x : 1e30, direction.y != 0 ? 1.0 / direction.y : 1e30,
		    direction.z != 0 ? 1.0 / direction.z : 1e30};
		double best = max_t;
		uint32_t best_tri = std::numeric_limits<uint32_t>::max();

		uint32_t stack[128];
		int top = 0;
		stack[top++] = 0;
		while (top > 0)
		{
			const auto& n = nodes_[stack[--top]];
			double enter = 0;
			if (!ray_box(n.lo, n.hi, origin, inverse, best, enter))
			{
				continue;
			}
			if (n.count)
			{
				for (uint32_t i = n.first; i < n.first + n.count; ++i)
				{
					const uint32_t t = order_[i];
					if (mask && !(flags_[t] & mask))
					{
						continue;
					}
					double hit = 0;
					if (ray_triangle(origin, direction, tri_a_[t], tri_b_[t], tri_c_[t], hit) && hit < best)
					{
						best = hit;
						best_tri = t;
					}
				}
			}
			else if (top + 2 <= 128)
			{
				const auto self = static_cast<uint32_t>(&n - nodes_.data());
				stack[top++] = n.first;
				stack[top++] = self + 1;
			}
		}
		if (best_tri == std::numeric_limits<uint32_t>::max())
		{
			return std::nullopt;
		}
		ray_hit hit;
		hit.t = best;
		hit.triangle = best_tri;
		hit.point = origin + direction * best;
		hit.normal = normalize(cross(tri_b_[best_tri] - tri_a_[best_tri], tri_c_[best_tri] - tri_a_[best_tri]));
		return hit;
	}
}
