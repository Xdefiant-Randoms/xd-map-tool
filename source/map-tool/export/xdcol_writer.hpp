#pragma once
#include <array>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include "export/xd_space.hpp"
#include "scene/scene.hpp"

namespace map_tool::xdcol
{
	inline constexpr uint32_t k_version = 1;

	struct world_mesh
	{
		std::vector<vec3> vertices;
		std::vector<uint32_t> indices;
		std::vector<uint8_t> flags;
	};

	bool parse_uid(const std::string& hex, std::array<uint8_t, 16>& out);

	world_mesh to_world(const scene::collision_mesh& mesh, const xd_space::placement& place);

	std::vector<uint8_t> encode_world(const world_mesh& mesh, const std::array<uint8_t, 16>& map_uid);

	std::vector<uint8_t> encode(const scene::collision_mesh& mesh, const std::array<uint8_t, 16>& map_uid,
	                            const xd_space::placement& place);

	bool write(const std::filesystem::path& file, const std::vector<uint8_t>& bytes, std::string& error);
}
