#pragma once
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include <rapidjson/document.h>

#include "export/xd_space.hpp"
#include "export/xdcol_writer.hpp"
#include "geometry/bvh.hpp"
#include "nav/waypoints.hpp"
#include "scene/scene.hpp"

namespace map_tool::build
{
	xd_space::placement placement_of(const rapidjson::Value& project);
	vec3 local_to_world(const vec3& local, const rapidjson::Value& project);

	xdcol::world_mesh world_collision(const scene::scene& scene, const rapidjson::Value& project, bool world_space = false);

	geometry::bvh world_bvh(const xdcol::world_mesh& mesh);

	void play_bounds(const rapidjson::Value& project, const xdcol::world_mesh& mesh, double margin, vec3& lo, vec3& hi);

	nav::waypoint_graph generate_waypoints(const geometry::bvh& world, const rapidjson::Value& project,
	                                       const xdcol::world_mesh& mesh, double cell);

	struct issue
	{
		enum class severity
		{
			info,
			warning,
			error,
		} level = severity::info;
		std::string page;
		std::string message;
	};

	std::vector<issue> validate(const scene::scene& scene, const rapidjson::Value& project, const geometry::bvh& world);

	struct package_result
	{
		bool ok = false;
		std::string error;
		std::filesystem::path file;
		std::string sha256_hex;
		uint64_t size = 0;
		std::vector<std::string> sections;
	};

	package_result write_package(const std::filesystem::path& file, const scene::scene& scene, const rapidjson::Value& project,
	                             const std::vector<uint8_t>& preview_png);

	struct package_section
	{
		std::string kind;
		uint64_t offset = 0;
		uint64_t size = 0;
		bool hash_ok = false;
	};
	std::vector<package_section> read_package_table(const std::vector<uint8_t>& bytes, bool& content_ok);
}
