#pragma once
#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "core/math.hpp"

namespace map_tool::cod4
{
	struct model_mesh
	{
		std::string material;
		std::vector<float> positions;
		std::vector<float> normals;
		std::vector<float> uvs;
		std::vector<uint8_t> colors;
		std::vector<uint32_t> indices;
	};

	struct collision_triangle
	{
		vec3 a, b, c;
		int32_t contents = 0;
	};

	struct model
	{
		std::string name;
		std::vector<model_mesh> meshes;
		std::vector<collision_triangle> collision;
		double radius = 0.0;
	};

	enum class blend_mode : uint8_t
	{
		opaque,
		alpha_test,
		blend,
		multiply,
		add,
	};

	struct material
	{
		std::string name;
		std::string techset;
		std::string color_map;
		std::string normal_map;
		std::string specular_map;
		blend_mode blend = blend_mode::opaque;
		uint8_t sort_key = 0;
		bool found = false;
		bool tinted = false;
		float tint[3] = {1, 1, 1};
		std::string tint_map;
		std::string alpha_map;
		bool vertex_colour = false;
		bool vertex_alpha = false;
		bool tint_from_colour_alpha = false;
		float alpha_scalar = 1;
		std::string reveal_map;
		float reveal_ramp = 0.5f, reveal_soft_edge = 0.01f;
		bool reveal_invert = false;
		bool hidden = false;
		std::string gloss_map;
		std::string ao_map;
	};

	class raw_assets
	{
	public:
		explicit raw_assets(std::filesystem::path pack_root);

		std::shared_ptr<const model> load_model(const std::string& name);
		const material& load_material(const std::string& name);

		std::filesystem::path image_path(const std::string& stem) const;

		std::vector<std::string> missing_models() const;

		std::vector<std::string> list_models() const;

		void set_cast_root(std::filesystem::path root);
		void add_image_root(std::filesystem::path root);

		using material_hook = std::function<void(material& entry, const std::filesystem::path& folder)>;
		void set_material_hook(material_hook hook) { material_hook_ = std::move(hook); }

		void register_material(material entry);

		std::string find_ground_texture() const;
		const std::filesystem::path& cast_root() const { return cast_root_; }

		std::string find_cubemap() const;

	private:
		std::optional<std::filesystem::path> find(const std::string& folder, const std::string& name) const;

		std::shared_ptr<const model> load_cast_model(const std::string& name);

		std::filesystem::path root_;
		std::filesystem::path cast_root_;
		std::vector<std::filesystem::path> image_roots_;
		material_hook material_hook_;
		std::unordered_map<std::string, std::unordered_map<std::string, std::filesystem::path>> index_;
		mutable std::mutex mutex_;
		std::unordered_map<std::string, std::shared_ptr<const model>> models_;
		std::unordered_map<std::string, material> materials_;
		std::vector<std::string> missing_;
	};

	struct xmodel_header
	{
		std::array<std::string, 4> lod_names;
		int lod_count = 0;
		int collision_lod = -1;
		std::vector<collision_triangle> collision;
		std::vector<std::vector<std::string>> lod_materials;
		double radius = 0.0;
	};

	bool parse_xmodel(const std::vector<uint8_t>& data, xmodel_header& out);
	bool parse_xmodel_surfs(const std::vector<uint8_t>& data, std::vector<model_mesh>& out);
	bool parse_material(const std::vector<uint8_t>& data, material& out);
}
