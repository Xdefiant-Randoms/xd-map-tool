#include "import/cod4/raw_assets.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <fstream>

#include "core/binary_reader.hpp"
#include "core/log.hpp"
#include "import/cast/cast_file.hpp"

namespace map_tool::cod4
{
	namespace
	{
		constexpr uint16_t k_version = 0x19;

		std::string lower(std::string text)
		{
			for (char& c : text)
			{
				c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
			}
			return text;
		}

		std::vector<uint8_t> read_bytes(const std::filesystem::path& file)
		{
			std::ifstream stream(file, std::ios::binary);
			return stream ? std::vector<uint8_t>((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>())
			              : std::vector<uint8_t>{};
		}

		bool solve_corner(const vec3& n, const double nw, const vec3& sv, const double sw, const vec3& tv, const double tw, vec3& out)
		{
			const double det = dot(n, cross(sv, tv));
			if (std::fabs(det) < 1e-12)
			{
				return false;
			}
			out = (cross(sv, tv) * nw + cross(tv, n) * sw + cross(n, sv) * tw) / det;
			return true;
		}
	}

	bool parse_xmodel(const std::vector<uint8_t>& data, xmodel_header& out)
	{
		binary_reader r(data);
		if (r.u16() != k_version)
		{
			return false;
		}
		r.u8();
		float bounds[6];
		for (float& b : bounds)
		{
			b = r.f32();
		}
		out.radius = std::fabs(bounds[3]);
		r.cstr();
		for (int i = 0; i < 4; ++i)
		{
			r.f32();
			out.lod_names[i] = r.cstr();
			if (!out.lod_names[i].empty())
			{
				out.lod_count = i + 1;
			}
		}
		out.collision_lod = r.i32();
		const uint32_t surf_count = r.u32();
		for (uint32_t s = 0; s < surf_count && !r.failed(); ++s)
		{
			const uint32_t tri_count = r.u32();
			struct raw_tri
			{
				float plane[4], svec[4], tvec[4];
			};
			std::vector<raw_tri> tris(tri_count);
			for (auto& t : tris)
			{
				for (float& v : t.plane)
				{
					v = r.f32();
				}
				for (float& v : t.svec)
				{
					v = r.f32();
				}
				for (float& v : t.tvec)
				{
					v = r.f32();
				}
			}
			r.skip(24);
			r.i32();
			const int32_t contents = r.i32();
			r.i32();
			for (const auto& t : tris)
			{
				const vec3 n{t.plane[0], t.plane[1], t.plane[2]};
				const vec3 sv{t.svec[0], t.svec[1], t.svec[2]};
				const vec3 tv{t.tvec[0], t.tvec[1], t.tvec[2]};
				collision_triangle tri;
				tri.contents = contents;
				if (solve_corner(n, t.plane[3], sv, t.svec[3], tv, t.tvec[3], tri.a) &&
				    solve_corner(n, t.plane[3], sv, t.svec[3] + 1.0, tv, t.tvec[3], tri.b) &&
				    solve_corner(n, t.plane[3], sv, t.svec[3], tv, t.tvec[3] + 1.0, tri.c))
				{
					out.collision.push_back(tri);
				}
			}
		}
		for (int lod = 0; lod < out.lod_count && !r.failed(); ++lod)
		{
			const uint16_t count = r.u16();
			std::vector<std::string> names;
			for (uint16_t i = 0; i < count; ++i)
			{
				names.push_back(r.cstr());
			}
			out.lod_materials.push_back(std::move(names));
		}
		return !r.failed() && out.lod_count > 0;
	}

