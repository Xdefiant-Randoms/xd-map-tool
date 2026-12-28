#include "capture/t9/map_data.hpp"

#include <cmath>
#include <format>
#include <fstream>
#include <map>
#include <optional>
#include <set>
#include <unordered_map>

#include <rapidjson/stringbuffer.h>

#include "capture/t9/images.hpp"
#include "core/json.hpp"

namespace map_tool::capture::t9
{
	namespace
	{
		constexpr uint32_t k_districts_size = 0x60, k_district_stride = 136, k_payload_header = 0x130;
		constexpr size_t ds_count = 0x40, ds_table = 0x48, dt_descriptor = 0x68, pd_payload = 0x20;
		constexpr size_t p_start = 0x108, p_count = 0x10C, p_references = 0x110, p_transforms = 0x118;
		constexpr size_t k_placement_stride = 64;
		constexpr uint32_t k_entitylist_size = 0x18, k_entity_stride = 48, k_property_stride = 32;
		enum property_type : uint16_t { p_string = 2, p_vector = 3, p_hash = 4, p_float = 5, p_int = 6 };
		constexpr uint32_t k_clip_map_size = 0x1D8, k_dynamic_stride = 96;
		constexpr size_t cm_dynamic_count = 0x58, cm_dynamic = 0x60, dm_xmodel = 0xC8;
		constexpr uint32_t k_gfx_map_size = 7976;
		constexpr size_t g_spline_instances = 0x448, g_spline_segments = 0x458;
		constexpr uint32_t k_spline_instance = 100, k_spline_segment = 192;
		constexpr uint32_t k_terrain_size = 0x128, k_terrain_root = 472;
		constexpr size_t t_root_count = 0x08, t_roots = 0x10, t_image_count = 0x30, t_images = 0x38, t_bindings = 0x48;
		constexpr size_t r_atlas = 0x168, r_holes = 0x170, r_colour = 0x1C0;

		struct vec3f
		{
			float x = 0, y = 0, z = 0;
		};
		struct quat
		{
			double x = 0, y = 0, z = 0, w = 1;
		};

		double finite(double v) { return std::isfinite(v) ? v : 0.0; }

		void xyz(json::writer& w, const char* name, double x, double y, double z)
		{
			json::key(w, name);
			w.StartObject();
			json::field(w, "X", finite(x));
			json::field(w, "Y", finite(y));
			json::field(w, "Z", finite(z));
			w.EndObject();
		}

		void array(json::writer& w, const char* name, const float* v, int n)
		{
			json::key(w, name);
			w.StartArray();
			for (int i = 0; i < n; ++i)
			{
				w.Double(finite(v[i]));
			}
			w.EndArray();
		}

		void rotation(json::writer& w, const quat& q)
		{
			json::key(w, "RotationQuaternion");
			w.StartObject();
			json::field(w, "W", finite(q.w));
			json::field(w, "X", finite(q.x));
			json::field(w, "Y", finite(q.y));
			json::field(w, "Z", finite(q.z));
			w.EndObject();
		}

		quat multiply(const quat& a, const quat& b)
		{
			return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x, a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
			    a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
		}

		quat from_angles(double pitch, double yaw, double roll)
		{
			constexpr double half = 3.14159265358979323846 / 360.0;
			const quat qz{0, 0, std::sin(yaw * half), std::cos(yaw * half)};
			const quat qy{0, std::sin(pitch * half), 0, std::cos(pitch * half)};
			const quat qx{std::sin(roll * half), 0, 0, std::cos(roll * half)};
			return multiply(multiply(qz, qy), qx);
		}

		bool write_text(const std::filesystem::path& file, const char* text, size_t size)
		{
			std::ofstream stream(file, std::ios::binary);
			stream.write(text, static_cast<std::streamsize>(size));
			return static_cast<bool>(stream);
		}

		bool write_json(const std::filesystem::path& file, const rapidjson::StringBuffer& buffer)
		{
			return write_text(file, buffer.GetString(), buffer.GetSize());
		}

