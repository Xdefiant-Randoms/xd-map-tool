#include "scene/scene.hpp"

#include <algorithm>
#include <atomic>
#include <format>
#include <fstream>
#include <functional>
#include <memory>
#include <set>
#include <sstream>
#include <thread>
#include <unordered_map>

#include <rapidjson/document.h>

#include "core/log.hpp"
#include "geometry/brush_mesh.hpp"
#include "geometry/patch_mesh.hpp"
#include "import/cod4/map_file.hpp"
#include "import/cod4/tool_materials.hpp"
#include "import/cw/collision_models.hpp"
#include "import/cw/shading_table.hpp"
#include "import/cw/spline_deform.hpp"
#include "import/cw/terrain_capture.hpp"
#include "import/cw/tint_table.hpp"
#include "import/cw/world_capture.hpp"

namespace map_tool::scene
{
	namespace
	{
		bool is_logic_brush_entity(const std::string_view classname)
		{
			return classname.rfind("trigger_", 0) == 0 || classname == "info_volume" || classname == "reflection_probe";
		}

		bool is_marker(const std::string_view classname)
		{
			return classname.rfind("mp_", 0) == 0 || classname.rfind("info_player", 0) == 0 ||
			       classname == "reflection_probe" || classname.rfind("node_", 0) == 0 ||
			       classname == "script_origin" || classname == "script_model";
		}

		bool blocks(const cw::model_collision* model)
		{
			return model &&
			       std::any_of(model->flags.begin(), model->flags.end(), [](uint8_t f) { return (f & 3) != 0; });
		}

		model_kind kind_from_name(std::string name)
		{
			for (char& c : name)
			{
				c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
			}
			if (name.find("grass") != std::string::npos)
			{
				return model_kind::grass;
			}
			for (const char* word : {"foliage", "brush", "bush", "plant"})
			{
				if (name.find(word) != std::string::npos)
				{
					return model_kind::foliage;
				}
			}
			for (const char* word : {"pebble", "debris", "rubble", "trash", "garbage", "paper"})
			{
				if (name.find(word) != std::string::npos)
				{
					return model_kind::clutter;
				}
			}
			return model_kind::structure;
		}

		std::string read_text(const std::filesystem::path& file)
		{
			std::ifstream stream(file, std::ios::binary);
			if (!stream)
			{
				return {};
			}
			std::ostringstream buffer;
			buffer << stream.rdbuf();
			return buffer.str();
		}

		class builder
		{
		  public:
			builder(std::filesystem::path pack_root, const build_options& options, scene& out)
			    : root_(std::move(pack_root)), options_(options), out_(out)
			{
			}

			bool run(const std::filesystem::path& map_path, std::string& error)
			{
				const auto* map = load(map_path, error);
				if (!map)
				{
					return false;
				}
				add_map(*map, transform{}, map_path.filename().string(), 0);
				return true;
			}

		  private:
			const cod4::map_file* load(const std::filesystem::path& file, std::string& error)
			{
				const auto key = file.lexically_normal().generic_string();
				if (const auto found = cache_.find(key); found != cache_.end())
				{
					return found->second.get();
				}
				const auto text = read_text(file);
				if (text.empty())
				{
					error = std::format("cannot read {}", file.string());
					cache_.emplace(key, nullptr);
					return nullptr;
				}
				auto parsed = cod4::parse_map(text);
				if (!parsed.map)
				{
					error = std::format("{}: {}", file.filename().string(), parsed.error);
					cache_.emplace(key, nullptr);
					return nullptr;
				}
				auto owned = std::make_unique<cod4::map_file>(std::move(*parsed.map));
				const auto* raw = owned.get();
				cache_.emplace(key, std::move(owned));
				return raw;
			}

			void grow_bounds(const vec3& p)
			{
				out_.bounds_min = vmin(out_.bounds_min, p);
				out_.bounds_max = vmax(out_.bounds_max, p);
			}

			void add_map(const cod4::map_file& map, const transform& placement, const std::string& source,
			             const int depth)
			{
				for (const auto& item : map.entities)
				{
					++out_.counts.entities;
					const auto classname = item.classname();

					if (classname == "misc_prefab")
					{
						add_prefab(item, placement, source, depth);
						continue;
					}
					if (classname == "misc_model")
					{
						add_model(item, placement, source);
						continue;
					}
					if (is_marker(classname) && item.brushes.empty() && item.patches.empty())
					{
						marker m;
						m.classname = std::string(classname);
						m.origin = placement.apply(item.get_vec3("origin").value_or(vec3{}));
						m.angles = item.get_vec3("angles").value_or(vec3{});
						m.targetname = std::string(item.get("targetname"));
						out_.markers.push_back(std::move(m));
						continue;
					}
					if (is_logic_brush_entity(classname))
					{
						continue;
					}
					for (const auto& brush : item.brushes)
					{
						add_brush(brush, placement);
					}
					for (const auto& patch : item.patches)
					{
						add_patch(patch, placement);
					}
				}
			}

			void add_prefab(const cod4::entity& item, const transform& placement, const std::string& source,
			                const int depth)
			{
				++out_.counts.prefabs;
				const auto model = std::string(item.get("model"));
				if (model.empty())
				{
					return;
				}
				if (depth >= options_.max_prefab_depth)
				{
					out_.warnings.push_back(std::format("{}: prefab depth limit at {}", source, model));
					return;
				}
				const auto file = root_ / "map_source" / model;
				std::string error;
				const auto* prefab = load(file, error);
				if (!prefab)
				{
					++out_.counts.prefabs_missing;
					out_.warnings.push_back(std::format("{}: prefab {} skipped ({})", source, model, error));
					return;
				}
				const auto local =
				    entity_transform(item.get_vec3("origin").value_or(vec3{}), item.get_vec3("angles").value_or(vec3{}),
				                     item.get_double("modelscale", 1.0));
				add_map(*prefab, placement * local, model, depth + 1);
			}

			void add_model(const cod4::entity& item, const transform& placement, const std::string& source)
			{
				const auto name = std::string(item.get("model"));
				if (name.empty())
				{
					return;
				}
				const auto local =
				    entity_transform(item.get_vec3("origin").value_or(vec3{}), item.get_vec3("angles").value_or(vec3{}),
				                     item.get_double("modelscale", 1.0));
				add_model_instance(name, placement * local, source);
			}

		  public:
			void add_model_instance(const std::string& name, const transform& world, const std::string& source)
			{
				++out_.counts.models;
				out_.models.push_back({name, world, source});

				const auto loaded = out_.assets ? out_.assets->load_model(name) : nullptr;
				if (!loaded)
				{
					++out_.counts.models_missing;
					return;
				}
				cod4::surface_rule rule;
				const bool flip = world.mirrors();
				const uint32_t collision_source = source_id("model:" + name);
				const auto add = [&](const vec3& a, const vec3& b, const vec3& c)
				{
					if (flip)
					{
						add_triangle_collision(a, c, b, rule, collision_source);
					}
					else
					{
						add_triangle_collision(a, b, c, rule, collision_source);
					}
				};
				for (const auto& tri : loaded->collision)
				{
					add(world.apply(tri.a), world.apply(tri.b), world.apply(tri.c));
				}
				if (loaded->collision.empty() && options_.mesh_collision && wants_mesh_collision(name, *loaded))
				{
					if (out_.counts.collision_triangles >= options_.max_mesh_collision_triangles)
					{
						collision_budget_hit_ = true;
						return;
					}
					for (const auto& mesh : loaded->meshes)
					{
						for (size_t t = 0; t + 2 < mesh.indices.size(); t += 3)
						{
							const auto vertex = [&](const uint32_t i)
							{
								return world.apply(
								    {mesh.positions[i * 3], mesh.positions[i * 3 + 1], mesh.positions[i * 3 + 2]});
							};
							add(vertex(mesh.indices[t]), vertex(mesh.indices[t + 1]), vertex(mesh.indices[t + 2]));
						}
					}
				}
			}

