#pragma once
#include <cmath>
#include <numbers>

namespace map_tool
{
	struct vec2
	{
		double x = 0.0;
		double y = 0.0;
	};

	struct vec3
	{
		double x = 0.0;
		double y = 0.0;
		double z = 0.0;

		constexpr vec3 operator+(const vec3& o) const { return {x + o.x, y + o.y, z + o.z}; }
		constexpr vec3 operator-(const vec3& o) const { return {x - o.x, y - o.y, z - o.z}; }
		constexpr vec3 operator*(const double s) const { return {x * s, y * s, z * s}; }
		constexpr vec3 operator/(const double s) const { return {x / s, y / s, z / s}; }
		constexpr vec3 operator-() const { return {-x, -y, -z}; }
		vec3& operator+=(const vec3& o)
		{
			x += o.x;
			y += o.y;
			z += o.z;
			return *this;
		}
	};

	constexpr double dot(const vec3& a, const vec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }

	constexpr vec3 cross(const vec3& a, const vec3& b)
	{
		return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
	}

	inline double length(const vec3& v) { return std::sqrt(dot(v, v)); }

	inline vec3 normalize(const vec3& v)
	{
		const double len = length(v);
		return len > 0.0 ? v / len : vec3{};
	}

	inline vec3 vmin(const vec3& a, const vec3& b) { return {std::fmin(a.x, b.x), std::fmin(a.y, b.y), std::fmin(a.z, b.z)}; }
	inline vec3 vmax(const vec3& a, const vec3& b) { return {std::fmax(a.x, b.x), std::fmax(a.y, b.y), std::fmax(a.z, b.z)}; }

	struct transform
	{
		double m[3][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}};

		vec3 apply(const vec3& p) const
		{
			return {m[0][0] * p.x + m[0][1] * p.y + m[0][2] * p.z + m[0][3],
			    m[1][0] * p.x + m[1][1] * p.y + m[1][2] * p.z + m[1][3],
			    m[2][0] * p.x + m[2][1] * p.y + m[2][2] * p.z + m[2][3]};
		}

		vec3 apply_direction(const vec3& d) const
		{
			return {m[0][0] * d.x + m[0][1] * d.y + m[0][2] * d.z, m[1][0] * d.x + m[1][1] * d.y + m[1][2] * d.z,
			    m[2][0] * d.x + m[2][1] * d.y + m[2][2] * d.z};
		}

		transform operator*(const transform& o) const
		{
			transform r;
			for (int row = 0; row < 3; ++row)
			{
				for (int col = 0; col < 4; ++col)
				{
					double v = m[row][0] * o.m[0][col] + m[row][1] * o.m[1][col] + m[row][2] * o.m[2][col];
					if (col == 3)
					{
						v += m[row][3];
					}
					r.m[row][col] = v;
				}
			}
			return r;
		}

		bool mirrors() const
		{
			const double det = m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) -
			    m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) + m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
			return det < 0.0;
		}
	};

	inline transform entity_transform(const vec3& origin, const vec3& angles_deg, const double scale)
	{
		const double to_rad = std::numbers::pi / 180.0;
		const double sp = std::sin(angles_deg.x * to_rad), cp = std::cos(angles_deg.x * to_rad);
		const double sy = std::sin(angles_deg.y * to_rad), cy = std::cos(angles_deg.y * to_rad);
		const double sr = std::sin(angles_deg.z * to_rad), cr = std::cos(angles_deg.z * to_rad);

		const vec3 forward{cp * cy, cp * sy, -sp};
		const vec3 right{-sr * sp * cy + cr * sy, -sr * sp * sy - cr * cy, -sr * cp};
		const vec3 up{cr * sp * cy + sr * sy, cr * sp * sy - sr * cy, cr * cp};
		const vec3 left = -right;

		transform t;
		const vec3 axes[3] = {forward, left, up};
		for (int col = 0; col < 3; ++col)
		{
			t.m[0][col] = axes[col].x * scale;
			t.m[1][col] = axes[col].y * scale;
			t.m[2][col] = axes[col].z * scale;
		}
		t.m[0][3] = origin.x;
		t.m[1][3] = origin.y;
		t.m[2][3] = origin.z;
		return t;
	}
}
