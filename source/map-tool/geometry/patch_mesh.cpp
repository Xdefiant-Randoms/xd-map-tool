#include "geometry/patch_mesh.hpp"

#include <algorithm>
#include <array>

namespace map_tool::geometry
{
	namespace
	{
		struct grid_point
		{
			vec3 position;
			vec2 uv;
			double color[4] = {255, 255, 255, 255};
		};

		grid_point lerp3(const grid_point& a, const grid_point& b, const grid_point& c, const double t)
		{
			const double u = 1.0 - t;
			const double wa = u * u, wb = 2.0 * u * t, wc = t * t;
			grid_point out{a.position * wa + b.position * wb + c.position * wc,
			    {a.uv.x * wa + b.uv.x * wb + c.uv.x * wc, a.uv.y * wa + b.uv.y * wb + c.uv.y * wc}};
			for (int i = 0; i < 4; ++i)
			{
				out.color[i] = a.color[i] * wa + b.color[i] * wb + c.color[i] * wc;
			}
			return out;
		}

		void emit_grid(const std::vector<grid_point>& grid, const int width, const int height, patch_triangles& out)
		{
			const auto base = static_cast<uint32_t>(out.positions.size());
			std::vector<vec3> normals(grid.size());
			for (int y = 0; y + 1 < height; ++y)
			{
				for (int x = 0; x + 1 < width; ++x)
				{
					const uint32_t a = y * width + x;
					const uint32_t b = a + 1;
					const uint32_t c = a + width;
					const uint32_t d = c + 1;
					for (const auto [i, j, k] : {std::array{a, c, d}, std::array{a, d, b}})
					{
						const vec3 face = cross(grid[j].position - grid[i].position, grid[k].position - grid[i].position);
						normals[i] += face;
						normals[j] += face;
						normals[k] += face;
						out.indices.insert(out.indices.end(), {base + i, base + j, base + k});
					}
				}
			}
			for (size_t i = 0; i < grid.size(); ++i)
			{
				out.positions.push_back(grid[i].position);
				out.uvs.push_back(grid[i].uv);
				for (const double channel : grid[i].color)
				{
					out.colors.push_back(static_cast<uint8_t>(std::clamp(channel + 0.5, 0.0, 255.0)));
				}
				const vec3 n = normalize(normals[i]);
				out.normals.push_back(length(n) > 0.5 ? n : vec3{0, 0, 1});
			}
		}
	}

	patch_triangles build_patch(const cod4::patch& patch, int subdivisions)
	{
		patch_triangles out;
		const int rows = patch.rows;
		const int cols = patch.cols;
		if (rows < 2 || cols < 2 || patch.vertices.size() != static_cast<size_t>(rows) * cols)
		{
			return out;
		}

		auto control = [&](const int r, const int c) -> grid_point
		{
			const auto& v = patch.vertices[static_cast<size_t>(r) * cols + c];
			grid_point point{v.position, v.uv};
			if (v.has_color)
			{
				for (int i = 0; i < 4; ++i)
				{
					point.color[i] = v.color[i];
				}
			}
			return point;
		};

		const bool bezier = patch.kind == cod4::patch::kind_type::curve && rows % 2 == 1 && cols % 2 == 1 && rows >= 3 && cols >= 3;
		if (!bezier)
		{
			std::vector<grid_point> grid;
			grid.reserve(patch.vertices.size());
			for (int r = 0; r < rows; ++r)
			{
				for (int c = 0; c < cols; ++c)
				{
					grid.push_back(control(r, c));
				}
			}
			emit_grid(grid, cols, rows, out);
		}
		else
		{
			subdivisions = std::max(1, subdivisions);
			const int spans_r = (rows - 1) / 2;
			const int spans_c = (cols - 1) / 2;
			const int width = spans_c * subdivisions + 1;
			const int height = spans_r * subdivisions + 1;
			std::vector<grid_point> grid(static_cast<size_t>(width) * height);
			for (int sr = 0; sr < spans_r; ++sr)
			{
				for (int sc = 0; sc < spans_c; ++sc)
				{
					for (int i = 0; i <= subdivisions; ++i)
					{
						const double tr = static_cast<double>(i) / subdivisions;
						grid_point column[3];
						for (int k = 0; k < 3; ++k)
						{
							column[k] = lerp3(control(sr * 2, sc * 2 + k), control(sr * 2 + 1, sc * 2 + k),
							    control(sr * 2 + 2, sc * 2 + k), tr);
						}
						for (int j = 0; j <= subdivisions; ++j)
						{
							const double tc = static_cast<double>(j) / subdivisions;
							const int y = sr * subdivisions + i;
							const int x = sc * subdivisions + j;
							grid[static_cast<size_t>(y) * width + x] = lerp3(column[0], column[1], column[2], tc);
						}
					}
				}
			}
			emit_grid(grid, width, height, out);
		}
		return out;
	}
}
