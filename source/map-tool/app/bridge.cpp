#include "app/bridge.hpp"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <sstream>

#include <shlobj.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include "app/capture_service.hpp"
#include "app/project_service.hpp"
#include "core/json.hpp"
#include "core/log.hpp"
#include "core/settings.hpp"
#include "export/xd_space.hpp"
#include "export/xdcol_writer.hpp"
#include "scene/scene.hpp"

namespace map_tool::app::bridge
{
	namespace
	{
		HWND owner_window = nullptr;

		std::filesystem::path exe_directory();

		std::mutex scene_mutex;
		std::shared_ptr<const scene::scene> loaded_scene;
		std::string loading_map;

		std::shared_ptr<const scene::scene> current_scene()
		{
			std::lock_guard lock(scene_mutex);
			return loaded_scene;
		}

		result ok_json(std::string body) { return {200, "application/json; charset=utf-8", std::move(body)}; }
		result fail(const int status, const std::string_view message) { return {status, "application/json; charset=utf-8", json::error(message)}; }
		result bytes(std::string body) { return {200, "application/octet-stream", std::move(body)}; }

		std::string single_field(const std::string_view name, const std::string_view value)
		{
			rapidjson::StringBuffer buffer;
			json::writer w(buffer);
			w.StartObject();
			json::field(w, name, value);
			w.EndObject();
			return buffer.GetString();
		}

		std::string query_value(const std::string& query, const std::string_view name)
		{
			size_t pos = 0;
			while (pos < query.size())
			{
				const auto amp = query.find('&', pos);
				const auto part = query.substr(pos, amp == std::string::npos ? std::string::npos : amp - pos);
				const auto eq = part.find('=');
				if (eq != std::string::npos && part.substr(0, eq) == name)
				{
					return part.substr(eq + 1);
				}
				if (amp == std::string::npos)
				{
					break;
				}
				pos = amp + 1;
			}
			return {};
		}

		bool is_hex_uid(const std::string& text)
		{
			return text.size() == 32 && std::all_of(text.begin(), text.end(), [](const char c) { return std::isxdigit(static_cast<unsigned char>(c)) != 0; });
		}

		std::string read_file(const std::filesystem::path& file)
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

		void write_stats(json::writer& w, const scene::scene& s)
		{
			const auto& c = s.counts;
			json::key(w, "stats");
			w.StartObject();
			json::field(w, "entities", c.entities);
			json::field(w, "brushes", c.brushes);
			json::field(w, "faces", c.faces);
			json::field(w, "patches", c.patches);
			json::field(w, "prefabs", c.prefabs);
			json::field(w, "prefabsMissing", c.prefabs_missing);
			json::field(w, "models", c.models);
			json::field(w, "uniqueModels", c.unique_models);
			json::field(w, "modelsMissing", c.models_missing);
			json::field(w, "markers", static_cast<int>(s.markers.size()));
			json::field(w, "materials", static_cast<int>(s.batches.size()));
			json::field(w, "renderTriangles", c.render_triangles);
			json::field(w, "collisionTriangles", c.collision_triangles);
			w.EndObject();
		}

		result state()
		{
			const auto& paths = settings::get();
			const auto s = current_scene();
			rapidjson::StringBuffer buffer;
			json::writer w(buffer);
			w.StartObject();
			json::field(w, "pack", paths.pack_root.string());
			json::field(w, "gatekept", paths.gatekept_root.string());
			json::field(w, "lastMap", paths.last_map);
			json::key(w, "maps");
			w.StartArray();
			if (!paths.pack_root.empty())
			{
				for (const auto& name : scene::list_maps(paths.pack_root))
				{
					json::string(w, name);
				}
			}
			w.EndArray();
			{
				std::lock_guard lock(scene_mutex);
				json::field(w, "loading", loading_map);
			}
			json::field(w, "projectFile", project_service::file_name());
			json::field(w, "projectDirty", project_service::dirty());
			if (s)
			{
				json::key(w, "scene");
				w.StartObject();
				json::field(w, "name", s->name);
				write_stats(w, *s);
				json::key(w, "modelKinds");
				w.StartObject();
				for (const auto& [model, kind] : s->model_kinds)
				{
					json::field(w, model, std::string_view(kind == scene::model_kind::grass ? "grass" : kind == scene::model_kind::foliage ? "foliage" : "clutter"));
				}
				w.EndObject();
				json::key(w, "warnings");
				w.StartArray();
				for (const auto& warning : s->warnings)
				{
					json::string(w, warning);
				}
				w.EndArray();
				w.EndObject();
			}
			w.EndObject();
			return ok_json(buffer.GetString());
		}

