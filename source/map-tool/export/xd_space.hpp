#pragma once
#include <cmath>
#include <numbers>

#include "core/math.hpp"

namespace map_tool::xd_space
{
	inline constexpr double k_inch_to_metre = 0.0254;

	struct placement
	{
		vec3 offset{};
		double scale = k_inch_to_metre;
		double yaw_deg = 0.0;
	};

	inline vec3 rotate_yaw(const vec3& v, const double yaw_deg)
	{
		if (yaw_deg == 0.0)
		{
			return v;
		}
		const double a = yaw_deg * std::numbers::pi / 180.0;
		const double c = std::cos(a), s = std::sin(a);
		return {c * v.x + s * v.z, v.y, -s * v.x + c * v.z};
	}

	inline vec3 to_xd(const vec3& cod, const placement& place)
	{
		return rotate_yaw(vec3{cod.x, cod.z, -cod.y} * place.scale, place.yaw_deg) + place.offset;
	}

	inline vec3 direction_to_xd(const vec3& cod, const double yaw_deg = 0.0)
	{
		return rotate_yaw({cod.x, cod.z, -cod.y}, yaw_deg);
	}
}
