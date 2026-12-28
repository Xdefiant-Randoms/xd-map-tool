#pragma once
#include <array>
#include <cstdint>
#include <filesystem>
#include <string>
#include <unordered_map>
#include <vector>

#include "core/math.hpp"

namespace map_tool::cw
{
	class spline_deform
	{
	public:
		static std::filesystem::path find(const std::filesystem::path& capture);

		bool load(const std::filesystem::path& file, std::string& error);

		bool has(uint32_t index) const;
		size_t instance_count() const { return instances_.size(); }

		bool deform(const vec3& p, uint32_t index, vec3& out) const;

		bool normal(const vec3& p, const vec3& n, uint32_t index, vec3& out) const;

	private:
		using mat3 = std::array<double, 9>;

		struct instance
		{
			double model_x_extent = 0.0;
			double instance_length = 0.0;
			vec3 model_spline_origin;
			double dist_from_start = 0.0;
			double model_scale = 1.0;
			double up_down_offset = 0.0;
			double left_right_offset = 0.0;
			uint32_t segment_begin = 0;
			uint32_t segment_end = 0;
			uint32_t axis_type = 0;
			double prefab_scale = 1.0;
			vec3 prefab_origin;
			mat3 prefab_axis{};
		};

		struct segment
		{
			double dist_from_start = 0.0;
			double length = 0.0;
			std::array<vec3, 4> bezier;
			std::array<vec3, 3> derivative;
			mat3 ent_to_aligned{};
			mat3 model_to_world{};
			vec3 model_to_world_origin;
			std::array<double, 4> bank{};
		};

		struct placement
		{
			const segment* seg = nullptr;
			vec3 forward, left, up;
			vec3 aligned;
		};

		void place(const vec3& p, const instance& in, placement& out) const;

		std::unordered_map<uint32_t, instance> instances_;
		std::vector<segment> segments_;
	};
}
