#include "test_util.hpp"

#include <cmath>

#include "geometry/brush_mesh.hpp"
#include "geometry/patch_mesh.hpp"

using namespace map_tool;

namespace
{
	cod4::brush make_box(const double sx, const double sy, const double sz)
	{
		cod4::brush b;
		auto face = [&](vec3 a, vec3 c, vec3 d)
		{
			cod4::brush_face f;
			f.points[0] = a;
			f.points[1] = c;
			f.points[2] = d;
			f.material = "test";
			b.faces.push_back(f);
		};
		face({sx, sy, sz}, {sx, 0, sz}, {0, 0, sz});
		face({0, 0, 0}, {sx, 0, 0}, {sx, sy, 0});
		face({0, 0, sz}, {0, 0, 0}, {0, sy, 0});
		face({sx, sy, 0}, {sx, 0, 0}, {sx, 0, sz});
		face({sx, 0, 0}, {0, 0, 0}, {0, 0, sz});
		face({0, sy, sz}, {0, sy, 0}, {sx, sy, 0});
		return b;
	}

	double polygon_area(const std::vector<vec3>& points)
	{
		vec3 sum{};
		for (size_t i = 1; i + 1 < points.size(); ++i)
		{
			sum += cross(points[i] - points[0], points[i + 1] - points[0]);
		}
		return length(sum) * 0.5;
	}
}

int main()
{
	{
		vec3 n;
		double d = 0;
		cod4::brush_face bottom;
		bottom.points[0] = {1784, 523, -64};
		bottom.points[1] = {1782, 529, -64};
		bottom.points[2] = {1775, 527, -64};
		CHECK(geometry::face_plane(bottom, n, d));
		CHECK(test::near(n.z, -1.0) && test::near(d, 64.0));
	}

	{
		const auto polygons = geometry::build_brush(make_box(64, 32, 16));
		CHECK(polygons.size() == 6);
		double total = 0;
		for (const auto& polygon : polygons)
		{
			CHECK(polygon.points.size() == 4);
			CHECK(polygon.uvs.size() == polygon.points.size());
			total += polygon_area(polygon.points);
			const vec3 wound = cross(polygon.points[1] - polygon.points[0], polygon.points[2] - polygon.points[0]);
			CHECK(dot(wound, polygon.normal) > 0);
			for (const auto& p : polygon.points)
			{
				CHECK(p.x > -0.01 && p.x < 64.01 && p.y > -0.01 && p.y < 32.01 && p.z > -0.01 && p.z < 16.01);
			}
		}
		CHECK(test::near(total, 2 * (64 * 32 + 64 * 16 + 32 * 16), 0.01));
	}

	{
		auto box = make_box(16, 16, 16);
		box.faces.push_back(box.faces[0]);
		const auto polygons = geometry::build_brush(box);
		CHECK(polygons.size() == 7 || polygons.size() == 6);
		int tops = 0;
		for (const auto& polygon : polygons)
		{
			tops += polygon.normal.z > 0.99 ? 1 : 0;
		}
		CHECK(tops >= 1);
	}

	{
		cod4::patch patch;
		patch.kind = cod4::patch::kind_type::curve;
		patch.rows = 3;
		patch.cols = 3;
		for (int r = 0; r < 3; ++r)
		{
			for (int c = 0; c < 3; ++c)
			{
				cod4::patch_vertex v;
				v.position = {c * 8.0, r * 8.0, (r == 1 && c == 1) ? 8.0 : 0.0};
				v.uv = {c * 1.0, r * 1.0};
				patch.vertices.push_back(v);
			}
		}
		const auto tris = geometry::build_patch(patch, 4);
		CHECK(tris.positions.size() == 25);
		CHECK(tris.indices.size() == 32 * 3);
		CHECK(test::near(tris.positions[0].x, 0) && test::near(tris.positions[24].x, 16) && test::near(tris.positions[24].y, 16));
		CHECK(test::near(tris.positions[12].z, 2.0));
		CHECK(test::near(tris.uvs[24].x, 2.0));

		const vec3 wound = cross(tris.positions[tris.indices[1]] - tris.positions[tris.indices[0]],
		    tris.positions[tris.indices[2]] - tris.positions[tris.indices[0]]);
		CHECK(wound.z < 0);
		CHECK(tris.normals[0].z < 0);
	}

	{
		cod4::patch patch;
		patch.kind = cod4::patch::kind_type::mesh;
		patch.rows = 2;
		patch.cols = 3;
		for (int i = 0; i < 6; ++i)
		{
			cod4::patch_vertex v;
			v.position = {static_cast<double>(i % 3), static_cast<double>(i / 3), 0};
			patch.vertices.push_back(v);
		}
		const auto tris = geometry::build_patch(patch);
		CHECK(tris.positions.size() == 6);
		CHECK(tris.indices.size() == 2 * 2 * 3);
	}

	{
		const auto t = entity_transform({10, 0, 0}, {0, 90, 0}, 2.0);
		const auto p = t.apply({1, 0, 0});
		CHECK(test::near(p.x, 10) && test::near(p.y, 2) && test::near(p.z, 0));
		CHECK(!t.mirrors());
	}

	return test::exit_code("geometry_test");
}
