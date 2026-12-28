#include "geometry/brush_mesh.hpp"

#include <cmath>
#include <numbers>

namespace map_tool::geometry
{
	namespace
	{
		constexpr double k_huge = 262144.0;
		constexpr double k_epsilon = 0.01;

		struct plane
		{
			vec3 normal;
			double dist = 0.0;
		};

		std::vector<vec3> base_winding(const plane& p)
		{
			const vec3 n = p.normal;
			const vec3 reference = std::fabs(n.z) > 0.9 ? vec3{1, 0, 0} : vec3{0, 0, 1};
			const vec3 u = normalize(cross(reference, n));
			const vec3 v = cross(n, u);
			const vec3 centre = n * p.dist;
			return {centre + (u * -k_huge) + (v * -k_huge), centre + (u * k_huge) + (v * -k_huge),
			    centre + (u * k_huge) + (v * k_huge), centre + (u * -k_huge) + (v * k_huge)};
		}

		std::vector<vec3> clip_behind(const std::vector<vec3>& winding, const plane& p)
		{
			std::vector<vec3> out;
			if (winding.empty())
			{
				return out;
			}
			out.reserve(winding.size() + 1);
			const size_t count = winding.size();
			for (size_t i = 0; i < count; ++i)
			{
				const vec3& a = winding[i];
				const vec3& b = winding[(i + 1) % count];
				const double da = dot(p.normal, a) - p.dist;
				const double db = dot(p.normal, b) - p.dist;
				if (da <= k_epsilon)
				{
					out.push_back(a);
				}
				if ((da < -k_epsilon && db > k_epsilon) || (da > k_epsilon && db < -k_epsilon))
				{
					const double t = da / (da - db);
					out.push_back(a + (b - a) * t);
				}
			}
			return out;
		}

		void texture_axes(const vec3& normal, vec3& s_axis, vec3& t_axis)
		{
			static const vec3 base[18] = {
			    {0, 0, 1}, {1, 0, 0}, {0, -1, 0},
			    {0, 0, -1}, {1, 0, 0}, {0, -1, 0},
			    {1, 0, 0}, {0, 1, 0}, {0, 0, -1},
			    {-1, 0, 0}, {0, 1, 0}, {0, 0, -1},
			    {0, 1, 0}, {1, 0, 0}, {0, 0, -1},
			    {0, -1, 0}, {1, 0, 0}, {0, 0, -1},
			};
			int best = 0;
			double best_dot = -1.0;
			for (int i = 0; i < 6; ++i)
			{
				const double d = dot(normal, base[i * 3]);
				if (d > best_dot + 1e-6)
				{
					best_dot = d;
					best = i;
				}
			}
			s_axis = base[best * 3 + 1];
			t_axis = base[best * 3 + 2];
		}

		vec2 face_uv(const vec3& point, const vec3& s_axis, const vec3& t_axis, const cod4::brush_face& face)
		{
			const double angle = face.rotation * std::numbers::pi / 180.0;
			const double c = std::cos(angle), s = std::sin(angle);
			const double ps = dot(point, s_axis);
			const double pt = dot(point, t_axis);
			const double rs = c * ps - s * pt;
			const double rt = s * ps + c * pt;
			const double size_x = std::fabs(face.size_x) > 1e-6 ? face.size_x : 128.0;
			const double size_y = std::fabs(face.size_y) > 1e-6 ? face.size_y : 128.0;
			return {rs / size_x + face.shift_x / size_x, rt / size_y + face.shift_y / size_y};
		}
	}

	bool face_plane(const cod4::brush_face& face, vec3& normal, double& dist)
	{
		const vec3 n = cross(face.points[0] - face.points[1], face.points[2] - face.points[1]);
		const double len = length(n);
		if (len < 1e-9)
		{
			return false;
		}
		normal = n / len;
		dist = dot(normal, face.points[1]);
		return true;
	}

	std::vector<face_polygon> build_brush(const cod4::brush& brush)
	{
		std::vector<plane> planes;
		std::vector<const cod4::brush_face*> sources;
		planes.reserve(brush.faces.size());
		for (const auto& face : brush.faces)
		{
			plane p;
			if (face_plane(face, p.normal, p.dist))
			{
				planes.push_back(p);
				sources.push_back(&face);
			}
		}

		std::vector<face_polygon> out;
		for (size_t i = 0; i < planes.size(); ++i)
		{
			auto winding = base_winding(planes[i]);
			for (size_t j = 0; j < planes.size() && winding.size() >= 3; ++j)
			{
				if (j == i)
				{
					continue;
				}
				if (dot(planes[i].normal, planes[j].normal) > 0.999999 && std::fabs(planes[i].dist - planes[j].dist) < k_epsilon)
				{
					continue;
				}
				winding = clip_behind(winding, planes[j]);
			}
			if (winding.size() < 3)
			{
				continue;
			}

			face_polygon polygon;
			polygon.normal = planes[i].normal;
			polygon.source = sources[i];
			polygon.points = std::move(winding);
			vec3 s_axis, t_axis;
			texture_axes(polygon.normal, s_axis, t_axis);
			polygon.uvs.reserve(polygon.points.size());
			for (const auto& point : polygon.points)
			{
				polygon.uvs.push_back(face_uv(point, s_axis, t_axis, *polygon.source));
			}
			out.push_back(std::move(polygon));
		}
		return out;
	}
}
