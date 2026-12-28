#pragma once
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/math.hpp"

namespace map_tool::cod4
{
	struct brush_face
	{
		vec3 points[3];
		std::string material;
		double size_x = 128.0;
		double size_y = 128.0;
		double shift_x = 0.0;
		double shift_y = 0.0;
		double rotation = 0.0;
	};

	struct brush
	{
		std::vector<brush_face> faces;
		std::string contents;
		std::string tool_flags;
		std::string layer;
	};

	struct patch_vertex
	{
		vec3 position;
		vec2 uv;
		vec2 lightmap_uv;
		uint8_t color[4] = {255, 255, 255, 255};
		bool has_color = false;
	};

	struct patch
	{
		enum class kind_type
		{
			curve,
			mesh,
		};

		kind_type kind = kind_type::curve;
		std::string material;
		std::string lightmap_material;
		std::string contents;
		std::string tool_flags;
		std::string layer;
		std::string smoothing;
		int rows = 0;
		int cols = 0;
		std::vector<patch_vertex> vertices;
	};

	struct entity
	{
		std::vector<std::pair<std::string, std::string>> keys;
		std::vector<brush> brushes;
		std::vector<patch> patches;
		int source_line = 0;

		std::string_view get(std::string_view key) const;
		std::optional<vec3> get_vec3(std::string_view key) const;
		double get_double(std::string_view key, double fallback) const;
		std::string_view classname() const { return get("classname"); }
	};

	struct map_file
	{
		int version = 0;
		std::vector<entity> entities;
	};

	struct parse_result
	{
		std::optional<map_file> map;
		std::string error;
	};

	parse_result parse_map(std::string_view text);
}
