#include "app/project_service.hpp"

#include <algorithm>
#include <array>
#include <format>
#include <fstream>
#include <mutex>
#include <random>

#include <windows.h>

#include <bcrypt.h>

#include "core/json.hpp"
#include "core/log.hpp"
#include "export/map_build.hpp"
#include "project/project.hpp"
#include "zombies/authoring.hpp"
#include "zscript/round_template.hpp"

namespace map_tool::app::project_service
{
	namespace
	{
		std::mutex mutex;
		rapidjson::Document current;
		bool loaded = false;
		bool is_dirty = false;
		std::filesystem::path file;

		bridge::result ok_json(std::string body) { return {200, "application/json; charset=utf-8", std::move(body)}; }
		bridge::result fail(const int status, const std::string_view message) { return {status, "application/json; charset=utf-8", json::error(message)}; }

		std::string to_string(const rapidjson::Value& value)
		{
			rapidjson::StringBuffer buffer;
			json::writer w(buffer);
			value.Accept(w);
			return buffer.GetString();
		}

		std::string random_uid()
		{
			uint8_t bytes[16]{};
			if (BCryptGenRandom(nullptr, bytes, sizeof(bytes), BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0)
			{
				std::random_device device;
				for (auto& b : bytes)
				{
					b = static_cast<uint8_t>(device());
				}
			}
			static constexpr char k_hex[] = "0123456789ABCDEF";
			std::string out;
			for (const uint8_t b : bytes)
			{
				out.push_back(k_hex[b >> 4]);
				out.push_back(k_hex[b & 15]);
			}
			return out;
		}

		uint32_t modes_for(const std::string& classname)
		{
			if (classname == "mp_spawn_point")
			{
				return 1 | 2;
			}
			if (classname.find("_tdm_") != std::string::npos)
			{
				return 2;
			}
			if (classname.find("_dm_") != std::string::npos)
			{
				return 1;
			}
			if (classname.find("_dom_") != std::string::npos)
			{
				return 4;
			}
			if (classname.find("_ctf_") != std::string::npos)
			{
				return 32;
			}
			if (classname.find("_sab_") != std::string::npos || classname.find("_sd_") != std::string::npos)
			{
				return 64;
			}
			return 2;
		}

		int team_for(const std::string& classname)
		{
			if (classname.find("allies") != std::string::npos || classname.find("attacker") != std::string::npos)
			{
				return 1;
			}
			if (classname.find("axis") != std::string::npos || classname.find("defender") != std::string::npos)
			{
				return 2;
			}
			return 0;
		}

		void seed_from_scene(rapidjson::Document& doc, const scene::scene& s)
		{
			auto& a = doc.GetAllocator();
			doc.AddMember("uid", rapidjson::Value(random_uid().c_str(), a), a);
			doc.AddMember("baseWorld", "71D852A85FB2F6030004321A380434F7", a);
			doc.AddMember("author", "", a);
			auto& spawns = doc["spawns"];
			int id = 1;
			const xd_space::placement local;
			for (const auto& m : s.markers)
			{
				if (m.classname.rfind("mp_", 0) != 0 || m.classname.find("spawn") == std::string::npos)
				{
					continue;
				}
				const vec3 p = xd_space::to_xd(m.origin, local);
				rapidjson::Value spawn(rapidjson::kObjectType);
				spawn.AddMember("id", id++, a);
				spawn.AddMember("team", team_for(m.classname), a);
				spawn.AddMember("modes", modes_for(m.classname), a);
				spawn.AddMember("start", m.classname.find("_start") != std::string::npos, a);
				rapidjson::Value position(rapidjson::kArrayType);
				position.PushBack(p.x, a).PushBack(p.y, a).PushBack(p.z, a);
				spawn.AddMember("p", position, a);
				spawn.AddMember("yaw", m.angles.y, a);
				spawn.AddMember("source", rapidjson::Value(m.classname.c_str(), a), a);
				spawns.PushBack(spawn, a);
			}
		}

		std::filesystem::path project_path(const scene::scene& s, const std::filesystem::path& exe_dir)
		{
			const auto pack = s.map_file.parent_path().parent_path().filename().string();
			return exe_dir / "projects" / (pack + "__" + s.name + ".xdproj");
		}

		std::vector<uint8_t> decode_base64(const std::string& text)
		{
			static const auto table = []
			{
				std::array<int, 256> t{};
				t.fill(-1);
				const char* chars = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
				for (int i = 0; i < 64; ++i)
				{
					t[static_cast<uint8_t>(chars[i])] = i;
				}
				return t;
			}();
			std::vector<uint8_t> out;
			uint32_t buffer = 0;
			int bits = 0;
			for (const char c : text)
			{
				const int v = table[static_cast<uint8_t>(c)];
				if (v < 0)
				{
					continue;
				}
				buffer = (buffer << 6) | static_cast<uint32_t>(v);
				bits += 6;
				if (bits >= 8)
				{
					bits -= 8;
					out.push_back(static_cast<uint8_t>(buffer >> bits));
				}
			}
			return out;
		}

		rapidjson::Document copy_current()
		{
			rapidjson::Document doc;
			doc.CopyFrom(current, doc.GetAllocator());
			return doc;
		}
	}

