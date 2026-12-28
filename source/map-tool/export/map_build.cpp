#include "export/map_build.hpp"

#include <array>
#include <chrono>
#include <cmath>
#include <unordered_map>
#include <cstring>
#include <format>
#include <fstream>
#include <string_view>

#include "core/sha256.hpp"
#include "zombies/authoring.hpp"

namespace map_tool::build
{
	namespace
	{
		constexpr const char* k_default_base_world = "71D852A85FB2F6030004321A380434F7";
		constexpr uint32_t k_package_version = 1;
		constexpr size_t k_header_size = 80;
		constexpr size_t k_table_entry_size = 64;

		const rapidjson::Value* member(const rapidjson::Value& object, const char* name)
		{
			if (!object.IsObject())
			{
				return nullptr;
			}
			const auto it = object.FindMember(name);
			return it == object.MemberEnd() ? nullptr : &it->value;
		}

		double number(const rapidjson::Value& object, const char* name, const double fallback)
		{
			const auto* v = member(object, name);
			return v && v->IsNumber() ? v->GetDouble() : fallback;
		}

		std::string text(const rapidjson::Value& object, const char* name, const std::string& fallback = {})
		{
			const auto* v = member(object, name);
			return v && v->IsString() ? std::string(v->GetString(), v->GetStringLength()) : fallback;
		}

		vec3 vector3(const rapidjson::Value& object, const char* name, const vec3 fallback = {})
		{
			const auto* v = member(object, name);
			if (!v || !v->IsArray() || v->Size() < 3 || !(*v)[0].IsNumber() || !(*v)[1].IsNumber() || !(*v)[2].IsNumber())
			{
				return fallback;
			}
			return {(*v)[0].GetDouble(), (*v)[1].GetDouble(), (*v)[2].GetDouble()};
		}

		const rapidjson::Value& array(const rapidjson::Value& object, const char* name)
		{
			static const rapidjson::Value empty(rapidjson::kArrayType);
			const auto* v = member(object, name);
			return v && v->IsArray() ? *v : empty;
		}

		void add_box(xdcol::world_mesh& mesh, const vec3& centre, const vec3& size, const double yaw_deg, const uint8_t flags)
		{
			const vec3 h = size * 0.5;
			vec3 corners[8];
			for (int i = 0; i < 8; ++i)
			{
				const vec3 local{(i & 1) ? h.x : -h.x, (i & 2) ? h.y : -h.y, (i & 4) ? h.z : -h.z};
				corners[i] = xd_space::rotate_yaw(local, yaw_deg) + centre;
			}
			static constexpr int faces[6][4] = {{0, 2, 3, 1}, {4, 5, 7, 6}, {0, 1, 5, 4}, {2, 6, 7, 3}, {0, 4, 6, 2}, {1, 3, 7, 5}};
			for (const auto& f : faces)
			{
				const auto base = static_cast<uint32_t>(mesh.vertices.size());
				for (const int corner : f)
				{
					mesh.vertices.push_back(corners[corner]);
				}
				mesh.indices.insert(mesh.indices.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
				mesh.flags.push_back(flags);
				mesh.flags.push_back(flags);
			}
		}

		uint8_t override_flags(const std::string& mode, const uint8_t original)
		{
			if (mode == "none")
			{
				return 0;
			}
			if (mode == "players")
			{
				return 2;
			}
			if (mode == "bullets")
			{
				return 1;
			}
			if (mode == "both")
			{
				return 3;
			}
			return original;
		}

		struct writer
		{
			std::vector<uint8_t> bytes;
			void u8(const uint8_t v) { bytes.push_back(v); }
			void u32(const uint32_t v) { raw(&v, 4); }
			void u64(const uint64_t v) { raw(&v, 8); }
			void f32(const double v)
			{
				const auto f = static_cast<float>(v);
				raw(&f, 4);
			}
			void vec(const vec3& v)
			{
				f32(v.x);
				f32(v.y);
				f32(v.z);
			}
			void str(const std::string& s)
			{
				u32(static_cast<uint32_t>(s.size()));
				raw(s.data(), s.size());
			}
			void raw(const void* data, const size_t size)
			{
				const auto* p = static_cast<const uint8_t*>(data);
				bytes.insert(bytes.end(), p, p + size);
			}
		};

		uint32_t fourcc(const char* kind) { return static_cast<uint32_t>(kind[0]) | (kind[1] << 8) | (kind[2] << 16) | (static_cast<uint32_t>(kind[3]) << 24); }
	}