		std::filesystem::path next_run(const std::filesystem::path& capture)
		{
			const auto root = capture / "black_ops_cw" / "placements";
			for (int n = 1; n < 1000; ++n)
			{
				const auto run = root / std::format("run_{:02}", n);
				std::error_code ignored;
				if (!std::filesystem::exists(run, ignored))
				{
					return run;
				}
			}
			return root / "run_999";
		}

		class model_hashes
		{
		public:
			explicit model_hashes(game_process& game) : game_(game) {}
			uint64_t operator()(uint64_t xmodel)
			{
				if (!is_pointer(xmodel))
				{
					return 0;
				}
				const auto [it, added] = cache_.try_emplace(xmodel, 0);
				if (added)
				{
					it->second = game_.u64(xmodel).value_or(0) & k_hash60;
				}
				return it->second;
			}

		private:
			game_process& game_;
			std::unordered_map<uint64_t, uint64_t> cache_;
		};

		struct placement
		{
			uint32_t district = 0, slot = 0, instance = 0, reference = 0;
			uint64_t model = 0;
			std::optional<uint32_t> spline;
			float q[4]{}, position[3]{}, scale = 1, bounds[6]{};
		};

		bool read_districts(game_process& game, model_hashes& hash_of, const std::filesystem::path& raw,
		    std::vector<placement>& out, std::string& error)
		{
			std::vector<uint8_t> header;
			uint64_t address = 0;
			if (!first_asset(game, districts, k_districts_size, header, address, error))
			{
				return false;
			}
			const uint32_t count = at<uint32_t>(header, ds_count);
			const auto table = game.read_bytes(at<uint64_t>(header, ds_table), size_t(count) * k_district_stride);
			if (count == 0 || count > 256 || table.empty())
			{
				error = std::format("district table unreadable ({} districts)", count);
				return false;
			}
			std::filesystem::create_directories(raw);
			const auto preserve = [&](const std::string& name, const std::vector<uint8_t>& bytes) {
				if (!write_text(raw / name, reinterpret_cast<const char*>(bytes.data()), bytes.size()))
				{
					error = "cannot preserve placement records: " + name;
					return false;
				}
				return true;
			};
			if (!preserve("district_header.bin", header) || !preserve("district_table.bin", table))
			{
				return false;
			}
			for (uint32_t d = 0; d < count; ++d)
			{
				const auto descriptor = game.read_bytes(at<uint64_t>(table, d * k_district_stride + dt_descriptor), 56);
				const auto payload = descriptor.empty() ? std::vector<uint8_t>{} : game.read_bytes(at<uint64_t>(descriptor, pd_payload), k_payload_header);
				if (payload.empty())
				{
					error = std::format("district {} payload unreadable", d);
					return false;
				}
				const uint32_t start = at<uint32_t>(payload, p_start), records = at<uint32_t>(payload, p_count);
				const uint64_t refs_at = at<uint64_t>(payload, p_references), xfs_at = at<uint64_t>(payload, p_transforms);
				if (records > 4'000'000 || (records && xfs_at != refs_at + uint64_t(records) * k_placement_stride))
				{
					error = std::format("district {} layout does not match this build", d);
					return false;
				}
				if (!records)
				{
					continue;
				}
				const auto refs = game.read_bytes(refs_at, size_t(records) * k_placement_stride);
				const auto xfs = game.read_bytes(xfs_at, size_t(records) * k_placement_stride);
				if (refs.empty() || xfs.empty())
				{
					error = std::format("district {} placements unreadable", d);
					return false;
				}
				if (game.read_bytes(refs_at, refs.size()) != refs || game.read_bytes(xfs_at, xfs.size()) != xfs)
				{
					error = std::format("district {} placements changed while reading", d);
					return false;
				}
				const auto prefix = std::format("district_{:02}_", d);
				if (!preserve(prefix + "descriptor.bin", descriptor) || !preserve(prefix + "payload_header.bin", payload) ||
				    !preserve(prefix + "references.bin", refs) || !preserve(prefix + "transforms.bin", xfs))
				{
					return false;
				}
				for (uint32_t i = 0; i < records; ++i)
				{
					const size_t x = size_t(i) * k_placement_stride;
					placement p;
					p.district = d;
					p.slot = start + i;
					p.reference = at<uint32_t>(xfs, x + 0x38) & 0x7FFFFFFF;
					if (p.reference >= records)
					{
						continue;
					}
					const size_t r = size_t(p.reference) * k_placement_stride;
					std::memcpy(p.q, &xfs[x], 16);
					std::memcpy(p.position, &xfs[x + 0x10], 12);
					p.scale = at<float>(xfs, x + 0x1C);
					std::memcpy(p.bounds, &xfs[x + 0x20], 24);
					p.model = hash_of(at<uint64_t>(refs, r + 0x10));
					p.instance = at<uint32_t>(refs, r + 0x18);
					if (const uint32_t spline = at<uint32_t>(refs, r + 0x28); spline != 0xFFFFFFFF)
					{
						p.spline = spline;
					}
					if (p.model)
					{
						out.push_back(p);
					}
				}
			}
			return true;
		}