			bool collision_budget_hit() const
			{
				return collision_budget_hit_;
			}

			void use_real_collision()
			{
				options_.mesh_collision = false;
			}

			void set_spline_collision(std::function<bool(const std::string&)> collides)
			{
				spline_collides_ = std::move(collides);
			}

			void add_flagged_collision(const transform& world, const cw::model_collision& model, const uint32_t source)
			{
				const bool flip = world.mirrors();
				for (size_t t = 0; t < model.flags.size(); ++t)
				{
					const float* f = &model.triangles[t * 9];
					const vec3 a = world.apply({f[0], f[1], f[2]}), b = world.apply({f[3], f[4], f[5]}),
					           c = world.apply({f[6], f[7], f[8]});
					cod4::surface_rule rule;
					rule.blocks_bullets = model.flags[t] & 1;
					rule.blocks_players = model.flags[t] & 2;
					if (flip)
					{
						add_triangle_collision(a, c, b, rule, source);
					}
					else
					{
						add_triangle_collision(a, b, c, rule, source);
					}
				}
			}

			void add_surface(const std::string& material, const std::vector<vec3>& positions,
			                 const std::vector<vec3>& normals, const std::vector<vec2>& uvs,
			                 const std::vector<uint32_t>& indices)
			{
				auto& batch = batch_for(material);
				const auto base = static_cast<uint32_t>(batch.positions.size() / 3);
				for (size_t i = 0; i < positions.size(); ++i)
				{
					add_render_vertex(batch, positions[i], normals[i], uvs[i]);
					grow_bounds(positions[i]);
				}
				const cod4::surface_rule rule;
				const uint32_t source = source_id(material);
				for (size_t t = 0; t + 2 < indices.size(); t += 3)
				{
					batch.indices.insert(batch.indices.end(),
					                     {base + indices[t], base + indices[t + 1], base + indices[t + 2]});
					add_triangle_collision(positions[indices[t]], positions[indices[t + 1]], positions[indices[t + 2]],
					                       rule, source);
					++out_.counts.render_triangles;
				}
			}

			bool add_spline_instance(const std::string& name, const cw::spline_deform& controls, const uint32_t index)
			{
				++out_.counts.models;
				const auto loaded = out_.assets ? out_.assets->load_model(name) : nullptr;
				if (!loaded)
				{
					++out_.counts.models_missing;
					return false;
				}
				const bool collides = spline_collides_ ? spline_collides_(name) : !is_mesh_collision_skip(name);
				const uint32_t collision_source = source_id("spline:" + name);
				const cod4::surface_rule rule;
				for (const auto& mesh : loaded->meshes)
				{
					const size_t count = mesh.positions.size() / 3;
					std::vector<vec3> world(count), normals(count);
					bool folded = false;
					for (size_t i = 0; i < count; ++i)
					{
						const vec3 p{mesh.positions[i * 3], mesh.positions[i * 3 + 1], mesh.positions[i * 3 + 2]};
						if (!controls.deform(p, index, world[i]))
						{
							return false;
						}
						const vec3 n = i * 3 + 2 < mesh.normals.size()
						                   ? vec3{mesh.normals[i * 3], mesh.normals[i * 3 + 1], mesh.normals[i * 3 + 2]}
						                   : vec3{0, 0, 1};
						if (!controls.normal(p, n, index, normals[i]))
						{
							folded = true;
						}
					}
					if (folded)
					{
						std::fill(normals.begin(), normals.end(), vec3{});
						for (size_t t = 0; t + 2 < mesh.indices.size(); t += 3)
						{
							const auto a = mesh.indices[t], b = mesh.indices[t + 1], c = mesh.indices[t + 2];
							const vec3 face = cross(world[b] - world[a], world[c] - world[a]);
							normals[a] += face;
							normals[b] += face;
							normals[c] += face;
						}
						for (auto& n : normals)
						{
							n = normalize(n);
						}
					}
					auto& batch = batch_for(mesh.material);
					const auto base = static_cast<uint32_t>(batch.positions.size() / 3);
					for (size_t i = 0; i < count; ++i)
					{
						const vec2 uv =
						    i * 2 + 1 < mesh.uvs.size() ? vec2{mesh.uvs[i * 2], mesh.uvs[i * 2 + 1]} : vec2{};
						add_render_vertex(batch, world[i], normals[i], uv,
						                  i * 4 + 3 < mesh.colors.size() ? &mesh.colors[i * 4] : nullptr);
						grow_bounds(world[i]);
					}
					for (size_t t = 0; t + 2 < mesh.indices.size(); t += 3)
					{
						const auto a = mesh.indices[t], b = mesh.indices[t + 1], c = mesh.indices[t + 2];
						batch.indices.insert(batch.indices.end(), {base + a, base + b, base + c});
						++out_.counts.render_triangles;
						if (collides)
						{
							add_triangle_collision(world[a], world[b], world[c], rule, collision_source);
						}
					}
				}
				return true;
			}

			void add_world_surface(const std::string& material, const cw::world_capture& world,
			                       const cw::world_surface& surface, const bool collides)
			{
				auto& batch = batch_for(material);
				const auto base = static_cast<uint32_t>(batch.positions.size() / 3);
				for (uint32_t v = 0; v < surface.vertex_count; ++v)
				{
					const uint32_t vertex = surface.first_vertex + v;
					const vec3 p = world.position(vertex);
					add_render_vertex(batch, p, world.normal(vertex), world.uv(vertex), world.colour(vertex));
					grow_bounds(p);
				}
				const cod4::surface_rule rule;
				const uint32_t source = source_id("world:" + material);
				for (uint32_t t = 0; t < surface.triangle_count; ++t)
				{
					const uint32_t a = world.index(surface.first_index + t * 3),
					               c = world.index(surface.first_index + t * 3 + 1),
					               b = world.index(surface.first_index + t * 3 + 2);
					batch.indices.insert(batch.indices.end(), {base + a, base + b, base + c});
					++out_.counts.render_triangles;
					if (collides)
					{
						add_triangle_collision(world.position(surface.first_vertex + a),
						                       world.position(surface.first_vertex + b),
						                       world.position(surface.first_vertex + c), rule, source);
					}
				}
			}

			void add_marker(marker m)
			{
				out_.markers.push_back(std::move(m));
			}

		  private:
			bool wants_mesh_collision(const std::string& name, const cod4::model& m) const
			{
				return m.radius >= options_.mesh_collision_min_radius && !is_mesh_collision_skip(name);
			}

			static bool is_mesh_collision_skip(const std::string& name)
			{
				std::string lowered(name);
				for (char& c : lowered)
				{
					c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
				}
				for (const char* skip : {"foliage", "grass", "tree", "bush", "plant", "leaf", "ivy", "decal", "fx_",
				                         "light_", "wire", "cable", "debris", "trash", "garbage", "paper"})
				{
					if (lowered.find(skip) != std::string::npos)
					{
						return true;
					}
				}
				return false;
			}

			bool collision_budget_hit_ = false;
			std::function<bool(const std::string&)> spline_collides_;

		  public:
			uint32_t source_id(const std::string& name)
			{
				const auto [it, inserted] =
				    source_ids_.emplace(name, static_cast<uint32_t>(out_.collision.sources.size()));
				if (inserted)
				{
					out_.collision.sources.push_back(name);
				}
				return it->second;
			}

