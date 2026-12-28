#pragma once
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <unordered_map>

namespace map_tool::cw
{
	struct shading
	{
		enum class blend_kind { unknown, opaque, alpha, normal_only };
		enum class alpha_kind { none, colour_alpha, alpha_map };

		bool has_tint = false;
		float tint[3] = {1, 1, 1};
		bool tint_from_colour_alpha = false;
		blend_kind blend = blend_kind::unknown;
		bool alpha_test = false;
		alpha_kind alpha = alpha_kind::none;
		float alpha_scalar = 1;
		bool reveal = false;
		float reveal_ramp = 0.5f, reveal_soft_edge = 0.01f;
		bool reveal_invert = false;
		bool vertex_alpha = false;
		bool vertex_rgb = false;
	};

	class shading_table
	{
	public:
		static std::filesystem::path find(const std::filesystem::path& capture);

		bool load(const std::filesystem::path& file, std::string& error);

		const shading* find_by_hash(uint64_t hash) const;
		const shading* find_by_name(std::string_view name) const;
		size_t size() const { return table_.size(); }

	private:
		std::unordered_map<uint64_t, shading> table_;
	};
}