		void write_placement(json::writer& w, const placement& p, const asset_names& names)
		{
			w.StartObject();
			json::field(w, "Name", names.model(p.model));
			json::field(w, "ModelHash", std::format("0x{:x}", p.model));
			json::field(w, "District", int(p.district));
			json::field(w, "RecordSlot", int(p.slot));
			json::field(w, "GlobalInstanceId", int(p.instance));
			json::field(w, "ReferenceIndex", int(p.reference));
			json::field(w, "PlacementSource", std::string_view("districts"));
			xyz(w, "Position", p.position[0], p.position[1], p.position[2]);
			rotation(w, {p.q[0], p.q[1], p.q[2], p.q[3]});
			xyz(w, "ModelScale", p.scale, p.scale, p.scale);
			xyz(w, "BoundsMin", p.bounds[0], p.bounds[1], p.bounds[2]);
			xyz(w, "BoundsMax", p.bounds[3], p.bounds[4], p.bounds[5]);
			json::field(w, "RequiresSplineDeformation", p.spline.has_value());
			json::key(w, "SplineInstanceIndex");
			if (p.spline)
			{
				w.Uint(*p.spline);
			}
			else
			{
				w.Null();
			}
			w.EndObject();
		}

		struct property
		{
			std::string key;
			uint16_t type = 0;
			std::string text;
			float v[3]{};
			uint64_t hash = 0;
			int32_t integer = 0;
		};
		struct entity
		{
			uint32_t index = 0, id = 0;
			float origin[3]{}, angles[3]{};
			std::vector<property> properties;
			const property* find(std::string_view key) const
			{
				for (const auto& p : properties)
				{
					if (p.key == key)
					{
						return &p;
					}
				}
				return nullptr;
			}
		};