			void add_triangle_collision(const vec3& a, const vec3& b, const vec3& c, const cod4::surface_rule& rule,
			                            const uint32_t source)
			{
				const uint8_t flags =
				    static_cast<uint8_t>((rule.blocks_bullets ? 1 : 0) | (rule.blocks_players ? 2 : 0));
				auto& mesh = out_.collision;
				const auto base = static_cast<uint32_t>(mesh.vertices.size());
				mesh.vertices.insert(mesh.vertices.end(), {a, b, c});
				mesh.indices.insert(mesh.indices.end(), {base, base + 1, base + 2});
				mesh.flags.push_back(flags);
				mesh.source.push_back(source);
				if (flags)
				{
					++out_.counts.collision_triangles;
				}
			}

			void add_render_vertex(mesh_batch& batch, const vec3& p, const vec3& n, const vec2& uv,
			                       const uint8_t* rgba = nullptr)
			{
				static constexpr uint8_t k_white[4] = {255, 255, 255, 255};
				batch.positions.insert(batch.positions.end(),
				                       {static_cast<float>(p.x), static_cast<float>(p.y), static_cast<float>(p.z)});
				batch.normals.insert(batch.normals.end(),
				                     {static_cast<float>(n.x), static_cast<float>(n.y), static_cast<float>(n.z)});
				batch.uvs.insert(batch.uvs.end(), {static_cast<float>(uv.x), static_cast<float>(uv.y)});
				const uint8_t* color = rgba ? rgba : k_white;
				batch.colors.insert(batch.colors.end(), color, color + 4);
			}

			void note_sky(const std::string& material)
			{
				if (std::find(out_.sky_materials.begin(), out_.sky_materials.end(), material) ==
				    out_.sky_materials.end())
				{
					out_.sky_materials.push_back(material);
				}
			}

			void add_brush(const cod4::brush& brush, const transform& placement)
			{
				++out_.counts.brushes;
				const bool flip = placement.mirrors();
				for (const auto& polygon : geometry::build_brush(brush))
				{
					++out_.counts.faces;
					const auto rule = cod4::classify_surface(polygon.source->material, brush.contents);

					std::vector<vec3> world(polygon.points.size());
					for (size_t i = 0; i < world.size(); ++i)
					{
						world[i] = placement.apply(polygon.points[i]);
						grow_bounds(world[i]);
					}
					const vec3 normal = normalize(placement.apply_direction(polygon.normal) * (flip ? -1.0 : 1.0));

					for (size_t i = 1; i + 1 < world.size(); ++i)
					{
						size_t ia = 0, ib = i, ic = i + 1;
						if (flip)
						{
							std::swap(ib, ic);
						}
						add_triangle_collision(world[ia], world[ib], world[ic], rule,
						                       source_id(polygon.source->material));
					}

					if (rule.sky)
					{
						note_sky(polygon.source->material);
					}
					if (!rule.render)
					{
						continue;
					}
					auto& batch = batch_for(polygon.source->material);
					const auto base = static_cast<uint32_t>(batch.positions.size() / 3);
					for (size_t i = 0; i < world.size(); ++i)
					{
						add_render_vertex(batch, world[i], normal, polygon.uvs[i]);
					}
					for (uint32_t i = 1; i + 1 < world.size(); ++i)
					{
						if (flip)
						{
							batch.indices.insert(batch.indices.end(), {base, base + i + 1, base + i});
						}
						else
						{
							batch.indices.insert(batch.indices.end(), {base, base + i, base + i + 1});
						}
						++out_.counts.render_triangles;
					}
				}
			}

			void add_patch(const cod4::patch& patch, const transform& placement)
			{
				++out_.counts.patches;
				const auto rule = cod4::classify_surface(patch.material, patch.contents);
				const auto tris = geometry::build_patch(patch, options_.patch_subdivisions);
				const bool flip = placement.mirrors();
				const uint32_t patch_source = source_id(patch.material);

				std::vector<vec3> world(tris.positions.size());
				for (size_t i = 0; i < world.size(); ++i)
				{
					world[i] = placement.apply(tris.positions[i]);
					grow_bounds(world[i]);
				}
				for (size_t t = 0; t + 2 < tris.indices.size(); t += 3)
				{
					auto a = tris.indices[t], b = tris.indices[t + 1], c = tris.indices[t + 2];
					if (flip)
					{
						std::swap(b, c);
					}
					add_triangle_collision(world[a], world[b], world[c], rule, patch_source);
				}

				if (!rule.render)
				{
					return;
				}
				auto& batch = batch_for(patch.material);
				const auto base = static_cast<uint32_t>(batch.positions.size() / 3);
				for (size_t i = 0; i < world.size(); ++i)
				{
					const vec3 n = normalize(placement.apply_direction(tris.normals[i]) * (flip ? -1.0 : 1.0));
					add_render_vertex(batch, world[i], n, {tris.uvs[i].x / 1024.0, tris.uvs[i].y / 1024.0},
					                  &tris.colors[i * 4]);
				}
				for (size_t t = 0; t + 2 < tris.indices.size(); t += 3)
				{
					const uint32_t a = base + tris.indices[t], b = base + tris.indices[t + 1],
					               c = base + tris.indices[t + 2];
					if (flip)
					{
						batch.indices.insert(batch.indices.end(), {a, c, b});
					}
					else
					{
						batch.indices.insert(batch.indices.end(), {a, b, c});
					}
					++out_.counts.render_triangles;
				}
			}

			mesh_batch& batch_for(const std::string& material)
			{
				auto& batch = out_.batches[material];
				if (batch.material.empty())
				{
					batch.material = material;
				}
				return batch;
			}

			std::filesystem::path root_;
			build_options options_;
			scene& out_;
			std::unordered_map<std::string, std::unique_ptr<cod4::map_file>> cache_;
			std::unordered_map<std::string, uint32_t> source_ids_;
		};

		std::filesystem::path resolve_map(const std::filesystem::path& root, const std::string& map_file)
		{
			std::filesystem::path path(map_file);
			if (!path.has_extension())
			{
				path += ".map";
			}
			if (path.is_absolute())
			{
				return path;
			}
			return root / "map_source" / path;
		}
	}

	bool build(const std::filesystem::path& pack_root, const std::string& map_file, const build_options& options,
	           scene& out, std::string& out_error)
	{
		if (is_capture(pack_root / map_file))
		{
			return build_capture(pack_root / map_file, options, out, out_error);
		}
		out = scene{};
		const auto path = resolve_map(pack_root, map_file);
		out.map_file = path;
		out.name = path.stem().string();
		out.assets = std::make_shared<cod4::raw_assets>(pack_root);
		const auto cast_root = pack_root / "assets" / "models";
		std::error_code cast_error;
		if (std::filesystem::is_directory(cast_root, cast_error))
		{
			out.assets->set_cast_root(cast_root);
		}

		builder instance(pack_root, options, out);
		if (!instance.run(path, out_error))
		{
			return false;
		}
		const auto missing = out.assets->missing_models();
		out.counts.unique_models = 0;
		{
			std::set<std::string> unique;
			for (const auto& m : out.models)
			{
				unique.insert(m.model);
			}
			out.counts.unique_models = static_cast<int>(unique.size() - missing.size());
		}
		for (const auto& name : missing)
		{
			out.warnings.push_back(std::format("model {} is not in raw/xmodel (stock CoD4 asset?)", name));
		}
		for (const auto& m : out.models)
		{
			if (const auto kind = kind_from_name(m.model); kind != model_kind::structure)
			{
				out.model_kinds.emplace(m.model, kind);
			}
		}
		log::info("scene {}: {} entities, {} brushes ({} faces), {} patches, {} prefabs ({} missing), {} models, "
		          "{} render tris, {} collision tris",
		          out.name, out.counts.entities, out.counts.brushes, out.counts.faces, out.counts.patches,
		          out.counts.prefabs, out.counts.prefabs_missing, out.counts.models, out.counts.render_triangles,
		          out.counts.collision_triangles);
		for (const auto& warning : out.warnings)
		{
			log::warn("{}", warning);
		}
		return true;
	}