	void open_for_scene(const std::shared_ptr<const scene::scene>& scene, const std::filesystem::path& exe_dir)
	{

		if (!scene)
		{
			return;
		}
		std::lock_guard lock(mutex);
		file = project_path(*scene, exe_dir);
		std::string error;
		rapidjson::Document doc;
		if (std::filesystem::exists(file) && project::load(file, doc, error))
		{
			log::info("project: opened {}", file.string());
		}
		else
		{
			if (!error.empty())
			{
				log::warn("project: {} - starting a new one", error);
			}
			project::make_default(doc, scene->map_file.parent_path().parent_path().string(), scene->name);
			seed_from_scene(doc, *scene);
			log::info("project: new for {} ({} spawns from the source map)", scene->name, doc["spawns"].Size());
		}
		current.Swap(doc);
		loaded = true;
		is_dirty = false;
	}

	bool handles(const std::string& method, const std::string& path)
	{
		return path == "/api/project" || path == "/api/project/save" || path == "/api/tool/waypoints/generate" ||
		    path == "/api/tool/validate" || path == "/api/tool/zombies/check" || path == "/api/tool/zombies/scripts/check" || path == "/api/tool/zombies/convert-gsc" || path == "/api/tool/snap" || path == "/api/tool/build" ||
		    path == "/api/tool/export/xdcol" || path == "/api/tool/collision/sources" ||
		    (path == "/api/tool/scene/collision" && method == "GET");
	}

	bool is_async(const std::string&, const std::string& path)
	{
		return path == "/api/tool/waypoints/generate" || path == "/api/tool/validate" || path == "/api/tool/zombies/check" || path == "/api/tool/zombies/scripts/check" || path == "/api/tool/zombies/convert-gsc" || path == "/api/tool/snap" ||
		    path == "/api/tool/build" || path == "/api/tool/scene/collision" || path == "/api/tool/export/xdcol";
	}

	bool dirty()
	{
		std::lock_guard lock(mutex);
		return is_dirty;
	}

	std::string file_name()
	{
		std::lock_guard lock(mutex);
		return file.filename().string();
	}