	xd_space::placement placement_of(const rapidjson::Value& project)
	{
		xd_space::placement place;
		if (const auto* import = member(project, "import"))
		{
			place.offset = vector3(*import, "offset");
			place.yaw_deg = number(*import, "yaw", 0.0);
			place.scale = xd_space::k_inch_to_metre * number(*import, "scale", 1.0);
		}
		return place;
	}

	vec3 local_to_world(const vec3& local, const rapidjson::Value& project)
	{
		const auto place = placement_of(project);
		return xd_space::rotate_yaw(local * (place.scale / xd_space::k_inch_to_metre), place.yaw_deg) + place.offset;
	}

	xdcol::world_mesh world_collision(const scene::scene& scene, const rapidjson::Value& project, const bool world_space)
	{
		auto mesh = xdcol::to_world(scene.collision, world_space ? placement_of(project) : xd_space::placement{});

		if (const auto* materials = member(project, "materials"); materials && materials->IsObject() && !scene.collision.sources.empty())
		{
			std::vector<std::string> mode_of(scene.collision.sources.size());
			bool any = false;
			for (size_t i = 0; i < scene.collision.sources.size(); ++i)
			{
				if (const auto* entry = member(*materials, scene.collision.sources[i].c_str()))
				{
					mode_of[i] = text(*entry, "collision");
					any = any || (!mode_of[i].empty() && mode_of[i] != "default");
				}
			}
			if (any)
			{
				for (size_t t = 0; t < mesh.flags.size() && t < scene.collision.source.size(); ++t)
				{
					const auto& mode = mode_of[scene.collision.source[t]];
					if (!mode.empty())
					{
						mesh.flags[t] = override_flags(mode, mesh.flags[t]);
					}
				}
			}
		}

		const size_t first_blocker_vertex = mesh.vertices.size();
		for (const auto& blocker : array(project, "blockers").GetArray())
		{
			const auto flags = static_cast<uint8_t>(static_cast<int>(number(blocker, "flags", 3)) & 7);
			if (flags)
			{
				add_box(mesh, vector3(blocker, "p"), vector3(blocker, "size", {1, 1, 1}), number(blocker, "yaw", 0), flags);
			}
		}
		if (world_space)
		{
			for (size_t i = first_blocker_vertex; i < mesh.vertices.size(); ++i)
			{
				mesh.vertices[i] = local_to_world(mesh.vertices[i], project);
			}
		}
		return mesh;
	}

	geometry::bvh world_bvh(const xdcol::world_mesh& mesh)
	{
		geometry::bvh tree;
		tree.build(mesh.vertices, mesh.indices, mesh.flags);
		return tree;
	}

	void play_bounds(const rapidjson::Value& project, const xdcol::world_mesh& mesh, const double margin, vec3& lo, vec3& hi)
	{
		lo = {1e30, 1e30, 1e30};
		hi = {-1e30, -1e30, -1e30};
		const auto& spawns = array(project, "spawns");
		for (const auto& spawn : spawns.GetArray())
		{
			const vec3 p = vector3(spawn, "p");
			lo = vmin(lo, p);
			hi = vmax(hi, p);
		}
		if (spawns.Empty())
		{
			for (const auto& v : mesh.vertices)
			{
				lo = vmin(lo, v);
				hi = vmax(hi, v);
			}
		}
		if (lo.x > hi.x)
		{
			lo = hi = {};
		}
		lo = lo - vec3{margin, margin, margin};
		hi = hi + vec3{margin, margin, margin};
	}

	nav::waypoint_graph generate_waypoints(const geometry::bvh& world, const rapidjson::Value& project, const xdcol::world_mesh& mesh,
	                                       const double cell)
	{
		nav::waypoint_options options;
		options.cell = cell;
		play_bounds(project, mesh, 12.0, options.bounds_min, options.bounds_max);
		options.bounds_max.y += 15.0;
		options.bounds_min.y -= 15.0;
		return nav::generate(world, options);
	}