	bool parse_xmodel_surfs(const std::vector<uint8_t>& data, std::vector<model_mesh>& out)
	{
		binary_reader r(data);
		if (r.u16() != k_version)
		{
			return false;
		}
		const uint16_t mesh_count = r.u16();
		for (uint16_t m = 0; m < mesh_count && !r.failed(); ++m)
		{
			r.u8();
			r.u16();
			const uint16_t vertex_count = r.u16();
			const uint16_t tri_count = r.u16();
			const uint16_t vertex_count2 = r.u16();
			const bool rigged = vertex_count != vertex_count2;
			if (!rigged)
			{
				r.u16();
				r.u16();
			}
			else
			{
				r.u16();
				while (!r.failed())
				{
					const uint16_t count = r.u16();
					if (count == 0)
					{
						break;
					}
					r.u16();
				}
				r.u16();
			}

			model_mesh mesh;
			mesh.positions.reserve(vertex_count * 3);
			mesh.normals.reserve(vertex_count * 3);
			mesh.uvs.reserve(vertex_count * 2);
			mesh.colors.reserve(vertex_count * 4);
			for (uint16_t v = 0; v < vertex_count && !r.failed(); ++v)
			{
				const float nx = r.f32(), ny = r.f32(), nz = r.f32();
				uint8_t rgba[4];
				for (uint8_t& c : rgba)
				{
					c = r.u8();
				}
				const float u = r.f32(), vv = r.f32();
				r.skip(24);
				uint8_t weights = 0;
				if (rigged)
				{
					weights = r.u8();
					r.u16();
				}
				const float px = r.f32(), py = r.f32(), pz = r.f32();
				if (rigged)
				{
					r.skip(static_cast<size_t>(weights) * 4);
				}
				mesh.positions.insert(mesh.positions.end(), {px, py, pz});
				mesh.normals.insert(mesh.normals.end(), {nx, ny, nz});
				mesh.uvs.insert(mesh.uvs.end(), {u, vv});
				mesh.colors.insert(mesh.colors.end(), rgba, rgba + 4);
			}
			mesh.indices.reserve(static_cast<size_t>(tri_count) * 3);
			for (uint16_t t = 0; t < tri_count && !r.failed(); ++t)
			{
				const uint16_t a = r.u16(), b = r.u16(), c = r.u16();
				if (a >= vertex_count || b >= vertex_count || c >= vertex_count)
				{
					return false;
				}
				mesh.indices.insert(mesh.indices.end(), {a, c, b});
			}
			out.push_back(std::move(mesh));
		}
		return !r.failed();
	}

	bool parse_material(const std::vector<uint8_t>& data, material& out)
	{
		binary_reader r(data);
		if (data.size() < 0x40)
		{
			return false;
		}
		r.seek(0x09);
		out.sort_key = r.u8();
		r.seek(0x30);
		const uint16_t texture_count = r.u16();
		r.u16();
		const uint32_t techset_offset = r.u32();
		const uint32_t texture_table = r.u32();
		if (r.failed() || texture_table + texture_count * 12ull > data.size())
		{
			return false;
		}
		out.techset = r.cstr_at(techset_offset);
		r.seek(texture_table);
		for (uint16_t i = 0; i < texture_count; ++i)
		{
			const uint32_t semantic = r.u32();
			r.u32();
			const uint32_t image = r.u32();
			const auto semantic_name = r.cstr_at(semantic);
			const auto image_name = r.cstr_at(image);
			if (semantic_name == "colorMap")
			{
				out.color_map = image_name;
			}
			else if (semantic_name == "normalMap")
			{
				out.normal_map = image_name;
			}
			else if (semantic_name == "specularMap")
			{
				out.specular_map = image_name;
			}
		}
		if (out.techset.rfind("unlit_multiply", 0) == 0)
		{
			out.blend = blend_mode::multiply;
		}
		else if (out.techset.rfind("unlit_add", 0) == 0 || out.techset.rfind("effect", 0) == 0)
		{
			out.blend = blend_mode::add;
		}
		else if (out.techset.find("_t0") != std::string::npos)
		{
			out.blend = blend_mode::alpha_test;
		}
		else if (out.techset.find("_b0") != std::string::npos || out.sort_key >= 43)
		{
			out.blend = blend_mode::blend;
		}
		out.found = !r.failed();
		return out.found;
	}

	raw_assets::raw_assets(std::filesystem::path pack_root) : root_(std::move(pack_root))
	{
		for (const char* folder : {"xmodel", "xmodelsurfs", "materials", "images"})
		{
			auto& entries = index_[folder];
			std::error_code error;
			for (const auto& item : std::filesystem::directory_iterator(root_ / "raw" / folder, error))
			{
				if (item.is_regular_file())
				{
					entries.emplace(lower(item.path().filename().string()), item.path());
				}
			}
		}
	}

