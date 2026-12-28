#pragma once
#include <cstdint>
#include <vector>

#include "core/math.hpp"
#include "import/cod4/map_file.hpp"

namespace map_tool::geometry
{
	struct patch_triangles
	{
		std::vector<vec3> positions;
		std::vector<vec3> normals;
		std::vector<vec2> uvs;
		std::vector<uint8_t> colors;
		std::vector<uint32_t> indices;
	};

	patch_triangles build_patch(const cod4::patch& patch, int subdivisions = 8);
}