		bool read_entities(game_process& game, std::vector<entity>& out, uint64_t& map_hash, std::string& error)
		{
			std::vector<uint8_t> header;
			uint64_t address = 0;
			if (!first_asset(game, entitylist, k_entitylist_size, header, address, error))
			{
				return false;
			}
			map_hash = at<uint64_t>(header, 0) & k_hash60;
			const uint32_t count = at<uint32_t>(header, 0x08);
			const auto records = game.read_bytes(at<uint64_t>(header, 0x10), size_t(count) * k_entity_stride);
			if (count > 200'000 || (count && records.empty()))
			{
				error = "entity list unreadable";
				return false;
			}
			std::unordered_map<uint64_t, std::string> keys;
			for (uint32_t i = 0; i < count; ++i)
			{
				const size_t e = size_t(i) * k_entity_stride;
				entity ent;
				ent.index = i;
				ent.id = at<uint32_t>(records, e + 0x14);
				std::memcpy(ent.origin, &records[e + 0x18], 12);
				std::memcpy(ent.angles, &records[e + 0x24], 12);
				const uint32_t property_count = at<uint32_t>(records, e);
				const auto props = property_count && property_count < 4096 ? game.read_bytes(at<uint64_t>(records, e + 0x08), size_t(property_count) * k_property_stride)
				                                                           : std::vector<uint8_t>{};
				for (size_t p = 0; p + k_property_stride <= props.size(); p += k_property_stride)
				{
					property prop;
					const uint64_t key = at<uint64_t>(props, p);
					auto [it, added] = keys.try_emplace(key);
					if (added)
					{
						it->second = read_string(game, key, 128);
					}
					prop.key = it->second;
					prop.type = static_cast<uint16_t>(at<uint32_t>(props, p + 0x18));
					switch (prop.type)
					{
					case p_string: prop.text = read_string(game, at<uint64_t>(props, p + 0x08), 1024); break;
					case p_vector: std::memcpy(prop.v, &props[p + 0x08], 12); break;
					case p_hash: prop.hash = at<uint64_t>(props, p + 0x08); break;
					case p_float: prop.v[0] = at<float>(props, p + 0x08); break;
					case p_int: prop.integer = at<int32_t>(props, p + 0x08); break;
					default: break;
					}
					if (!prop.key.empty())
					{
						ent.properties.push_back(std::move(prop));
					}
				}
				out.push_back(std::move(ent));
			}
			return true;
		}

		void write_properties(json::writer& w, const entity& e)
		{
			json::key(w, "Properties");
			w.StartObject();
			for (const auto& p : e.properties)
			{
				json::key(w, p.key);
				switch (p.type)
				{
				case p_string: json::string(w, p.text); break;
				case p_vector:
					w.StartArray();
					for (const float f : p.v)
					{
						w.Double(finite(f));
					}
					w.EndArray();
					break;
				case p_hash: json::string(w, std::format("0x{:x}", p.hash)); break;
				case p_float: w.Double(finite(p.v[0])); break;
				case p_int: w.Int(p.integer); break;
				default: w.Null(); break;
				}
			}
			w.EndObject();
		}

		std::string safe_file_name(std::string name)
		{
			for (char& c : name)
			{
				if (!std::isalnum(static_cast<unsigned char>(c)) && c != '_' && c != '-')
				{
					c = '_';
				}
			}
			return name.empty() ? "unnamed" : name;
		}
	}

	std::filesystem::path latest_run(const std::filesystem::path& capture)
	{
		std::filesystem::path best;
		std::error_code error;
		for (const auto& item : std::filesystem::directory_iterator(capture / "black_ops_cw" / "placements", error))
		{
			if (item.is_directory() && item.path().filename().string().rfind("run_", 0) == 0 && item.path().filename() > best.filename())
			{
				best = item.path();
			}
		}
		return best;
	}

