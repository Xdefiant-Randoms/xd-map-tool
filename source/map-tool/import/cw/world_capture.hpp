#pragma once
#include <cstdint>
#include <filesystem>
#include <string>
#include <unordered_map>
#include <vector>

#include "core/math.hpp"

namespace map_tool::cw
{
	struct world_surface
	{
		uint64_t material = 0;
		uint32_t first_vertex = 0, vertex_count = 0, first_index = 0, triangle_count = 0;
		bool decal = false;
	};

	struct world_material
	{
		uint64_t name_hash = 0;
		std::filesystem::path colour, normal, tint_mask;
		std::filesystem::path alpha_mask;
		std::filesystem::path reveal_mask;
		std::filesystem::path gloss, ao;
	};

	class world_capture
	{
	public:
		static std::filesystem::path find(const std::filesystem::path& capture);

		bool load(const std::filesystem::path& folder, std::string& error);

		const std::vector<world_surface>& surfaces() const { return surfaces_; }
		const world_material* material(uint64_t key) const;

		vec3 position(uint32_t vertex) const;
		vec3 normal(uint32_t vertex) const;
		vec2 uv(uint32_t vertex) const;
		const uint8_t* colour(uint32_t vertex) const { return &vertex_data_[vertex * 20ull]; }
		uint32_t index(uint32_t i) const { return indices_[i]; }

	private:
		std::vector<float> positions_;
		std::vector<uint8_t> vertex_data_;
		std::vector<uint16_t> indices_;
		std::vector<world_surface> surfaces_;
		std::unordered_map<uint64_t, world_material> materials_;
	};
}