	bridge::result handle(const std::shared_ptr<const scene::scene>& scene, const std::string& method, const std::string& path,
	                      const std::string& body, const std::filesystem::path& exe_dir)
	{
		rapidjson::Document project;
		{
			std::lock_guard lock(mutex);
			if (!loaded)
			{
				return fail(404, "load a map first");
			}
			if (path == "/api/project" && method == "GET")
			{
				return ok_json(to_string(current));
			}
			if (path == "/api/project" && method == "POST")
			{
				rapidjson::Document next;
				next.Parse(body.c_str(), body.size());
				if (next.HasParseError() || !next.IsObject() || !next.HasMember("spawns"))
				{
					return fail(400, "not a project");
				}
				current.Swap(next);
				is_dirty = true;
				return ok_json(R"({"ok":true})");
			}
			if (path == "/api/project/save")
			{
				std::string error;
				if (!project::save(file, current, error))
				{
					return fail(500, error);
				}
				is_dirty = false;
				log::info("project: saved {}", file.string());
				return ok_json(std::format(R"({{"ok":true,"file":"{}"}})", file.filename().string()));
			}
			project = copy_current();
		}

		if (path == "/api/tool/zombies/convert-gsc" || path == "/api/tool/zombies/scripts/check")
		{
			if (method != "POST")
			{
				return fail(400, "use POST for script checks and conversion");
			}
			zscript::compile_result compiled;
			if (path == "/api/tool/zombies/convert-gsc")
			{
				rapidjson::Document request;
				request.Parse(body.c_str(), body.size());
				if (!request.IsObject() || !request.HasMember("name") || !request["name"].IsString() ||
				    !request.HasMember("source") || !request["source"].IsString())
				{
					return fail(400, "provide a source name and GSC source text");
				}
				compiled = zscript::convert_gsc({json::get_string(request, "name"), json::get_string(request, "source")},
				                                zscript::zombie_native_imports());
			}
			else
			{
				compiled = zombies::compile_scripts(project);
			}
			rapidjson::StringBuffer buffer;
			json::writer w(buffer);
			w.StartObject();
			json::field(w, "ok", compiled.diagnostics.empty());
			json::field(w, "source", compiled.converted_source);
			json::key(w, "diagnostics");
			w.StartArray();
			for (const auto& item : compiled.diagnostics)
			{
				w.StartObject();
				json::field(w, "file", item.location.file);
				json::field(w, "line", static_cast<int>(item.location.line));
				json::field(w, "column", static_cast<int>(item.location.column));
				json::field(w, "message", item.message);
				w.EndObject();
			}
			w.EndArray();
			w.EndObject();
			return ok_json(buffer.GetString());
		}

		if (path == "/api/tool/zombies/check")
		{
			const auto content = zombies::compile_project(project);
			rapidjson::StringBuffer buffer;
			json::writer w(buffer);
			w.StartObject();
			json::field(w, "template", zscript::zombie_round_template());
			json::field(w, "enabled", content.enabled);
			json::field(w, "ok", content.enabled && content.diagnostics.empty());
			json::key(w, "diagnostics");
			w.StartArray();
			for (const auto& item : content.diagnostics)
			{
				w.StartObject();
				json::field(w, "file", item.location.file);
				json::field(w, "line", static_cast<int>(item.location.line));
				json::field(w, "column", static_cast<int>(item.location.column));
				json::field(w, "message", item.message);
				w.EndObject();
			}
			w.EndArray();
			w.EndObject();
			return ok_json(buffer.GetString());
		}

		if (!scene)
		{
			return fail(404, "no map loaded");
		}

		if (path == "/api/tool/collision/sources")
		{
			const auto& c = scene->collision;
			std::vector<int> count(c.sources.size(), 0);
			std::vector<int> flags(c.sources.size(), -2);
			for (size_t t = 0; t < c.source.size(); ++t)
			{
				const auto s = c.source[t];
				++count[s];
				flags[s] = flags[s] == -2 ? c.flags[t] : (flags[s] == c.flags[t] ? flags[s] : -1);
			}
			std::vector<size_t> order(c.sources.size());
			for (size_t i = 0; i < order.size(); ++i)
			{
				order[i] = i;
			}
			std::sort(order.begin(), order.end(), [&](const size_t a, const size_t b) { return count[a] > count[b]; });
			rapidjson::StringBuffer buffer;
			json::writer w(buffer);
			w.StartObject();
			json::key(w, "sources");
			w.StartArray();
			for (const auto i : order)
			{
				w.StartObject();
				json::field(w, "name", c.sources[i]);
				json::field(w, "triangles", count[i]);
				json::field(w, "flags", flags[i]);
				w.EndObject();
			}
			w.EndArray();
			w.EndObject();
			return ok_json(buffer.GetString());
		}

		if (path == "/api/tool/export/xdcol")
		{
			rapidjson::Document request;
			request.Parse(body.c_str(), body.size());
			const auto uid_hex = json::get_string(request, "uid");
			std::array<uint8_t, 16> uid{};
			if (!xdcol::parse_uid(uid_hex, uid))
			{
				return fail(400, "uid must be 32 hex digits (the XDefiant map UID this collision replaces)");
			}
			const auto out_file = exe_dir / "export" / scene->name / (uid_hex + ".xdcol");
			const auto bytes = xdcol::encode_world(build::world_collision(*scene, project, true), uid);
			std::string error;
			if (!xdcol::write(out_file, bytes, error))
			{
				return fail(500, error);
			}
			log::info("exported {} ({} bytes)", out_file.string(), bytes.size());
			return ok_json(std::format(R"({{"ok":true,"file":"{}"}})", out_file.filename().string()));
		}

		if (path == "/api/tool/scene/collision")
		{
			const auto bytes = xdcol::encode_world(build::world_collision(*scene, project), {});
			return {200, "application/octet-stream", std::string(bytes.begin(), bytes.end())};
		}

		const auto mesh = build::world_collision(*scene, project);
		const auto world = build::world_bvh(mesh);

		if (path == "/api/tool/waypoints/generate")
		{
			rapidjson::Document request;
			request.Parse(body.c_str(), body.size());
			const double cell = std::clamp(json::get_double(request, "cell", 2.0), 0.5, 8.0);
			const auto graph = build::generate_waypoints(world, project, mesh, cell);
			rapidjson::StringBuffer buffer;
			json::writer w(buffer);
			w.StartObject();
			json::key(w, "nodes");
			w.StartArray();
			for (size_t i = 0; i < graph.nodes.size(); ++i)
			{
				w.StartObject();
				json::field(w, "id", static_cast<int>(i + 1));
				json::key(w, "p");
				w.StartArray();
				w.Double(graph.nodes[i].x);
				w.Double(graph.nodes[i].y);
				w.Double(graph.nodes[i].z);
				w.EndArray();
				w.EndObject();
			}
			w.EndArray();
			json::key(w, "links");
			w.StartArray();
			for (const auto& [a, b] : graph.links)
			{
				w.StartObject();
				json::field(w, "a", static_cast<int>(a + 1));
				json::field(w, "b", static_cast<int>(b + 1));
				json::field(w, "kind", 0);
				w.EndObject();
			}
			w.EndArray();
			w.EndObject();
			log::info("waypoints: {} nodes, {} links (cell {:.1f} m)", graph.nodes.size(), graph.links.size(), cell);
			return ok_json(buffer.GetString());
		}

		if (path == "/api/tool/validate")
		{
			const auto issues = build::validate(*scene, project, world);
			rapidjson::StringBuffer buffer;
			json::writer w(buffer);
			w.StartObject();
			json::key(w, "issues");
			w.StartArray();
			for (const auto& item : issues)
			{
				w.StartObject();
				json::field(w, "level", std::string_view(item.level == build::issue::severity::error ? "error"
				                                     : item.level == build::issue::severity::warning ? "warning"
				                                                                                    : "info"));
				json::field(w, "page", item.page);
				json::field(w, "message", item.message);
				w.EndObject();
			}
			w.EndArray();
			w.EndObject();
			return ok_json(buffer.GetString());
		}

		if (path == "/api/tool/snap")
		{
			rapidjson::Document request;
			request.Parse(body.c_str(), body.size());
			rapidjson::StringBuffer buffer;
			json::writer w(buffer);
			w.StartObject();
			json::key(w, "points");
			w.StartArray();
			if (request.IsObject() && request.HasMember("points") && request["points"].IsArray())
			{
				for (const auto& point : request["points"].GetArray())
				{
					if (!point.IsArray() || point.Size() < 3)
					{
						w.Null();
						continue;
					}
					const vec3 p{point[0].GetDouble(), point[1].GetDouble(), point[2].GetDouble()};
					const auto hit = world.cast(p + vec3{0, 1.0, 0}, {0, -1, 0}, 60.0, 2);
					if (!hit)
					{
						w.Null();
						continue;
					}
					w.StartArray();
					w.Double(hit->point.x);
					w.Double(hit->point.y);
					w.Double(hit->point.z);
					w.EndArray();
				}
			}
			w.EndArray();
			w.EndObject();
			return ok_json(buffer.GetString());
		}

		if (path == "/api/tool/build")
		{
			rapidjson::Document request;
			request.Parse(body.c_str(), body.size());
			const auto preview = decode_base64(json::get_string(request, "preview"));
			const auto name = json::get_string(project, "name", scene->name);
			const auto out_file = exe_dir / "export" / (name + ".xdmap");
			const auto result = build::write_package(out_file, *scene, project, preview);
			if (!result.ok)
			{
				return fail(500, result.error);
			}
			std::ifstream stream(out_file, std::ios::binary);
			const std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
			bool content_ok = false;
			const auto table = build::read_package_table(bytes, content_ok);
			rapidjson::StringBuffer buffer;
			json::writer w(buffer);
			w.StartObject();
			json::field(w, "ok", content_ok);
			json::field(w, "file", out_file.string());
			json::field(w, "sha256", result.sha256_hex);
			json::field(w, "size", static_cast<double>(result.size));
			json::field(w, "uid", json::get_string(project, "uid"));
			json::key(w, "sections");
			w.StartArray();
			for (const auto& s : table)
			{
				w.StartObject();
				json::field(w, "kind", s.kind);
				json::field(w, "size", static_cast<double>(s.size));
				json::field(w, "hashOk", s.hash_ok);
				w.EndObject();
			}
			w.EndArray();
			w.EndObject();
			log::info("built {} ({} bytes, sha256 {})", out_file.string(), result.size, result.sha256_hex);
			return ok_json(buffer.GetString());
		}
		return fail(404, path + " is not available");
	}
}