	bool capture_placements(context& ctx, const asset_names& names, std::string& detail)
	{
		auto& game = *ctx.process;
		model_hashes hash_of(game);
		std::vector<placement> placements;
		const auto run = next_run(ctx.out_dir);
		if (!read_districts(game, hash_of, run / "native_placements", placements, detail))
		{
			return false;
		}
		std::filesystem::create_directories(run / "models");
		std::filesystem::create_directories(run / "entities" / "entitylist");
		size_t rigid = 0, spline = 0;
		for (const bool splined : {false, true})
		{
			rapidjson::StringBuffer buffer;
			json::writer w(buffer);
			w.StartArray();
			for (const auto& p : placements)
			{
				if (p.spline.has_value() == splined)
				{
					write_placement(w, p, names);
					++(splined ? spline : rigid);
				}
			}
			w.EndArray();
			write_json(run / "models" / (splined ? "spline.json" : "static.json"), buffer);
		}
		ctx.log(std::format("placements: {} rigid, {} spline-bent", rigid, spline));

		std::vector<entity> entities;
		uint64_t map_hash = 0;
		size_t entity_models = 0;
		std::string entity_error;
		if (read_entities(game, entities, map_hash, entity_error))
		{
			rapidjson::StringBuffer buffer;
			json::writer w(buffer);
			w.StartArray();
			std::map<std::string, std::vector<const entity*>> classes;
			for (const auto& e : entities)
			{
				const auto* cls = e.find("classname");
				classes[cls && cls->type == p_string ? cls->text : std::string("unknown")].push_back(&e);
				const auto* model = e.find("model");
				if (!model || model->type != p_hash || !(model->hash & k_hash60))
				{
					continue;
				}
				const auto* scale = e.find("modelscale");
				const double s = scale && scale->type == p_float && scale->v[0] > 0 ? scale->v[0] : 1.0;
				w.StartObject();
				json::field(w, "Name", names.model(model->hash));
				json::field(w, "ModelHash", std::format("0x{:x}", model->hash & k_hash60));
				json::field(w, "ClassName", cls && cls->type == p_string ? std::string_view(cls->text) : std::string_view("unknown"));
				json::field(w, "EntityIndex", int(e.index));
				json::field(w, "PlacementSource", std::string_view("entitylist"));
				xyz(w, "Position", e.origin[0], e.origin[1], e.origin[2]);
				rotation(w, from_angles(e.angles[0], e.angles[1], e.angles[2]));
				xyz(w, "RotationDegrees", e.angles[2], e.angles[0], e.angles[1]);
				xyz(w, "SourceAngles", e.angles[0], e.angles[1], e.angles[2]);
				xyz(w, "ModelScale", s, s, s);
				w.EndObject();
				++entity_models;
			}
			w.EndArray();
			write_json(run / "models" / "non_static.json", buffer);
			for (const auto& [cls, list] : classes)
			{
				rapidjson::StringBuffer class_buffer;
				json::writer cw(class_buffer);
				cw.StartArray();
				for (const auto* e : list)
				{
					cw.StartObject();
					json::field(cw, "ClassName", cls);
					json::field(cw, "EntityId", std::format("0x{:X}:entitylist:{}", map_hash, e->index));
					json::field(cw, "index", int(e->index));
					xyz(cw, "Position", e->origin[0], e->origin[1], e->origin[2]);
					xyz(cw, "SourceAngles", e->angles[0], e->angles[1], e->angles[2]);
					write_properties(cw, *e);
					cw.EndObject();
				}
				cw.EndArray();
				write_json(run / "entities" / "entitylist" / ("class_" + safe_file_name(cls) + ".json"), class_buffer);
			}
			ctx.log(std::format("entities: {} ({} with a model, {} classes)", entities.size(), entity_models, classes.size()));
		}
		else
		{
			ctx.log("entities: " + entity_error);
		}

		size_t dynamic = 0;
		std::vector<uint8_t> clip;
		uint64_t clip_address = 0;
		std::string clip_error;
		if (first_asset(game, clip_map, k_clip_map_size, clip, clip_address, clip_error))
		{
			const uint16_t count = at<uint16_t>(clip, cm_dynamic_count);
			const auto records = count ? game.read_bytes(at<uint64_t>(clip, cm_dynamic), size_t(count) * k_dynamic_stride) : std::vector<uint8_t>{};
			rapidjson::StringBuffer buffer;
			json::writer w(buffer);
			w.StartArray();
			std::unordered_map<uint64_t, uint64_t> model_of;
			for (size_t r = 0; r + k_dynamic_stride <= records.size(); r += k_dynamic_stride)
			{
				const uint64_t asset = at<uint64_t>(records, r);
				if (!is_pointer(asset))
				{
					continue;
				}
				auto [it, added] = model_of.try_emplace(asset, 0);
				if (added)
				{
					it->second = hash_of(game.u64(asset + dm_xmodel).value_or(0));
				}
				if (!it->second)
				{
					continue;
				}
				const float s = at<float>(records, r + 0x2C);
				w.StartObject();
				json::field(w, "Name", names.model(it->second));
				json::field(w, "ModelHash", std::format("0x{:x}", it->second));
				json::field(w, "DynamicEntityIndex", int(r / k_dynamic_stride));
				json::field(w, "PlacementSource", std::string_view("clip_map_dynamic_entity"));
				xyz(w, "Position", at<float>(records, r + 0x18), at<float>(records, r + 0x1C), at<float>(records, r + 0x20));
				rotation(w, {at<float>(records, r + 0x08), at<float>(records, r + 0x0C), at<float>(records, r + 0x10), at<float>(records, r + 0x14)});
				xyz(w, "ModelScale", s, s, s);
				w.EndObject();
				++dynamic;
			}
			w.EndArray();
			write_json(run / "models" / "dynamic.json", buffer);
		}
		else
		{
			ctx.log("dynamic props: " + clip_error);
		}
		detail = std::format("{}: {} static, {} spline, {} entity, {} dynamic models", run.filename().string(), rigid, spline, entity_models, dynamic);
		return rigid > 0;
	}

