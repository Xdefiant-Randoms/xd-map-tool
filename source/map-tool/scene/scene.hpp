#pragma once
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "core/math.hpp"
#include "import/cod4/raw_assets.hpp"

namespace map_tool::scene
{
	struct mesh_batch
	{
		std::string material;
		std::vector<float> positions;
		std::vector<float> normals;
		std::vector<float> uvs;
		std::vector<uint8_t> colors;
		std::vector<uint32_t> indices;
	};

	struct collision_mesh
	{
		std::vector<vec3> vertices;
		std::vector<uint32_t> indices;
		std::vector<uint8_t> flags;
		std::vector<uint32_t> source;
		std::vector<std::string> sources;
	};

	enum class model_kind : uint8_t
	{
		structure,
		clutter,
		foliage,
		grass,
	};

	struct model_instance
	{
		std::string model;
		transform placement;
		std::string source;
	};

	struct marker
	{
		std::string classname;
		vec3 origin;
		vec3 angles;
		std::string targetname;
	};

	struct stats
	{
		int entities = 0;
		int brushes = 0;
		int faces = 0;
		int patches = 0;
		int prefabs = 0;
		int prefabs_missing = 0;
		int models = 0;
		int models_missing = 0;
		int unique_models = 0;
		int render_triangles = 0;
		int collision_triangles = 0;
	};

	struct scene
	{
		std::string name;
		std::filesystem::path map_file;
		std::map<std::string, mesh_batch> batches;
		collision_mesh collision;
		std::vector<model_instance> models;
		std::map<std::string, model_kind> model_kinds;
		std::vector<marker> markers;
		std::vector<std::string> sky_materials;
		stats counts;
		vec3 bounds_min{1e30, 1e30, 1e30};
		vec3 bounds_max{-1e30, -1e30, -1e30};
		std::vector<std::string> warnings;
		std::shared_ptr<cod4::raw_assets> assets;

		model_kind kind_of(const std::string& model) const
		{
			const auto it = model_kinds.find(model);
			return it == model_kinds.end() ? model_kind::structure : it->second;
		}
	};

	struct build_options
	{
		int patch_subdivisions = 8;
		int max_prefab_depth = 16;
		bool mesh_collision = true;
		double mesh_collision_min_radius = 40.0;
		int max_mesh_collision_triangles = 6'000'000;
		bool generate_ground = true;
		double ground_cell = 160.0;
		bool generate_grass = true;
		double grass_cell = 48.0;
		double grass_keep = 0.4;
	};

	bool build(const std::filesystem::path& pack_root, const std::string& map_file, const build_options& options,
	           scene& out, std::string& out_error);

	std::vector<std::string> list_maps(const std::filesystem::path& pack_root);

	bool is_capture(const std::filesystem::path& folder);
	bool build_capture(const std::filesystem::path& capture, const build_options& options, scene& out, std::string& out_error);
}