	std::optional<std::filesystem::path> raw_assets::find(const std::string& folder, const std::string& name) const
	{
		const auto f = index_.find(folder);
		if (f == index_.end())
		{
			return std::nullopt;
		}
		const auto it = f->second.find(lower(name));
		return it == f->second.end() ? std::nullopt : std::optional(it->second);
	}

	std::filesystem::path raw_assets::image_path(const std::string& stem) const
	{
		if (stem.rfind("png:", 0) == 0)
		{
			const auto path = std::filesystem::path(stem.substr(4)).lexically_normal();
			std::error_code error;
			const auto inside = [&](const std::filesystem::path& root)
			{
				return !root.empty() && path.string().rfind(root.lexically_normal().string(), 0) == 0;
			};
			const bool allowed = inside(cast_root_) || std::any_of(image_roots_.begin(), image_roots_.end(), inside);
			return allowed && std::filesystem::is_regular_file(path, error) ? path : std::filesystem::path{};
		}
		return find("images", stem + ".iwi").value_or(std::filesystem::path{});
	}

	void raw_assets::set_cast_root(std::filesystem::path root)
	{
		cast_root_ = std::move(root);
	}

	void raw_assets::add_image_root(std::filesystem::path root)
	{
		image_roots_.push_back(std::move(root));
	}

	void raw_assets::register_material(material entry)
	{
		std::lock_guard lock(mutex_);
		const auto key = lower(entry.name);
		materials_[key] = std::move(entry);
	}

	std::string raw_assets::find_ground_texture() const
	{
		std::filesystem::path best;
		int best_score = 0;
		std::error_code error;
		for (auto it = std::filesystem::recursive_directory_iterator(cast_root_, error); !error && it != std::filesystem::recursive_directory_iterator(); it.increment(error))
		{
			if (!it->is_regular_file(error))
			{
				continue;
			}
			const auto name = lower(it->path().filename().string());
			if (it->path().extension() != ".png" || name.find("_c.png") == std::string::npos)
			{
				continue;
			}
			int score = 0;
			for (const char* word : {"dirt", "sand", "ground", "soil", "gravel"})
			{
				if (name.find(word) != std::string::npos)
				{
					score += 10;
				}
			}
			if (!score)
			{
				continue;
			}
			if (name.rfind("i_t7_", 0) == 0 || name.rfind("i_t8_", 0) == 0 || name.rfind("i_t9_", 0) == 0)
			{
				score += 20;
			}
			for (const char* bad : {"decal", "fence", "pot", "plaster", "cloth", "canvas", "branch", "foliage"})
			{
				if (name.find(bad) != std::string::npos)
				{
					score -= 25;
				}
			}
			if (score > best_score)
			{
				best_score = score;
				best = it->path();
			}
		}
		return best.empty() ? std::string{} : "png:" + best.lexically_normal().string();
	}

	std::shared_ptr<const model> raw_assets::load_cast_model(const std::string& name)
	{
		const auto folder = cast_root_ / name;
		const auto file = folder / (name + ".cast");
		std::error_code exists_error;
		if (!std::filesystem::exists(file, exists_error))
		{
			return nullptr;
		}
		cast::file parsed;
		std::string error;
		if (!cast::load(file, cast::units::centimetres, parsed, error))
		{
			log::warn("cast {}: {}", name, error);
			return nullptr;
		}
		auto result = std::make_shared<model>();
		result->name = name;
		double radius = 0;
		for (const auto& mesh : parsed.meshes)
		{
			for (size_t i = 0; i + 2 < mesh.positions.size(); i += 3)
			{
				radius = std::max(radius, std::sqrt(double(mesh.positions[i]) * mesh.positions[i] + double(mesh.positions[i + 1]) * mesh.positions[i + 1] + double(mesh.positions[i + 2]) * mesh.positions[i + 2]));
			}
		}
		result->radius = radius;
		result->meshes = std::move(parsed.meshes);

		std::lock_guard lock(mutex_);
		for (const auto& m : parsed.materials)
		{
			const auto key = lower(m.name);
			if (materials_.count(key))
			{
				continue;
			}
			material entry;
			entry.name = m.name;
			entry.found = true;
			entry.techset = "cast";
			if (!m.albedo.empty())
			{
				entry.color_map = "png:" + (folder / m.albedo).lexically_normal().string();
			}
			if (!m.normal.empty())
			{
				entry.normal_map = "png:" + (folder / m.normal).lexically_normal().string();
			}
			static constexpr const char* k_cutout[] = {"foliage", "grass", "leaf", "leaves", "plant", "bush", "tree", "ivy", "vine", "wire", "fence", "decal", "chainlink", "net"};
			for (const char* hint : k_cutout)
			{
				if (key.find(hint) != std::string::npos)
				{
					entry.blend = blend_mode::alpha_test;
					break;
				}
			}
			if (key.find("glass") != std::string::npos || key.find("window") != std::string::npos)
			{
				entry.blend = blend_mode::blend;
			}
			if (material_hook_)
			{
				material_hook_(entry, folder);
			}
			materials_.emplace(key, std::move(entry));
		}
		return result;
	}