	std::vector<std::string> list_maps(const std::filesystem::path& pack_root)
	{
		std::vector<std::string> out;
		std::error_code error;
		for (const auto& item : std::filesystem::directory_iterator(pack_root / "map_source", error))
		{
			if (item.is_regular_file() && item.path().extension() == ".map")
			{
				out.push_back(item.path().stem().string());
			}
		}
		if (out.empty())
		{
			for (const auto& item : std::filesystem::directory_iterator(pack_root, error))
			{
				if (item.is_directory() && is_capture(item.path()))
				{
					out.push_back(item.path().filename().string());
				}
			}
		}
		std::sort(out.begin(), out.end());
		return out;
	}

	namespace
	{
		void prefetch_models(cod4::raw_assets& assets, const std::vector<std::string>& names)
		{
			std::atomic<size_t> next{0};
			const unsigned workers = std::max(2u, std::thread::hardware_concurrency());
			std::vector<std::thread> threads;
			for (unsigned w = 0; w < workers; ++w)
			{
				threads.emplace_back(
				    [&]
				    {
					    for (size_t i = next++; i < names.size(); i = next++)
					    {
						    assets.load_model(names[i]);
					    }
				    });
			}
			for (auto& thread : threads)
			{
				thread.join();
			}
		}

		std::filesystem::path latest_run(const std::filesystem::path& capture)
		{
			std::filesystem::path best;
			std::error_code error;
			for (const auto& item : std::filesystem::directory_iterator(capture / "black_ops_cw" / "placements", error))
			{
				if (item.is_directory() && item.path().filename().string().rfind("run_", 0) == 0 &&
				    item.path().filename() > best.filename())
				{
					best = item.path();
				}
			}
			return best;
		}

		bool load_json(const std::filesystem::path& file, std::string& storage, rapidjson::Document& doc)
		{
			storage = read_text(file);
			if (storage.empty())
			{
				return false;
			}
			doc.ParseInsitu(storage.data());
			return !doc.HasParseError();
		}

		double json_number(const rapidjson::Value& v, const char* key, const double fallback = 0)
		{
			if (!v.IsObject())
			{
				return fallback;
			}
			const auto it = v.FindMember(key);
			return it != v.MemberEnd() && it->value.IsNumber() ? it->value.GetDouble() : fallback;
		}

		vec3 json_xyz(const rapidjson::Value& v, const char* key)
		{
			const auto it = v.FindMember(key);
			if (it == v.MemberEnd() || !it->value.IsObject())
			{
				return {};
			}
			return {json_number(it->value, "X"), json_number(it->value, "Y"), json_number(it->value, "Z")};
		}