	std::vector<issue> validate(const scene::scene& scene, const rapidjson::Value& project, const geometry::bvh& world)
	{
		std::vector<issue> out;
		const auto add = [&](const issue::severity level, const char* page, std::string message) { out.push_back({level, page, std::move(message)}); };

		const auto& spawns = array(project, "spawns");
		int alpha = 0, bravo = 0, any = 0, floating = 0, buried = 0;
		for (const auto& spawn : spawns.GetArray())
		{
			const int team = static_cast<int>(number(spawn, "team", 0));
			(team == 1 ? alpha : team == 2 ? bravo : any)++;
			const vec3 p = vector3(spawn, "p");
			if (!world.empty())
			{
				if (!world.cast(p + vec3{0, 0.5, 0}, {0, -1, 0}, 3.0, 2))
				{
					++floating;
				}
				else if (world.cast(p + vec3{0, 0.1, 0}, {0, 1, 0}, 1.7, 2))
				{
					++buried;
				}
			}
		}
		if (spawns.Empty())
		{
			add(issue::severity::error, "gameplay", "No spawns. Add spawns (or re-import the CoD map's mp_* spawns) on the Gameplay page.");
		}
		else
		{
			if (alpha + any < 4 || bravo + any < 4)
			{
				add(issue::severity::warning, "gameplay",
				    std::format("Team spawns are thin: {} Alpha, {} Bravo, {} either-team. Aim for at least 6 per team.", alpha, bravo, any));
			}
			if (floating)
			{
				add(issue::severity::error, "gameplay", std::format("{} spawn(s) have no floor within 3 m below them.", floating));
			}
			if (buried)
			{
				add(issue::severity::warning, "gameplay", std::format("{} spawn(s) have less than 1.7 m of headroom (inside geometry?).", buried));
			}
		}

		const auto* waypoints = member(project, "waypoints");
		if (!waypoints || array(*waypoints, "nodes").Empty())
		{
			add(issue::severity::warning, "waypoints", "No bot waypoints: bots will stand still. Generate them on the Waypoints page.");
		}
		if (array(project, "objectives").Empty())
		{
			add(issue::severity::info, "gameplay", "No objectives placed: only free-for-all and team deathmatch modes will work.");
		}
		bool has_bounds = false;
		for (const auto& volume : array(project, "volumes").GetArray())
		{
			const auto kind = text(volume, "kind");
			has_bounds = has_bounds || kind == "kill" || kind == "oob";
		}
		if (!has_bounds)
		{
			add(issue::severity::warning, "gameplay", "No kill or out-of-bounds volumes: players can leave the map or fall forever.");
		}
		if (world.empty())
		{
			add(issue::severity::error, "collision", "The map has no collision.");
		}
		if (scene.counts.models_missing)
		{
			add(issue::severity::warning, "models",
			    std::format("{} model placement(s) point at models the source pack does not ship.", scene.counts.models_missing));
		}
		int missing_materials = 0;
		if (scene.assets)
		{
			for (const auto& [name, batch] : scene.batches)
			{
				if (!scene.assets->load_material(name).found)
				{
					++missing_materials;
				}
			}
		}
		if (missing_materials)
		{
			add(issue::severity::info, "materials", std::format("{} material(s) are not in the pack and render as flat colours.", missing_materials));
		}
		const auto zombie_content = zombies::compile_project(project);
		for (const auto& diagnostic : zombie_content.diagnostics)
		{
			add(issue::severity::error, "zombies", std::format("{}:{}:{}: {}", diagnostic.location.file, diagnostic.location.line, diagnostic.location.column, diagnostic.message));
		}
		add(issue::severity::info, "build",
		    "Visual geometry is not packaged yet: the mesh and texture writers are still in progress, so a package carries gameplay data only.");
		return out;
	}