	std::shared_ptr<const model> raw_assets::load_model(const std::string& name)
	{
		const auto key = lower(name);
		{
			std::lock_guard lock(mutex_);
			if (const auto it = models_.find(key); it != models_.end())
			{
				return it->second;
			}
		}

		std::shared_ptr<const model> cast_model;
		if (!cast_root_.empty())
		{
			cast_model = load_cast_model(name);
			std::lock_guard lock(mutex_);
			if (!cast_model)
			{
				missing_.push_back(name);
			}
			models_.emplace(key, cast_model);
			return cast_model;
		}

		std::shared_ptr<model> result;
		const auto file = find("xmodel", name);
		xmodel_header header;
		if (file && parse_xmodel(read_bytes(*file), header))
		{
			const auto surfs_file = find("xmodelsurfs", header.lod_names[0]);
			std::vector<model_mesh> meshes;
			if (surfs_file && parse_xmodel_surfs(read_bytes(*surfs_file), meshes))
			{
				result = std::make_shared<model>();
				result->name = name;
				result->radius = header.radius;
				result->collision = std::move(header.collision);
				const auto& materials = header.lod_materials.empty() ? std::vector<std::string>{} : header.lod_materials[0];
				for (size_t i = 0; i < meshes.size(); ++i)
				{
					meshes[i].material = i < materials.size() ? materials[i] : std::string{};
				}
				result->meshes = std::move(meshes);
			}
		}

		std::lock_guard lock(mutex_);
		if (!result)
		{
			missing_.push_back(name);
		}
		models_.emplace(key, result);
		return result;
	}

	const material& raw_assets::load_material(const std::string& name)
	{
		const auto key = lower(name);
		std::lock_guard lock(mutex_);
		if (const auto it = materials_.find(key); it != materials_.end())
		{
			return it->second;
		}
		material parsed;
		parsed.name = name;
		if (const auto file = find("materials", name))
		{
			parse_material(read_bytes(*file), parsed);
		}
		return materials_.emplace(key, std::move(parsed)).first->second;
	}

	std::vector<std::string> raw_assets::list_models() const
	{
		std::vector<std::string> out;
		if (const auto models = index_.find("xmodel"); models != index_.end())
		{
			for (const auto& [name, path] : models->second)
			{
				out.push_back(path.filename().string());
			}
		}
		std::error_code error;
		for (const auto& item : std::filesystem::directory_iterator(cast_root_, error))
		{
			const auto name = item.path().filename().string();
			if (item.is_directory() && std::filesystem::exists(item.path() / (name + ".cast"), error))
			{
				out.push_back(name);
			}
		}
		std::sort(out.begin(), out.end());
		return out;
	}

	std::string raw_assets::find_cubemap() const
	{
		const auto images = index_.find("images");
		if (images == index_.end())
		{
			return {};
		}
		std::vector<std::filesystem::path> sorted;
		for (const auto& [name, path] : images->second)
		{
			sorted.push_back(path);
		}
		std::sort(sorted.begin(), sorted.end());
		for (const auto& path : sorted)
		{
			std::ifstream stream(path, std::ios::binary);
			char header[6]{};
			if (stream.read(header, sizeof(header)) && header[0] == 'I' && header[1] == 'W' && header[2] == 'i' && (header[5] & 0x04))
			{
				return path.stem().string();
			}
		}
		return {};
	}

	std::vector<std::string> raw_assets::missing_models() const
	{
		std::lock_guard lock(mutex_);
		return missing_;
	}
}