		transform quaternion_transform(const rapidjson::Value& q, const vec3& position, const double scale)
		{
			const double x = json_number(q, "X"), y = json_number(q, "Y"), z = json_number(q, "Z"),
			             w = json_number(q, "W", 1);
			transform t;
			const double r[3][3] = {
			    {1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)},
			    {2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)},
			    {2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)},
			};
			for (int row = 0; row < 3; ++row)
			{
				for (int col = 0; col < 3; ++col)
				{
					t.m[row][col] = r[row][col] * scale;
				}
			}
			t.m[0][3] = position.x;
			t.m[1][3] = position.y;
			t.m[2][3] = position.z;
			return t;
		}

		struct ground_mesh
		{
			std::vector<vec3> positions, normals;
			std::vector<vec2> uvs;
			std::vector<uint32_t> indices;
		};

		struct rect
		{
			double x0, y0, x1, y1;

			bool contains(double x, double y) const
			{
				return x >= x0 && x <= x1 && y >= y0 && y <= y1;
			}
		};

		ground_mesh terrain_grid(const cw::terrain_capture& terrain, const rect& area, double step, const rect& uv_area,
		                         const rect* skip)
		{
			ground_mesh out;
			const int w = static_cast<int>(std::ceil((area.x1 - area.x0) / step - 1e-6));
			const int h = static_cast<int>(std::ceil((area.y1 - area.y0) / step - 1e-6));
			if (w <= 0 || h <= 0)
			{
				return out;
			}
			std::vector<uint32_t> remap(static_cast<size_t>(w + 1) * (h + 1), UINT32_MAX);
			const auto vertex = [&](int ix, int iy)
			{
				auto& slot = remap[static_cast<size_t>(iy) * (w + 1) + ix];
				if (slot == UINT32_MAX)
				{
					const double x = area.x0 + ix * step, y = area.y0 + iy * step;
					slot = static_cast<uint32_t>(out.positions.size());
					out.positions.push_back({x, y, terrain.height(x, y)});
					const double d = step * 0.5;
					out.normals.push_back(normalize(vec3{terrain.height(x - d, y) - terrain.height(x + d, y),
					                                     terrain.height(x, y - d) - terrain.height(x, y + d), 2 * d}));
					out.uvs.push_back(
					    {(x - uv_area.x0) / (uv_area.x1 - uv_area.x0), (y - uv_area.y0) / (uv_area.y1 - uv_area.y0)});
				}
				return slot;
			};
			for (int iy = 0; iy < h; ++iy)
			{
				for (int ix = 0; ix < w; ++ix)
				{
					const double cx = area.x0 + (ix + 0.5) * step, cy = area.y0 + (iy + 0.5) * step;
					if (skip && skip->contains(cx, cy))
					{
						continue;
					}
					const uint32_t a = vertex(ix, iy), b = vertex(ix + 1, iy), c = vertex(ix, iy + 1),
					               d = vertex(ix + 1, iy + 1);
					out.indices.insert(out.indices.end(), {a, b, d, a, d, c});
				}
			}
			return out;
		}

		template <typename Builder, typename Stats>
		int scatter_grass(Builder& instance, scene& out, const cw::terrain_capture& terrain, const rect& play,
		                  const Stats& models, const build_options& options)
		{
			const auto mix = [](uint64_t x)
			{
				x += 0x9E3779B97F4A7C15ull;
				x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
				x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
				return x ^ (x >> 31);
			};
			const auto unit = [](uint64_t h, int lane)
			{ return static_cast<double>((h >> (lane * 10)) & 1023) / 1024.0; };

			constexpr double k_occupancy_cell = 32.0;
			const int ow = static_cast<int>(std::ceil((play.x1 - play.x0) / k_occupancy_cell));
			const int oh = static_cast<int>(std::ceil((play.y1 - play.y0) / k_occupancy_cell));
			std::vector<uint8_t> covered(static_cast<size_t>(ow) * oh, 0);
			const auto& collision = out.collision;
			for (size_t t = 0; t < collision.flags.size(); ++t)
			{
				if (collision.sources[collision.source[t]].rfind("terrain_", 0) == 0)
				{
					continue;
				}
				const vec3& a = collision.vertices[collision.indices[t * 3]];
				const vec3& b = collision.vertices[collision.indices[t * 3 + 1]];
				const vec3& c = collision.vertices[collision.indices[t * 3 + 2]];
				if (std::abs(normalize(cross(b - a, c - a)).z) < 0.7)
				{
					continue;
				}
				const vec3 lo = vmin(a, vmin(b, c)), hi = vmax(a, vmax(b, c));
				if (hi.x < play.x0 || lo.x > play.x1 || hi.y < play.y0 || lo.y > play.y1)
				{
					continue;
				}
				const double ground = terrain.height((lo.x + hi.x) * 0.5, (lo.y + hi.y) * 0.5);
				if (hi.z < ground - 8 || lo.z > ground + 300)
				{
					continue;
				}
				const int x0 = std::max(0, static_cast<int>((lo.x - play.x0) / k_occupancy_cell)),
				          x1 = std::min(ow - 1, static_cast<int>((hi.x - play.x0) / k_occupancy_cell));
				const int y0 = std::max(0, static_cast<int>((lo.y - play.y0) / k_occupancy_cell)),
				          y1 = std::min(oh - 1, static_cast<int>((hi.y - play.y0) / k_occupancy_cell));
				for (int y = y0; y <= y1; ++y)
				{
					std::fill(covered.begin() + static_cast<size_t>(y) * ow + x0,
					          covered.begin() + static_cast<size_t>(y) * ow + x1 + 1, uint8_t{1});
				}
			}

			std::vector<uint8_t> colour;
			int cw = 0, ch = 0;
			const bool has_colour = cw::terrain_capture::load_colour(terrain.finest(), colour, cw, ch);

			double total_weight = 0;
			for (const auto& [name, stat] : models)
			{
				total_weight += stat.count;
			}
			int placed = 0;
			const int gw = static_cast<int>((play.x1 - play.x0) / options.grass_cell);
			const int gh = static_cast<int>((play.y1 - play.y0) / options.grass_cell);
			for (int iy = 0; iy < gh; ++iy)
			{
				for (int ix = 0; ix < gw; ++ix)
				{
					const uint64_t h =
					    mix((static_cast<uint64_t>(iy) << 32) ^ static_cast<uint64_t>(ix) ^ 0x6772617373ull);
					if (unit(h, 0) >= options.grass_keep)
					{
						continue;
					}
					const double x = play.x0 + (ix + unit(h, 1)) * options.grass_cell;
					const double y = play.y0 + (iy + unit(h, 2)) * options.grass_cell;
					const int ox = static_cast<int>((x - play.x0) / k_occupancy_cell),
					          oy = static_cast<int>((y - play.y0) / k_occupancy_cell);
					if (ox < 0 || oy < 0 || ox >= ow || oy >= oh || covered[static_cast<size_t>(oy) * ow + ox])
					{
						continue;
					}
					if (has_colour)
					{
						const int px =
						    std::clamp(static_cast<int>((x - play.x0) / (play.x1 - play.x0) * cw), 0, cw - 1);
						const int py =
						    std::clamp(static_cast<int>((y - play.y0) / (play.y1 - play.y0) * ch), 0, ch - 1);
						const uint8_t* bgr = &colour[(static_cast<size_t>(py) * cw + px) * 3];
						const int lum = (bgr[0] + bgr[1] + bgr[2]) / 3;
						const int sat = std::max({bgr[0], bgr[1], bgr[2]}) - std::min({bgr[0], bgr[1], bgr[2]});
						if (lum < 85 && sat < 28)
						{
							continue;
						}
					}
					double pick = unit(h, 3) * total_weight;
					auto chosen = models.begin();
					for (auto it = models.begin(); it != models.end(); ++it)
					{
						chosen = it;
						pick -= it->second.count;
						if (pick < 0)
						{
							break;
						}
					}
					const auto& stat = chosen->second;
					const double scale = stat.scale_min + unit(h, 4) * (stat.scale_max - stat.scale_min);
					const double yaw = unit(h, 5) * 360.0;
					const uint64_t h2 = mix(h);
					const vec3 angles{(unit(h2, 0) - 0.5) * 12.0, yaw, (unit(h2, 1) - 0.5) * 12.0};
					instance.add_model_instance(chosen->first,
					                            entity_transform({x, y, terrain.height(x, y) - 6.0}, angles, scale),
					                            "procedural_grass");
					++placed;
				}
			}
			return placed;
		}

		ground_mesh build_ground(const std::vector<vec3>& samples, double cell)
		{
			ground_mesh out;
			if (samples.size() < 16)
			{
				return out;
			}
			vec3 lo{1e30, 1e30, 0}, hi{-1e30, -1e30, 0};
			for (const auto& s : samples)
			{
				lo = vmin(lo, s);
				hi = vmax(hi, s);
			}
			cell = std::max(cell, std::max(hi.x - lo.x, hi.y - lo.y) / 400.0);
			lo = lo - vec3{cell * 2, cell * 2, 0};
			hi = hi + vec3{cell * 2, cell * 2, 0};
			const int w = std::min(1024, static_cast<int>((hi.x - lo.x) / cell) + 1);
			const int h = std::min(1024, static_cast<int>((hi.y - lo.y) / cell) + 1);
			std::vector<std::vector<float>> bins(static_cast<size_t>(w) * h);
			for (const auto& s : samples)
			{
				const int x = std::clamp(static_cast<int>((s.x - lo.x) / cell), 0, w - 1);
				const int y = std::clamp(static_cast<int>((s.y - lo.y) / cell), 0, h - 1);
				bins[static_cast<size_t>(y) * w + x].push_back(static_cast<float>(s.z));
			}
			std::vector<double> height(bins.size(), 0.0);
			std::vector<char> known(bins.size(), 0);
			for (size_t i = 0; i < bins.size(); ++i)
			{
				auto& b = bins[i];
				if (b.empty())
				{
					continue;
				}
				std::nth_element(b.begin(), b.begin() + b.size() / 2, b.end());
				height[i] = b[b.size() / 2];
				known[i] = 1;
			}
			for (int pass = 0; pass < w + h; ++pass)
			{
				bool changed = false;
				auto next = known;
				for (int y = 0; y < h; ++y)
				{
					for (int x = 0; x < w; ++x)
					{
						const size_t i = static_cast<size_t>(y) * w + x;
						if (known[i])
						{
							continue;
						}
						double sum = 0;
						int n = 0;
						for (int dy = -1; dy <= 1; ++dy)
						{
							for (int dx = -1; dx <= 1; ++dx)
							{
								const int nx = x + dx, ny = y + dy;
								if (nx < 0 || ny < 0 || nx >= w || ny >= h)
								{
									continue;
								}
								const size_t j = static_cast<size_t>(ny) * w + nx;
								if (known[j])
								{
									sum += height[j];
									++n;
								}
							}
						}
						if (n)
						{
							height[i] = sum / n;
							next[i] = 1;
							changed = true;
						}
					}
				}
				known.swap(next);
				if (!changed)
				{
					break;
				}
			}
			for (int pass = 0; pass < 3; ++pass)
			{
				auto smoothed = height;
				for (int y = 1; y + 1 < h; ++y)
				{
					for (int x = 1; x + 1 < w; ++x)
					{
						double sum = 0;
						for (int dy = -1; dy <= 1; ++dy)
						{
							for (int dx = -1; dx <= 1; ++dx)
							{
								sum += height[static_cast<size_t>(y + dy) * w + (x + dx)];
							}
						}
						smoothed[static_cast<size_t>(y) * w + x] = sum / 9.0;
					}
				}
				height.swap(smoothed);
			}

			constexpr double k_sink = 1.0;
			for (int y = 0; y < h; ++y)
			{
				for (int x = 0; x < w; ++x)
				{
					const vec3 p{lo.x + x * cell, lo.y + y * cell, height[static_cast<size_t>(y) * w + x] - k_sink};
					out.positions.push_back(p);
					out.uvs.push_back({p.x / 256.0, p.y / 256.0});
				}
			}
			out.normals.resize(out.positions.size());
			for (int y = 0; y < h; ++y)
			{
				for (int x = 0; x < w; ++x)
				{
					const auto at = [&](int ix, int iy)
					{
						return out
						    .positions[static_cast<size_t>(std::clamp(iy, 0, h - 1)) * w + std::clamp(ix, 0, w - 1)];
					};
					out.normals[static_cast<size_t>(y) * w + x] =
					    normalize(cross(at(x + 1, y) - at(x - 1, y), at(x, y + 1) - at(x, y - 1)));
				}
			}
			for (int y = 0; y + 1 < h; ++y)
			{
				for (int x = 0; x + 1 < w; ++x)
				{
					const uint32_t a = y * w + x, b = a + 1, c = a + w, d = c + 1;
					out.indices.insert(out.indices.end(), {a, b, d, a, d, c});
				}
			}
			return out;
		}

		void finish(scene& out, const std::vector<std::string>& extra_warnings)
		{
			const auto missing = out.assets->missing_models();
			std::set<std::string> unique;
			for (const auto& m : out.models)
			{
				unique.insert(m.model);
			}
			out.counts.unique_models = static_cast<int>(unique.size() - std::min(unique.size(), missing.size()));
			for (const auto& name : missing)
			{
				out.warnings.push_back(std::format("model {} is not in the source (not exported?)", name));
			}
			out.warnings.insert(out.warnings.end(), extra_warnings.begin(), extra_warnings.end());
		}

		void apply_cw_shading(cod4::material& m, const cw::shading& s,
		                      const std::function<std::string(std::string_view)>& image)
		{
			m.hidden = s.blend == cw::shading::blend_kind::normal_only;
			if (s.has_tint)
			{
				m.tinted = true;
				std::copy(s.tint, s.tint + 3, m.tint);
				m.tint_from_colour_alpha = s.tint_from_colour_alpha;
				m.tint_map = s.tint_from_colour_alpha ? std::string{} : image("tintMask");
			}
			m.vertex_colour = s.vertex_rgb;
			m.vertex_alpha = s.vertex_alpha;
			if (s.alpha_test)
			{
				m.blend = cod4::blend_mode::alpha_test;
			}
			else if (s.blend == cw::shading::blend_kind::alpha)
			{
				m.blend = cod4::blend_mode::blend;
			}
			else if (s.blend == cw::shading::blend_kind::opaque)
			{
				m.blend = cod4::blend_mode::opaque;
			}
			if (s.alpha == cw::shading::alpha_kind::alpha_map)
			{
				m.alpha_map = image("alphaMap");
			}
			m.alpha_scalar = s.alpha_scalar;
			if (s.reveal)
			{
				m.reveal_map = image("revealMap");
				m.reveal_ramp = s.reveal_ramp;
				m.reveal_soft_edge = s.reveal_soft_edge;
				m.reveal_invert = s.reveal_invert;
			}
		}

		std::function<std::string(std::string_view)> cast_images(const std::filesystem::path& folder,
		                                                         const std::string& material)
		{
			std::unordered_map<std::string, std::string> found;
			std::ifstream info(folder / "_mat_info" / (material + ".txt"));
			for (std::string line; std::getline(info, line);)
			{
				while (!line.empty() && (line.back() == '\r' || line.back() == ' '))
				{
					line.pop_back();
				}
				const auto comma = line.find(',');
				if (comma == std::string::npos || comma == 0 || line.find(',', comma + 1) != std::string::npos)
				{
					continue;
				}
				const auto png = folder / "_images" / material / (line.substr(comma + 1) + ".png");
				std::error_code error;
				if (std::filesystem::is_regular_file(png, error))
				{
					found.emplace(line.substr(0, comma), "png:" + png.lexically_normal().string());
				}
			}
			return [found = std::move(found)](std::string_view member)
			{
				const auto it = found.find(std::string(member));
				return it == found.end() ? std::string{} : it->second;
			};
		}
	}

	bool is_capture(const std::filesystem::path& folder)
	{
		std::error_code error;
		return std::filesystem::is_directory(folder / "black_ops_cw" / "placements", error);
	}

	bool build_capture(const std::filesystem::path& capture, const build_options& options, scene& out,
	                   std::string& out_error)
	{
		out = scene{};
		out.name = capture.filename().string();
		out.map_file = capture;
		out.assets = std::make_shared<cod4::raw_assets>(capture);
		out.assets->set_cast_root(capture / "assets" / "models");

		const auto run = latest_run(capture);
		if (run.empty())
		{
			out_error = "no placements run in black_ops_cw/placements";
			return false;
		}
		builder instance(capture, options, out);
		std::vector<std::string> warnings;
		int deferred = 0;
		std::vector<vec3> ground_samples;

		struct grass_stat
		{
			int count = 0;
			double scale_min = 1e9, scale_max = 0;
		};

		std::map<std::string, grass_stat> grass_models;

		auto shading = std::make_shared<cw::shading_table>();
		auto tints = std::make_shared<cw::tint_table>();
		if (const auto file = cw::shading_table::find(capture); !file.empty())
		{
			std::string shading_error;
			if (shading->load(file, shading_error))
			{
				log::info("capture {}: shading for {} materials", out.name, shading->size());
			}
			else
			{
				warnings.push_back(std::format("material shading table not usable: {}", shading_error));
			}
		}
		if (shading->size() == 0)
		{
			if (const auto file = cw::tint_table::find(capture); !file.empty())
			{
				std::string tint_error;
				if (!tints->load(file, tint_error))
				{
					warnings.push_back(std::format("material tints not usable: {}", tint_error));
				}
			}
			else
			{
				warnings.push_back("no material capture (tools/cw_capture): painted surfaces stay grey");
			}
		}
		out.assets->set_material_hook(
		    [shading, tints](cod4::material& entry, const std::filesystem::path& folder)
		    {
			    const auto image = cast_images(folder, entry.name);
			    entry.gloss_map = image("glossMap");
			    entry.ao_map = image("aoMap");
			    if (entry.normal_map.empty())
			    {
				    entry.normal_map = image("normalMap");
			    }
			    if (const auto* s = shading->find_by_name(entry.name))
			    {
				    apply_cw_shading(entry, *s, image);
				    if (entry.blend == cod4::blend_mode::blend && entry.color_map.empty() && !entry.tinted)
				    {
					    entry.alpha_scalar = std::min(entry.alpha_scalar, 0.25f);
				    }
			    }
			    else if (const auto* rgb = tints->find_by_name(entry.name))
			    {
				    entry.tinted = true;
				    std::copy(rgb->begin(), rgb->end(), entry.tint);
				    entry.tint_map = image("tintMask");
			    }
		    });

		cw::collision_models real_collision;
		bool has_real_collision = false;
		if (const auto collision_file = cw::collision_models::find(capture); !collision_file.empty())
		{
			std::string collision_error;
			has_real_collision = real_collision.load(collision_file, collision_error);
			if (has_real_collision)
			{
				instance.use_real_collision();
				instance.set_spline_collision([&real_collision](const std::string& name)
				                              { return blocks(real_collision.find_model(name)); });
			}
			else
			{
				warnings.push_back(std::format("model collision not usable: {}", collision_error));
			}
		}

		constexpr double k_grass_radius = 48.0, k_clutter_radius = 24.0;
		std::unordered_map<std::string, model_kind> kinds;
		const auto classify = [&](const std::string& name)
		{
			const auto [it, added] = kinds.try_emplace(name, model_kind::structure);
			if (!added)
			{
				return it->second;
			}
			const auto loaded = out.assets->load_model(name);
			if (!loaded)
			{
				return it->second;
			}
			size_t triangles = 0, cut_out = 0;
			for (const auto& mesh : loaded->meshes)
			{
				const size_t n = mesh.indices.size() / 3;
				triangles += n;
				if (!mesh.material.empty() &&
				    out.assets->load_material(mesh.material).blend == cod4::blend_mode::alpha_test)
				{
					cut_out += n;
				}
			}
			const bool collides = has_real_collision && blocks(real_collision.find_model(name));
			if (triangles && cut_out * 2 >= triangles && !collides)
			{
				it->second = loaded->radius < k_grass_radius ? model_kind::grass : model_kind::foliage;
			}
			else if (has_real_collision && !collides && loaded->radius < k_clutter_radius)
			{
				it->second = model_kind::clutter;
			}
			if (it->second != model_kind::structure)
			{
				out.model_kinds[name] = it->second;
			}
			return it->second;
		};

		if (const auto world_folder = cw::world_capture::find(capture); !world_folder.empty())
		{
			cw::world_capture world;
			std::string world_error;
			if (!world.load(world_folder, world_error))
			{
				warnings.push_back(std::format("world capture not usable: {}", world_error));
			}
			else
			{
				out.assets->add_image_root(world_folder);
				std::set<std::string> registered;
				int surfaces = 0;
				for (const auto& surface : world.surfaces())
				{
					const auto* m = world.material(surface.material);
					const uint64_t hash = m ? m->name_hash : surface.material;
					const std::string name = std::format("world_{:x}{}", hash, surface.decal ? "_decal" : "");
					if (registered.insert(name).second)
					{
						cod4::material mat;
						mat.name = name;
						mat.found = true;
						mat.techset = "world";
						mat.blend = surface.decal ? cod4::blend_mode::blend : cod4::blend_mode::opaque;
						if (m && !m->colour.empty())
						{
							mat.color_map = "png:" + m->colour.lexically_normal().string();
						}
						if (m && !m->normal.empty())
						{
							mat.normal_map = "png:" + m->normal.lexically_normal().string();
						}
						const auto image = [m](std::string_view member) -> std::string
						{
							const std::filesystem::path* path = !m                      ? nullptr
							                                    : member == "tintMask"  ? &m->tint_mask
							                                    : member == "alphaMap"  ? &m->alpha_mask
							                                    : member == "revealMap" ? &m->reveal_mask
							                                    : member == "glossMap"  ? &m->gloss
							                                    : member == "aoMap"     ? &m->ao
							                                                            : nullptr;
							return path && !path->empty() ? "png:" + path->lexically_normal().string() : std::string{};
						};
						mat.gloss_map = image("glossMap");
						mat.ao_map = image("aoMap");
						if (const auto* s = shading->find_by_hash(hash))
						{
							apply_cw_shading(mat, *s, image);
						}
						else if (const auto* rgb = tints->find_by_hash(hash))
						{
							mat.tinted = true;
							std::copy(rgb->begin(), rgb->end(), mat.tint);
							mat.tint_map = image("tintMask");
						}
						else if (!image("alphaMap").empty())
						{
							mat.alpha_map = image("alphaMap");
						}
						out.assets->register_material(mat);
					}
					instance.add_world_surface(name, world, surface, !surface.decal);
					++surfaces;
				}
				log::info("capture {}: {} world surfaces, {} materials", out.name, surfaces, registered.size());
			}
		}
		else
		{
			warnings.push_back("no world capture (tools/cw_capture): building shells baked into the map are missing");
		}

		struct placement_list
		{
			std::string storage;
			rapidjson::Document doc;
			const char* rel = nullptr;
		};

		std::vector<std::unique_ptr<placement_list>> lists;
		for (const char* rel :
		     {"models/static.json", "models/non_static.json", "models/spline.json", "models/vehicles.json"})
		{
			auto list = std::make_unique<placement_list>();
			list->rel = rel;
			if (!load_json(run / rel, list->storage, list->doc) || !list->doc.IsArray())
			{
				if (std::string(rel) == "models/static.json")
				{
					out_error = std::format("cannot read {}", (run / rel).string());
					return false;
				}
				continue;
			}
			lists.push_back(std::move(list));
		}
		{
			std::set<std::string> unique_names;
			for (const auto& list : lists)
			{
				for (const auto& item : list->doc.GetArray())
				{
					if (item.IsObject() && item.HasMember("Name") && item["Name"].IsString())
					{
						unique_names.insert(item["Name"].GetString());
					}
				}
			}
			prefetch_models(*out.assets, std::vector<std::string>(unique_names.begin(), unique_names.end()));
		}
		for (auto& list : lists)
		{
			const char* rel = list->rel;
			if (std::string(rel) == "models/spline.json")
			{
				continue;
			}
			auto& doc = list->doc;
			for (const auto& item : doc.GetArray())
			{
				if (!item.IsObject() || !item.HasMember("Name") || !item["Name"].IsString())
				{
					continue;
				}
				if (item.HasMember("RequiresSplineDeformation") && item["RequiresSplineDeformation"].IsTrue())
				{
					++deferred;
					continue;
				}
				const auto quaternion = item.FindMember("RotationQuaternion");
				const double scale = json_number(item.HasMember("ModelScale") ? item["ModelScale"] : item, "X", 1.0);
				const vec3 position = json_xyz(item, "Position");
				transform world;
				if (quaternion != item.MemberEnd() && quaternion->value.IsObject())
				{
					world = quaternion_transform(quaternion->value, position, scale);
				}
				else
				{
					const vec3 degrees = json_xyz(item, "RotationDegrees");
					world = entity_transform(position, {degrees.y, degrees.z, degrees.x}, scale);
				}
				const std::string name = item["Name"].GetString();
				const auto kind = classify(name);
				if (kind == model_kind::foliage || kind == model_kind::grass)
				{
					ground_samples.push_back(position);
				}
				if (kind == model_kind::grass)
				{
					auto& stat = grass_models[name];
					stat.count += 1;
					stat.scale_min = std::min(stat.scale_min, scale);
					stat.scale_max = std::max(stat.scale_max, scale);
				}
				instance.add_model_instance(name, world, rel);
			}
		}
		{
			std::string storage;
			rapidjson::Document doc;
			if (load_json(run / "models" / "spline.json", storage, doc) && doc.IsArray() && !doc.Empty())
			{
				cw::spline_deform controls;
				std::string spline_error;
				const auto controls_file = cw::spline_deform::find(capture);
				if (controls_file.empty())
				{
					warnings.push_back(std::format(
					    "{} spline-deformed placements (roads, cables) skipped: capture the spline controls "
					    "(rawfile cw_pool_01B_gfx_map_headers --cw-splines) into <capture>/splines",
					    doc.Size()));
				}
				else if (!controls.load(controls_file, spline_error))
				{
					warnings.push_back(
					    std::format("{} spline-deformed placements skipped: {}", doc.Size(), spline_error));
				}
				else
				{
					int bent = 0, failed = 0;
					for (const auto& item : doc.GetArray())
					{
						const auto index = item.IsObject() ? item.FindMember("SplineInstanceIndex") : item.MemberEnd();
						if (!item.IsObject() || !item.HasMember("Name") || !item["Name"].IsString() ||
						    index == item.MemberEnd() || !index->value.IsUint())
						{
							++failed;
							continue;
						}
						if (!controls.has(index->value.GetUint()) ||
						    !instance.add_spline_instance(item["Name"].GetString(), controls, index->value.GetUint()))
						{
							++failed;
							continue;
						}
						++bent;
					}
					log::info("capture {}: {} spline-deformed models bent along {} control instances", out.name, bent,
					          controls.instance_count());
					if (failed)
					{
						warnings.push_back(std::format(
						    "{} of {} spline-deformed placements could not be bent (missing model or controls)", failed,
						    doc.Size()));
					}
				}
			}
		}
		if (deferred)
		{
			warnings.push_back(
			    std::format("{} spline-deformed placements without a spline index were skipped", deferred));
		}
		if (instance.collision_budget_hit())
		{
			warnings.push_back(
			    std::format("collision stand-in capped at {} triangles", options.max_mesh_collision_triangles));
		}
		if (!has_real_collision)
		{
			warnings.push_back("collision is a stand-in built from large models' render meshes; run "
			                   "tools/cw_capture/export_collision.py for the game's own");
		}

		std::error_code error;
		for (const auto& entry : std::filesystem::directory_iterator(run / "entities" / "entitylist", error))
		{
			const auto file = entry.path().filename().string();
			if (file.rfind("class_mp_", 0) != 0 || entry.path().extension() != ".json")
			{
				continue;
			}
			std::string storage;
			rapidjson::Document doc;
			if (!load_json(entry.path(), storage, doc) || !doc.IsArray())
			{
				continue;
			}
			for (const auto& item : doc.GetArray())
			{
				if (!item.IsObject() || !item.HasMember("ClassName") || !item["ClassName"].IsString())
				{
					continue;
				}
				marker m;
				m.classname = item["ClassName"].GetString();
				m.origin = json_xyz(item, "Position");
				const vec3 angles = json_xyz(item, "SourceAngles");
				m.angles = {angles.x, angles.y, angles.z};
				out.bounds_min = vmin(out.bounds_min, m.origin);
				out.bounds_max = vmax(out.bounds_max, m.origin);
				out.markers.push_back(std::move(m));
			}
		}

		if (has_real_collision)
		{
			vec3 lo{1e30, 1e30, 0}, hi{-1e30, -1e30, 0};
			for (const auto& m : out.markers)
			{
				if (m.classname.find("spawn") != std::string::npos)
				{
					lo = vmin(lo, m.origin);
					hi = vmax(hi, m.origin);
				}
			}
			constexpr double k_play_margin = 3000.0;
			const bool bounded = lo.x <= hi.x;
			int placed = 0;
			std::unordered_map<std::string, uint32_t> sources;
			for (const auto& model : out.models)
			{
				const vec3 p = model.placement.apply({});
				if (bounded && (p.x < lo.x - k_play_margin || p.x > hi.x + k_play_margin ||
				                p.y < lo.y - k_play_margin || p.y > hi.y + k_play_margin))
				{
					continue;
				}
				if (const auto* collision = real_collision.find_model(model.model))
				{
					auto [it, inserted] = sources.emplace(model.model, 0);
					if (inserted)
					{
						it->second = instance.source_id("model:" + model.model);
					}
					instance.add_flagged_collision(model.placement, *collision, it->second);
					++placed;
				}
			}
			log::info("capture {}: game collision for {} placements ({} models with collision)", out.name, placed,
			          real_collision.size());
		}

		bool has_terrain = false;
		if (const auto terrain_folder = cw::terrain_capture::find(capture); !terrain_folder.empty())
		{
			cw::terrain_capture terrain;
			std::string terrain_error;
			if (!terrain.load(terrain_folder, terrain_error))
			{
				warnings.push_back(
				    std::format("terrain capture not usable ({}); ground generated instead", terrain_error));
			}
			else
			{
				const auto cache = capture / "terrain_source" / "xd_map_tool";
				out.assets->add_image_root(cache);
				const auto colour_material = [&](const std::string& name, const cw::terrain_mapping& mapping)
				{
					cod4::material mat;
					mat.name = name;
					mat.found = true;
					mat.techset = "terrain";
					std::string colour_error;
					const auto png = cache / (mapping.colour_dds.stem().string() + ".png");
					if (!mapping.colour_dds.empty() &&
					    cw::terrain_capture::colour_to_png(mapping.colour_dds, png, colour_error))
					{
						mat.color_map = "png:" + png.lexically_normal().string();
					}
					else
					{
						mat.color_map = out.assets->find_ground_texture();
						warnings.push_back(
						    std::format("terrain colour for {} not captured{}; a tiling ground texture is used", name,
						                colour_error.empty() ? "" : " (" + colour_error + ")"));
					}
					out.assets->register_material(mat);
				};
				const auto& fine = terrain.finest();
				const auto& whole = terrain.whole();
				colour_material("terrain_near", fine);
				colour_material("terrain_far", whole);
				const rect play{fine.origin_x, fine.origin_y, fine.max_x(), fine.max_y()};
				const rect map{whole.origin_x, whole.origin_y, whole.max_x(), whole.max_y()};
				constexpr double k_ring = 2048.0, k_far_step = 256.0;
				const rect ring{play.x0 - k_ring, play.y0 - k_ring, play.x1 + k_ring, play.y1 + k_ring};
				const rect far{ring.x0 - std::ceil((ring.x0 - map.x0) / k_far_step) * k_far_step,
				               ring.y0 - std::ceil((ring.y0 - map.y0) / k_far_step) * k_far_step,
				               ring.x1 + std::ceil((map.x1 - ring.x1) / k_far_step) * k_far_step,
				               ring.y1 + std::ceil((map.y1 - ring.y1) / k_far_step) * k_far_step};
				for (const auto& [name, grid] :
				     {std::pair{"terrain_near", terrain_grid(terrain, play, fine.cell, play, nullptr)},
				      std::pair{"terrain_far", terrain_grid(terrain, ring, fine.cell, map, &play)},
				      std::pair{"terrain_far", terrain_grid(terrain, far, k_far_step, map, &ring)}})
				{
					instance.add_surface(name, grid.positions, grid.normals, grid.uvs, grid.indices);
				}
				if (options.generate_grass && !grass_models.empty())
				{
					const int tufts = scatter_grass(instance, out, terrain, play, grass_models, options);
					log::info("capture {}: {} procedural grass tufts", out.name, tufts);
				}
				has_terrain = true;
				log::info("capture {}: terrain from {} ({} mappings, play space {} cells of {} in)", out.name,
				          terrain_folder.string(), terrain.mappings().size(), fine.cells_w, fine.cell);
			}
		}

		if (options.generate_ground && !has_terrain)
		{
			for (const auto& m : out.markers)
			{
				if (m.classname.find("spawn") != std::string::npos)
				{
					ground_samples.push_back(m.origin);
				}
			}
			const auto ground = build_ground(ground_samples, options.ground_cell);
			if (!ground.positions.empty())
			{
				cod4::material mat;
				mat.name = "generated_ground";
				mat.found = true;
				mat.techset = "generated";
				mat.color_map = out.assets->find_ground_texture();
				out.assets->register_material(mat);
				instance.add_surface(mat.name, ground.positions, ground.normals, ground.uvs, ground.indices);
				warnings.push_back(std::format(
				    "ground generated from {} foliage/spawn height samples (the terrain itself was not exported)",
				    ground_samples.size()));
			}
		}

		finish(out, warnings);
		log::info("capture {}: {} model placements ({} unique, {} missing), {} markers, {} collision tris", out.name,
		          out.counts.models, out.counts.unique_models, out.counts.models_missing, out.markers.size(),
		          out.counts.collision_triangles);
		for (const auto& warning : out.warnings)
		{
			log::warn("{}", warning);
		}
		return true;
	}
}