	bool capture_splines(context& ctx, std::string& detail)
	{
		auto& game = *ctx.process;
		std::vector<uint8_t> map;
		uint64_t address = 0;
		if (!first_asset(game, gfx_map, k_gfx_map_size, map, address, detail))
		{
			return false;
		}
		const auto buffer_of = [&](size_t field, uint32_t stride, std::vector<uint8_t>& out, bool& stable) {
			const auto d = game.read_bytes(at<uint64_t>(map, field), 56);
			if (d.empty() || at<uint32_t>(d, 8) != stride)
			{
				return false;
			}
			const uint32_t count = at<uint32_t>(d, 12);
			const size_t bytes = size_t(count) * stride;
			if (!count || count > 1'000'000 || at<uint32_t>(d, 0x2C) != bytes)
			{
				return false;
			}
			out = game.read_bytes(at<uint64_t>(d, 0), bytes);
			stable = !out.empty() && game.read_bytes(at<uint64_t>(d, 0), bytes) == out;
			return !out.empty();
		};
		std::vector<uint8_t> instances, segments;
		bool stable_instances = false, stable_segments = false;
		if (!buffer_of(g_spline_instances, k_spline_instance, instances, stable_instances) || !buffer_of(g_spline_segments, k_spline_segment, segments, stable_segments))
		{
			detail = "this map has no spline buffers";
			return false;
		}
		rapidjson::StringBuffer buffer;
		json::writer w(buffer);
		w.StartObject();
		json::field(w, "status", std::string_view("captured_source_data"));
		for (const auto& [name, stride, bytes, stable] : {std::tuple{"instances", k_spline_instance, instances.size(), stable_instances},
		         std::tuple{"segments", k_spline_segment, segments.size(), stable_segments}})
		{
			json::key(w, name);
			w.StartObject();
			json::key(w, "count");
			w.Uint(static_cast<unsigned>(bytes / stride));
			json::key(w, "stride");
			w.Uint(stride);
			json::field(w, "readback_unchanged", stable);
			w.EndObject();
		}
		json::key(w, "Segments");
		w.StartArray();
		for (size_t i = 0; i * k_spline_segment < segments.size(); ++i)
		{
			const auto* f = reinterpret_cast<const float*>(segments.data() + i * k_spline_segment);
			w.StartObject();
			json::key(w, "SegmentIndex");
			w.Uint(static_cast<unsigned>(i));
			json::field(w, "distFromStartNode", finite(f[0]));
			json::field(w, "length", finite(f[1]));
			array(w, "bezierEval", f + 2, 12);
			array(w, "entBezierDerEval", f + 14, 9);
			array(w, "entToAlignedRowMajor", f + 23, 9);
			array(w, "modelToWldRowMajor", f + 32, 9);
			array(w, "modelToWld_origin", f + 41, 3);
			array(w, "bankAngleBezierEval", f + 44, 4);
			w.EndObject();
		}
		w.EndArray();
		json::key(w, "Instances");
		w.StartArray();
		size_t used = 0;
		for (size_t i = 0; i * k_spline_instance < instances.size(); ++i)
		{
			const uint8_t* rec = instances.data() + i * k_spline_instance;
			const auto* f = reinterpret_cast<const float*>(rec);
			const auto* u = reinterpret_cast<const uint32_t*>(rec);
			if (u[0] == 0 && u[1] == 0)
			{
				continue;
			}
			w.StartObject();
			json::key(w, "SplineInstanceIndex");
			w.Uint(static_cast<unsigned>(i));
			json::field(w, "modelXExtent", finite(f[0]));
			json::field(w, "instanceLength", finite(f[1]));
			array(w, "modelSplineOrigin", f + 2, 3);
			json::field(w, "distFromStartNode", finite(f[5]));
			json::field(w, "modelScale", finite(f[6]));
			json::field(w, "upDownOffset", finite(f[7]));
			json::field(w, "leftRightOffset", finite(f[8]));
			json::key(w, "segmentBegin");
			w.Uint(u[9]);
			json::key(w, "segmentEnd");
			w.Uint(u[10]);
			json::key(w, "spliningAxisType");
			w.Uint(u[11]);
			json::field(w, "prefabScale", finite(f[12]));
			array(w, "prefabOrigin", f + 13, 3);
			array(w, "prefabAxisRowMajor", f + 16, 9);
			w.EndObject();
			++used;
		}
		w.EndArray();
		w.EndObject();
		const auto dir = ctx.out_dir / "splines" / "live";
		std::filesystem::create_directories(dir);
		write_json(dir / "splined_models.json", buffer);
		detail = std::format("{} spline instances, {} segments{}", used, segments.size() / k_spline_segment,
		    stable_instances && stable_segments ? "" : " (buffers changed while reading - capture again)");
		return stable_instances && stable_segments;
	}