		result pick_folder()
		{
			const HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
			std::string chosen;
			{
				Microsoft::WRL::ComPtr<IFileOpenDialog> dialog;
				if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog))))
				{
					DWORD options = 0;
					dialog->GetOptions(&options);
					dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
					dialog->SetTitle(L"Choose a CoD map source pack (the folder with map_source and raw)");
					if (SUCCEEDED(dialog->Show(owner_window)))
					{
						Microsoft::WRL::ComPtr<IShellItem> item;
						PWSTR raw = nullptr;
						if (SUCCEEDED(dialog->GetResult(&item)) && SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &raw)) && raw)
						{
							chosen = std::filesystem::path(raw).string();
							CoTaskMemFree(raw);
						}
					}
				}
			}
			if (SUCCEEDED(init))
			{
				CoUninitialize();
			}
			if (chosen.empty())
			{
				return ok_json(R"({"cancelled":true})");
			}
			return ok_json(single_field("path", chosen));
		}

		result set_pack(const std::string& body)
		{
			rapidjson::Document doc;
			doc.Parse(body.c_str());
			const auto path = json::get_string(doc, "path");
			if (path.empty())
			{
				return fail(400, "path is required");
			}
			std::error_code error;
			const bool cod4_pack = std::filesystem::exists(std::filesystem::path(path) / "map_source", error);
			const bool captures = !cod4_pack && !scene::list_maps(path).empty();
			if (!cod4_pack && !captures)
			{
				return fail(400, "that folder is neither a CoD4 map source pack (map_source + raw) nor a folder of Greyhound captures (each map folder holding black_ops_cw/placements)");
			}
			settings::get().pack_root = path;
			settings::save();
			log::info("pack: {}", path);
			return state();
		}

		result load_map(const std::string& body)
		{
			rapidjson::Document doc;
			doc.Parse(body.c_str());
			const auto map = json::get_string(doc, "map");
			const auto pack = settings::get().pack_root;
			if (map.empty() || pack.empty())
			{
				return fail(400, "choose a pack and a map first");
			}
			{
				std::lock_guard lock(scene_mutex);
				if (!loading_map.empty())
				{
					return fail(409, "a map is already loading");
				}
				loading_map = map;
			}

			auto built = std::make_shared<scene::scene>();
			std::string error;
			scene::build_options options;
			options.patch_subdivisions = std::clamp(static_cast<int>(json::get_double(doc, "subdivisions", 8)), 2, 16);
			const bool ok = scene::build(pack, map, options, *built, error);
			{
				std::lock_guard lock(scene_mutex);
				loading_map.clear();
				if (ok)
				{
					loaded_scene = built;
				}
			}
			if (!ok)
			{
				log::error("load {}: {}", map, error);
				return fail(422, error);
			}
			settings::get().last_map = map;
			settings::save();
			project_service::open_for_scene(built, exe_directory());
			return state();
		}

		void put_u32(std::string& out, const uint32_t v) { out.append(reinterpret_cast<const char*>(&v), 4); }
		void put_f32(std::string& out, const float v) { out.append(reinterpret_cast<const char*>(&v), 4); }

		result scene_mesh()
		{
			const auto s = current_scene();
			if (!s)
			{
				return fail(404, "no map loaded");
			}
			std::string out;
			out.append("XMTS", 4);
			put_u32(out, 2);
			put_u32(out, static_cast<uint32_t>(s->batches.size()));
			const xd_space::placement place;
			for (const auto& [name, batch] : s->batches)
			{
				put_u32(out, static_cast<uint32_t>(name.size()));
				out.append(name);
				while (out.size() % 4)
				{
					out.push_back('\0');
				}
				const auto vertex_count = static_cast<uint32_t>(batch.positions.size() / 3);
				put_u32(out, vertex_count);
				put_u32(out, static_cast<uint32_t>(batch.indices.size()));
				for (uint32_t i = 0; i < vertex_count; ++i)
				{
					const vec3 p = xd_space::to_xd({batch.positions[i * 3], batch.positions[i * 3 + 1], batch.positions[i * 3 + 2]}, place);
					put_f32(out, static_cast<float>(p.x));
					put_f32(out, static_cast<float>(p.y));
					put_f32(out, static_cast<float>(p.z));
				}
				for (uint32_t i = 0; i < vertex_count; ++i)
				{
					const vec3 n = xd_space::direction_to_xd({batch.normals[i * 3], batch.normals[i * 3 + 1], batch.normals[i * 3 + 2]});
					put_f32(out, static_cast<float>(n.x));
					put_f32(out, static_cast<float>(n.y));
					put_f32(out, static_cast<float>(n.z));
				}
				out.append(reinterpret_cast<const char*>(batch.uvs.data()), batch.uvs.size() * sizeof(float));
				out.append(reinterpret_cast<const char*>(batch.colors.data()), batch.colors.size());
				while (out.size() % 4)
				{
					out.push_back('\0');
				}
				out.append(reinterpret_cast<const char*>(batch.indices.data()), batch.indices.size() * sizeof(uint32_t));
			}
			return bytes(std::move(out));
		}

		void put_string(std::string& out, const std::string& text)
		{
			put_u32(out, static_cast<uint32_t>(text.size()));
			out.append(text);
			while (out.size() % 4)
			{
				out.push_back('\0');
			}
		}

		void write_model_meshes(std::string& out, const cod4::model& model)
		{
			const double k = xd_space::k_inch_to_metre;
			put_u32(out, static_cast<uint32_t>(model.meshes.size()));
			for (const auto& mesh : model.meshes)
			{
				put_string(out, mesh.material);
				const auto vertex_count = static_cast<uint32_t>(mesh.positions.size() / 3);
				put_u32(out, vertex_count);
				put_u32(out, static_cast<uint32_t>(mesh.indices.size()));
				for (uint32_t i = 0; i < vertex_count; ++i)
				{
					put_f32(out, static_cast<float>(mesh.positions[i * 3] * k));
					put_f32(out, static_cast<float>(mesh.positions[i * 3 + 2] * k));
					put_f32(out, static_cast<float>(-mesh.positions[i * 3 + 1] * k));
				}
				for (uint32_t i = 0; i < vertex_count; ++i)
				{
					put_f32(out, mesh.normals[i * 3]);
					put_f32(out, mesh.normals[i * 3 + 2]);
					put_f32(out, -mesh.normals[i * 3 + 1]);
				}
				out.append(reinterpret_cast<const char*>(mesh.uvs.data()), mesh.uvs.size() * sizeof(float));
				out.append(reinterpret_cast<const char*>(mesh.colors.data()), mesh.colors.size());
				while (out.size() % 4)
				{
					out.push_back('\0');
				}
				out.append(reinterpret_cast<const char*>(mesh.indices.data()), mesh.indices.size() * sizeof(uint32_t));
			}
		}

		result scene_model(const std::string& query)
		{
			const auto s = current_scene();
			if (!s || !s->assets)
			{
				return fail(404, "no map loaded");
			}
			const auto name = query_value(query, "name");
			const auto loaded = s->assets->load_model(name);
			if (!loaded)
			{
				return fail(404, "no such model");
			}
			std::string out;
			out.append("XMTM", 4);
			put_u32(out, 1);
			put_u32(out, 1);
			put_string(out, name);
			write_model_meshes(out, *loaded);
			put_u32(out, 0);
			return bytes(std::move(out));
		}

		result models_library()
		{
			const auto s = current_scene();
			if (!s || !s->assets)
			{
				return fail(404, "no map loaded");
			}
			std::map<std::string, int> uses;
			for (const auto& instance : s->models)
			{
				++uses[instance.model];
			}
			rapidjson::StringBuffer buffer;
			json::writer w(buffer);
			w.StartObject();
			json::key(w, "models");
			w.StartArray();
			for (const auto& name : s->assets->list_models())
			{
				w.StartObject();
				json::field(w, "name", name);
				const auto it = uses.find(name);
				json::field(w, "uses", it == uses.end() ? 0 : it->second);
				w.EndObject();
			}
			w.EndArray();
			w.EndObject();
			return ok_json(buffer.GetString());
		}

		result scene_models()
		{
			const auto s = current_scene();
			if (!s || !s->assets)
			{
				return fail(404, "no map loaded");
			}
			std::map<std::string, std::vector<const scene::model_instance*>> by_model;
			for (const auto& instance : s->models)
			{
				by_model[instance.model].push_back(&instance);
			}

			std::string out;
			out.append("XMTM", 4);
			put_u32(out, 1);
			const size_t count_at = out.size();
			put_u32(out, 0);
			uint32_t written = 0;
			const double k = xd_space::k_inch_to_metre;
			for (const auto& [name, instances] : by_model)
			{
				const auto loaded = s->assets->load_model(name);
				if (!loaded || loaded->meshes.empty())
				{
					continue;
				}
				++written;
				put_string(out, name);
				write_model_meshes(out, *loaded);
				put_u32(out, static_cast<uint32_t>(instances.size()));
				constexpr int src[3] = {0, 2, 1};
				constexpr double sign[3] = {1, 1, -1};
				for (const auto* instance : instances)
				{
					const auto& m = instance->placement.m;
					for (int r = 0; r < 3; ++r)
					{
						for (int c = 0; c < 3; ++c)
						{
							put_f32(out, static_cast<float>(sign[r] * sign[c] * m[src[r]][src[c]]));
						}
						put_f32(out, static_cast<float>(sign[r] * m[src[r]][3] * k));
					}
				}
			}
			std::memcpy(out.data() + count_at, &written, 4);
			return bytes(std::move(out));
		}

		const char* blend_name(const cod4::blend_mode mode)
		{
			switch (mode)
			{
			case cod4::blend_mode::alpha_test:
				return "alphaTest";
			case cod4::blend_mode::blend:
				return "blend";
			case cod4::blend_mode::multiply:
				return "multiply";
			case cod4::blend_mode::add:
				return "add";
			default:
				return "opaque";
			}
		}

		result scene_materials()
		{
			const auto s = current_scene();
			if (!s || !s->assets)
			{
				return fail(404, "no map loaded");
			}
			std::set<std::string> names(s->sky_materials.begin(), s->sky_materials.end());
			for (const auto& [name, batch] : s->batches)
			{
				names.insert(name);
			}
			for (const auto& instance : s->models)
			{
				if (const auto loaded = s->assets->load_model(instance.model))
				{
					for (const auto& mesh : loaded->meshes)
					{
						names.insert(mesh.material);
					}
				}
			}
			rapidjson::StringBuffer buffer;
			json::writer w(buffer);
			w.StartObject();
			for (const auto& name : names)
			{
				const auto& m = s->assets->load_material(name);
				json::key(w, name);
				w.StartObject();
				json::field(w, "found", m.found);
				json::field(w, "techset", m.techset);
				json::field(w, "blend", std::string_view(blend_name(m.blend)));
				json::field(w, "sortKey", static_cast<int>(m.sort_key));
				json::field(w, "colorMap", m.color_map);
				json::field(w, "normalMap", m.normal_map);
				json::field(w, "hasImage", !m.color_map.empty() && !s->assets->image_path(m.color_map).empty());
				json::field(w, "sky", std::find(s->sky_materials.begin(), s->sky_materials.end(), name) != s->sky_materials.end());
				if (!m.normal_map.empty() && !s->assets->image_path(m.normal_map).empty())
				{
					json::field(w, "normalImage", m.normal_map);
				}
				if (!m.gloss_map.empty() && !s->assets->image_path(m.gloss_map).empty())
				{
					json::field(w, "glossMap", m.gloss_map);
				}
				if (!m.ao_map.empty() && !s->assets->image_path(m.ao_map).empty())
				{
					json::field(w, "aoMap", m.ao_map);
				}
				if (m.vertex_colour)
				{
					json::field(w, "vertexColour", true);
				}
				if (m.vertex_alpha)
				{
					json::field(w, "vertexAlpha", true);
				}
				if (m.tint_from_colour_alpha)
				{
					json::field(w, "tintFromAlpha", true);
				}
				if (m.alpha_scalar != 1.0f)
				{
					json::field(w, "alphaScalar", static_cast<double>(m.alpha_scalar));
				}
				if (m.hidden)
				{
					json::field(w, "hidden", true);
				}
				if (!m.reveal_map.empty() && !s->assets->image_path(m.reveal_map).empty())
				{
					json::field(w, "revealMap", m.reveal_map);
					w.Key("reveal");
					w.StartArray();
					w.Double(m.reveal_ramp);
					w.Double(m.reveal_soft_edge);
					w.Bool(m.reveal_invert);
					w.EndArray();
				}
				if (!m.alpha_map.empty() && !s->assets->image_path(m.alpha_map).empty())
				{
					json::field(w, "alphaMap", m.alpha_map);
				}
				if (m.tinted)
				{
					w.Key("tint");
					w.StartArray();
					for (const float c : m.tint)
					{
						w.Double(c);
					}
					w.EndArray();
					json::field(w, "tintMap", !m.tint_map.empty() && !s->assets->image_path(m.tint_map).empty() ? m.tint_map : std::string{});
				}
				w.EndObject();
			}
			std::string sky_image;
			for (const auto& name : s->sky_materials)
			{
				const auto& m = s->assets->load_material(name);
				if (!m.color_map.empty() && !s->assets->image_path(m.color_map).empty())
				{
					sky_image = m.color_map;
					break;
				}
			}
			if (sky_image.empty() && !s->sky_materials.empty())
			{
				sky_image = s->assets->find_cubemap();
			}
			json::field(w, "$sky", sky_image);
			w.EndObject();
			return ok_json(buffer.GetString());
		}

		result scene_image(const std::string& query)
		{
			const auto s = current_scene();
			if (!s || !s->assets)
			{
				return fail(404, "no map loaded");
			}
			std::string stem;
			const auto raw = query_value(query, "name");
			for (size_t i = 0; i < raw.size(); ++i)
			{
				if (raw[i] == '%' && i + 2 < raw.size())
				{
					stem.push_back(static_cast<char>(std::stoi(raw.substr(i + 1, 2), nullptr, 16)));
					i += 2;
				}
				else
				{
					stem.push_back(raw[i] == '+' ? ' ' : raw[i]);
				}
			}
			const auto file = s->assets->image_path(stem);
			if (file.empty())
			{
				return fail(404, "no such image");
			}
			auto data = read_file(file);
			if (data.empty())
			{
				return fail(404, "empty image");
			}
			return bytes(std::move(data));
		}

		result scene_markers()
		{
			const auto s = current_scene();
			if (!s)
			{
				return fail(404, "no map loaded");
			}
			const xd_space::placement place;
			rapidjson::StringBuffer buffer;
			json::writer w(buffer);
			w.StartObject();
			json::key(w, "markers");
			w.StartArray();
			for (const auto& m : s->markers)
			{
				const vec3 p = xd_space::to_xd(m.origin, place);
				w.StartObject();
				json::field(w, "classname", m.classname);
				json::key(w, "p");
				w.StartArray();
				w.Double(p.x);
				w.Double(p.y);
				w.Double(p.z);
				w.EndArray();
				json::field(w, "yaw", m.angles.y);
				w.EndObject();
			}
			w.EndArray();
			json::key(w, "models");
			w.StartArray();
			for (const auto& model : s->models)
			{
				const vec3 p = xd_space::to_xd({model.placement.m[0][3], model.placement.m[1][3], model.placement.m[2][3]}, place);
				w.StartObject();
				json::field(w, "model", model.model);
				json::key(w, "p");
				w.StartArray();
				w.Double(p.x);
				w.Double(p.y);
				w.Double(p.z);
				w.EndArray();
				w.EndObject();
			}
			w.EndArray();
			w.EndObject();
			return ok_json(buffer.GetString());
		}

		std::array<uint8_t, 16> placeholder_uid(const std::string& uid_hex)
		{
			std::array<uint8_t, 16> uid{};
			if (!xdcol::parse_uid(uid_hex, uid))
			{
				uid.fill(0);
			}
			return uid;
		}

		bool read_xdcol_summary(const std::filesystem::path& file, float bounds[6], uint32_t& triangles)
		{
			std::ifstream stream(file, std::ios::binary);
			char header[56]{};
			if (!stream.read(header, sizeof(header)) || std::memcmp(header, "XDCL", 4) != 0)
			{
				return false;
			}
			std::memcpy(bounds, header + 24, 24);
			std::memcpy(&triangles, header + 52, 4);
			return true;
		}

		result world_maps()
		{
			std::set<std::string> uids;
			std::error_code error;
			for (const auto& item : std::filesystem::directory_iterator(settings::collision_dir(), error))
			{
				if (item.path().extension() == ".xdcol" && is_hex_uid(item.path().stem().string()))
				{
					uids.insert(item.path().stem().string());
				}
			}
			for (const auto& item : std::filesystem::directory_iterator(settings::scene_dir(), error))
			{
				if (item.is_directory() && is_hex_uid(item.path().filename().string()))
				{
					uids.insert(item.path().filename().string());
				}
			}

			rapidjson::StringBuffer buffer;
			json::writer w(buffer);
			w.StartObject();
			json::key(w, "maps");
			w.StartArray();
			for (const auto& uid : uids)
			{
				float bounds[6]{};
				uint32_t triangles = 0;
				const bool collision = read_xdcol_summary(settings::collision_dir() / (uid + ".xdcol"), bounds, triangles);
				w.StartObject();
				json::field(w, "uid", uid);
				json::field(w, "name", uid);
				json::field(w, "collision", collision);
				json::field(w, "atlas", std::filesystem::exists(settings::atlas_dir() / (uid + ".webp"), error));
				json::key(w, "bounds");
				w.StartArray();
				for (const float b : bounds)
				{
					w.Double(b);
				}
				w.EndArray();
				json::field(w, "triangles", static_cast<int>(triangles));
				json::field(w, "spawns", 0);
				json::field(w, "routes", 0);
				json::field(w, "volumes", 0);
				w.EndObject();
			}
			w.EndArray();
			w.EndObject();
			return ok_json(buffer.GetString());
		}

		result world_overlays(const std::string& uid)
		{
			return ok_json(R"({"uid":")" + uid +
			    R"(","spawns":[],"routes":[],"volumes":[],"graph":{"nodes":0,"edges":0,"routes":0,"special":0,"steep":0,"outside":0,"edited":0,"removed":0,"unresolved":0}})");
		}

		result world_collision(const std::string& uid)
		{
			auto data = read_file(settings::collision_dir() / (uid + ".xdcol"));
			if (data.empty())
			{
				return fail(404, "no collision for that map");
			}
			return bytes(std::move(data));
		}

		std::filesystem::path exe_directory()
		{
			wchar_t buffer[MAX_PATH]{};
			const DWORD length = GetModuleFileNameW(nullptr, buffer, MAX_PATH);
			return std::filesystem::path(std::wstring(buffer, length)).parent_path();
		}
	}

	void init(const HWND owner) { owner_window = owner; }

	bool is_async(const std::string& method, const std::string& path)
	{
		if (capture_service::handles(method, path))
		{
			return path != "/api/tool/capture/status";
		}
		if (project_service::handles(method, path))
		{
			return project_service::is_async(method, path);
		}
		return(method == "POST" && (path == "/api/tool/pick-folder" || path == "/api/tool/load")) ||
		    path == "/api/admin/world/collision" || path == "/api/tool/scene/mesh" || path == "/api/tool/scene/collision" ||
		    path == "/api/tool/scene/models" || path == "/api/tool/scene/materials" || path == "/api/tool/image" ||
		    path == "/api/tool/model";
	}

	result handle(const std::string& method, const std::string& path, const std::string& query, const std::string& body)
	{
		if (project_service::handles(method, path))
		{
			return project_service::handle(current_scene(), method, path, body, exe_directory());
		}
		if (capture_service::handles(method, path))
		{
			return capture_service::handle(method, path, body);
		}
		if (path == "/api/tool/state" && method == "GET")
		{
			return state();
		}
		if (path == "/api/tool/pick-folder" && method == "POST")
		{
			return pick_folder();
		}
		if (path == "/api/tool/pack" && method == "POST")
		{
			return set_pack(body);
		}
		if (path == "/api/tool/load" && method == "POST")
		{
			return load_map(body);
		}
		if (path == "/api/tool/scene/mesh" && method == "GET")
		{
			return scene_mesh();
		}
		if (path == "/api/tool/scene/markers" && method == "GET")
		{
			return scene_markers();
		}
		if (path == "/api/tool/scene/models" && method == "GET")
		{
			return scene_models();
		}
		if (path == "/api/tool/model" && method == "GET")
		{
			return scene_model(query);
		}
		if (path == "/api/tool/models/library" && method == "GET")
		{
			return models_library();
		}
		if (path == "/api/tool/scene/materials" && method == "GET")
		{
			return scene_materials();
		}
		if (path == "/api/tool/image" && method == "GET")
		{
			return scene_image(query);
		}

		if (path == "/api/admin/world/maps" && method == "GET")
		{
			return world_maps();
		}
		const auto map = query_value(query, "map");
		if (path.rfind("/api/admin/world/", 0) == 0 && !is_hex_uid(map))
		{
			return fail(400, "map must be a 32-digit hex UID");
		}
		if (path == "/api/admin/world/overlays" && method == "GET")
		{
			return world_overlays(map);
		}
		if (path == "/api/admin/world/collision" && method == "GET")
		{
			return world_collision(map);
		}
		if ((path == "/api/admin/world/collision/edits" || path == "/api/admin/world/routes/edits") && method == "GET")
		{
			return bytes({});
		}
		return fail(404, path + " is not available in the map tool");
	}

	std::shared_ptr<const scene::scene> scene_snapshot()
	{
		return current_scene();
	}

	std::string logs_since_json(const uint64_t after, uint64_t& out_last)
	{
		const auto entries = log::since(after, out_last);
		rapidjson::StringBuffer buffer;
		json::writer w(buffer);
		w.StartArray();
		for (const auto& entry : entries)
		{
			w.StartObject();
			json::key(w, "seq");
			w.Uint64(entry.seq);
			json::field(w, "level", log::name(entry.severity));
			json::field(w, "text", entry.text);
			w.EndObject();
		}
		w.EndArray();
		return buffer.GetString();
	}
}