	package_result write_package(const std::filesystem::path& file, const scene::scene& scene, const rapidjson::Value& project,
	                             const std::vector<uint8_t>& preview_png)
	{
		package_result result;
		std::array<uint8_t, 16> map_uid{}, world_uid{};
		if (!xdcol::parse_uid(text(project, "uid"), map_uid))
		{
			result.error = "the project has no map UID";
			return result;
		}
		if (!xdcol::parse_uid(text(project, "baseWorld", k_default_base_world), world_uid))
		{
			result.error = "bad base world UID";
			return result;
		}

		struct section
		{
			const char* kind;
			std::vector<uint8_t> bytes;
		};
		std::vector<section> sections;
		const auto zombie_content = zombies::compile_project(project);
		if (!zombie_content.diagnostics.empty())
		{
			const auto& diagnostic = zombie_content.diagnostics.front();
			result.error = std::format("{}:{}:{}: {}", diagnostic.location.file, diagnostic.location.line, diagnostic.location.column, diagnostic.message);
			return result;
		}
		if (zombie_content.enabled)
		{
			sections.push_back({"ZMOD", zombie_content.metadata});
			sections.push_back({"ZSCR", zombie_content.bytecode});
			writer placement;
			placement.u32(1);
			placement.vec(placement_of(project).offset);
			placement.f32(placement_of(project).scale / xd_space::k_inch_to_metre);
			placement.f32(placement_of(project).yaw_deg);
			sections.push_back({"ZPLC", std::move(placement.bytes)});
		}

		const auto collision = world_collision(scene, project, true);
		const double import_yaw = placement_of(project).yaw_deg + 90.0;
		const auto place = [&](const rapidjson::Value& item) { return local_to_world(vector3(item, "p"), project); };
		vec3 lo{1e30, 1e30, 1e30}, hi{-1e30, -1e30, -1e30};
		for (const auto& v : collision.vertices)
		{
			lo = vmin(lo, v);
			hi = vmax(hi, v);
		}
		if (lo.x > hi.x)
		{
			lo = hi = {};
		}

		{
			writer w;
			w.str(text(project, "name", scene.name));
			w.str(text(project, "author"));
			w.str(scene.name);
			w.str("xd_map_tool 0.1");
			w.u64(static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count()));
			w.vec(lo);
			w.vec(hi);
			uint32_t modes = 0;
			for (const auto& spawn : array(project, "spawns").GetArray())
			{
				modes |= static_cast<uint32_t>(number(spawn, "modes", 0));
			}
			w.u32(modes);
			sections.push_back({"META", std::move(w.bytes)});
		}
		if (!preview_png.empty())
		{
			sections.push_back({"PRVW", preview_png});
		}
		sections.push_back({"XCOL", xdcol::encode_world(collision, map_uid)});
		{
			writer w;
			const auto& spawns = array(project, "spawns");
			w.u32(spawns.Size());
			for (const auto& spawn : spawns.GetArray())
			{
				w.u8(static_cast<uint8_t>(number(spawn, "team", 0)));
				w.u8(0);
				w.u8(0);
				w.u8(0);
				w.u32(static_cast<uint32_t>(number(spawn, "modes", 0)));
				w.vec(place(spawn));
				w.f32(number(spawn, "yaw", 0) + import_yaw);
			}
			sections.push_back({"SPWN", std::move(w.bytes)});
		}
		{
			writer w;
			const auto& objectives = array(project, "objectives");
			w.u32(objectives.Size());
			for (const auto& objective : objectives.GetArray())
			{
				w.str(text(objective, "kind"));
				w.str(text(objective, "label"));
				w.vec(place(objective));
				w.f32(number(objective, "radius", 4));
			}
			sections.push_back({"OBJS", std::move(w.bytes)});
		}
		{
			writer w;
			const auto& volumes = array(project, "volumes");
			w.u32(volumes.Size());
			for (const auto& volume : volumes.GetArray())
			{
				const auto kind = text(volume, "kind");
				w.u8(kind == "kill" ? 0 : kind == "oob" ? 1 : kind == "water" ? 2 : 255);
				w.u8(0);
				w.u8(0);
				w.u8(0);
				w.vec(place(volume));
				w.vec(vector3(volume, "size", {1, 1, 1}) * (placement_of(project).scale / xd_space::k_inch_to_metre));
				w.f32(number(volume, "yaw", 0) + import_yaw);
			}
			sections.push_back({"VOLS", std::move(w.bytes)});
		}
		if (const auto* waypoints = member(project, "waypoints"))
		{
			writer w;
			const auto& nodes = array(*waypoints, "nodes");
			const auto& links = array(*waypoints, "links");
			w.u32(nodes.Size());
			std::unordered_map<int64_t, uint32_t> index_of;
			uint32_t i = 0;
			for (const auto& node : nodes.GetArray())
			{
				index_of[static_cast<int64_t>(number(node, "id", i))] = i++;
				w.vec(place(node));
			}
			writer link_bytes;
			uint32_t link_count = 0;
			for (const auto& link : links.GetArray())
			{
				const auto a = index_of.find(static_cast<int64_t>(number(link, "a", -1)));
				const auto b = index_of.find(static_cast<int64_t>(number(link, "b", -1)));
				if (a == index_of.end() || b == index_of.end())
				{
					continue;
				}
				link_bytes.u32(a->second);
				link_bytes.u32(b->second);
				link_bytes.u32(static_cast<uint32_t>(number(link, "kind", 0)));
				++link_count;
			}
			w.u32(link_count);
			w.raw(link_bytes.bytes.data(), link_bytes.bytes.size());
			sections.push_back({"WAYP", std::move(w.bytes)});
		}
		if (const auto* lighting = member(project, "lighting"))
		{
			writer w;
			w.str(text(*lighting, "preset", "default"));
			for (const char* field : {"hour", "sunAzimuth", "sunElevation", "sunIntensity"})
			{
				w.f32(number(*lighting, field, 0));
			}
			w.vec(vector3(*lighting, "sunColor", {1, 1, 1}));
			w.f32(number(*lighting, "ambient", 1));
			w.f32(number(*lighting, "fogDensity", 0));
			w.vec(vector3(*lighting, "fogColor", {0.75, 0.78, 0.8}));
			w.f32(number(*lighting, "exposure", 1));
			sections.push_back({"LITE", std::move(w.bytes)});
		}