	bool capture_terrain(context& ctx, const xpak_set& packs, const asset_names& names, std::string& detail)
	{
		auto& game = *ctx.process;
		std::vector<uint8_t> header;
		uint64_t address = 0;
		if (!first_asset(game, terraingfx, k_terrain_size, header, address, detail))
		{
			return false;
		}
		const uint32_t root_count = at<uint32_t>(header, t_root_count), image_count = at<uint32_t>(header, t_image_count);
		const auto roots = game.read_bytes(at<uint64_t>(header, t_roots), size_t(root_count) * k_terrain_root);
		const auto image_table = game.read_bytes(at<uint64_t>(header, t_images), size_t(image_count) * 8);
		const auto binding_table = game.read_bytes(at<uint64_t>(header, t_bindings), size_t(image_count) * 4);
		if (!root_count || root_count > 64 || roots.empty() || image_count > 4096 || image_table.empty() || binding_table.empty())
		{
			detail = "terrain header unreadable";
			return false;
		}
		const auto dir = ctx.out_dir / "terrain_source" / "live" / std::format("terraingfx_{:x}", at<uint64_t>(header, 0) & k_hash60);
		std::filesystem::create_directories(dir / "terrain_images");
		std::filesystem::create_directories(dir / "terrain_layers");
		write_text(dir / "header.terraingfx.bin", reinterpret_cast<const char*>(header.data()), header.size());
		write_text(dir / "mapping_root_0010.bin", reinterpret_cast<const char*>(roots.data()), roots.size());

		std::set<uint64_t> raw_images;
		for (uint32_t m = 0; m < root_count; ++m)
		{
			for (const size_t field : {r_atlas, r_holes, r_colour})
			{
				raw_images.insert(at<uint64_t>(roots, m * k_terrain_root + field));
			}
		}
		size_t written = 0, failed = 0;
		for (uint32_t i = 0; i < image_count; ++i)
		{
			if (ctx.cancel && *ctx.cancel)
			{
				break;
			}
			const uint64_t pointer = at<uint64_t>(image_table, i * 8);
			image_info info;
			if (!is_pointer(pointer) || !read_image(game, pointer, info))
			{
				continue;
			}
			std::vector<mip> levels;
			std::string error;
			if (!mip_chain(game, packs, info, levels, error))
			{
				++failed;
				ctx.log(std::format("terrain image {} ({}): {}", i, names.image(info.hash), error));
				continue;
			}
			const uint32_t binding = at<uint32_t>(binding_table, i * 4);
			std::filesystem::path file;
			const bool raw = raw_images.count(pointer) != 0;
			const bool ok = raw ? write_dds(file = dir / "terrain_images" / std::format("binding_{:03}_ximage_{:x}.dds", binding, info.hash & k_hash60), levels.front(), error)
			                    : write_image(dir / "terrain_layers" / std::format("binding_{:03}_{}", binding, names.image(info.hash)), levels, file, error);
			if (!ok)
			{
				++failed;
				ctx.log(error);
				continue;
			}
			++written;
		}
		detail = std::format("{} mappings, {} images ({} failed)", root_count, written, failed);
		return written > 0;
	}
}
