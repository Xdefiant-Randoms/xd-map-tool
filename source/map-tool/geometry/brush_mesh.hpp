#pragma once
#include <string>
#include <vector>

#include "core/math.hpp"
#include "import/cod4/map_file.hpp"

namespace map_tool::geometry
{
	struct face_polygon
	{
		std::vector<vec3> points;
		std::vector<vec2> uvs;
		vec3 normal;
		const cod4::brush_face* source = nullptr;
	};

	std::vector<face_polygon> build_brush(const cod4::brush& brush);

	bool face_plane(const cod4::brush_face& face, vec3& normal, double& dist);
}