		std::vector<uint8_t> out(k_header_size + sections.size() * k_table_entry_size, 0);
		std::vector<std::array<uint64_t, 2>> placed;
		for (const auto& s : sections)
		{
			while (out.size() % 16)
			{
				out.push_back(0);
			}
			placed.push_back({out.size(), s.bytes.size()});
			out.insert(out.end(), s.bytes.begin(), s.bytes.end());
		}
		const size_t data_start = k_header_size + sections.size() * k_table_entry_size;
		const auto content = sha256(std::span<const uint8_t>(out.data() + data_start, out.size() - data_start));

		auto put_at = [&](size_t offset, const void* data, const size_t size) { std::memcpy(out.data() + offset, data, size); };
		put_at(0, "XDMP", 4);
		const uint32_t version = k_package_version, flags = 0, count = static_cast<uint32_t>(sections.size());
		put_at(4, &version, 4);
		put_at(8, &flags, 4);
		put_at(12, &count, 4);
		put_at(16, map_uid.data(), 16);
		put_at(32, world_uid.data(), 16);
		put_at(48, content.data(), 32);
		for (size_t i = 0; i < sections.size(); ++i)
		{
			const size_t at = k_header_size + i * k_table_entry_size;
			const uint32_t kind = fourcc(sections[i].kind), codec = 0;
			const uint64_t offset = placed[i][0], size = placed[i][1];
			const auto digest = sha256(sections[i].bytes);
			put_at(at, &kind, 4);
			put_at(at + 4, &codec, 4);
			put_at(at + 8, &offset, 8);
			put_at(at + 16, &size, 8);
			put_at(at + 24, &size, 8);
			put_at(at + 32, digest.data(), 32);
			result.sections.push_back(sections[i].kind);
		}

		std::error_code ignored;
		std::filesystem::create_directories(file.parent_path(), ignored);
		std::ofstream stream(file, std::ios::binary | std::ios::trunc);
		if (!stream)
		{
			result.error = std::format("cannot write {}", file.string());
			return result;
		}
		stream.write(reinterpret_cast<const char*>(out.data()), static_cast<std::streamsize>(out.size()));
		if (!stream.good())
		{
			result.error = std::format("write failed: {}", file.string());
			return result;
		}
		result.ok = true;
		result.file = file;
		result.size = out.size();
		result.sha256_hex = to_hex(sha256(out));
		return result;
	}

	std::vector<package_section> read_package_table(const std::vector<uint8_t>& bytes, bool& content_ok)
	{
		std::vector<package_section> out;
		content_ok = false;
		if (bytes.size() < k_header_size || std::memcmp(bytes.data(), "XDMP", 4) != 0)
		{
			return out;
		}
		uint32_t count = 0;
		std::memcpy(&count, bytes.data() + 12, 4);
		const size_t data_start = k_header_size + static_cast<size_t>(count) * k_table_entry_size;
		if (count > 4096 || data_start > bytes.size())
		{
			return out;
		}
		const auto content = sha256(std::span<const uint8_t>(bytes.data() + data_start, bytes.size() - data_start));
		content_ok = std::memcmp(content.data(), bytes.data() + 48, 32) == 0;
		for (uint32_t i = 0; i < count; ++i)
		{
			const size_t at = k_header_size + i * k_table_entry_size;
			package_section s;
			char kind[5]{};
			std::memcpy(kind, bytes.data() + at, 4);
			s.kind = kind;
			std::memcpy(&s.offset, bytes.data() + at + 8, 8);
			std::memcpy(&s.size, bytes.data() + at + 16, 8);
			if (s.offset + s.size <= bytes.size())
			{
				const auto digest = sha256(std::span<const uint8_t>(bytes.data() + s.offset, s.size));
				s.hash_ok = std::memcmp(digest.data(), bytes.data() + at + 32, 32) == 0;
			}
			out.push_back(s);
		}
		return out;
	}
}
