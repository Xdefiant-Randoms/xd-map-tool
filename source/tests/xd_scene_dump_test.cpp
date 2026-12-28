#include "test_util.hpp"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <string>

#include <rapidjson/stringbuffer.h>

#include "core/json.hpp"
#include "scene/scene.hpp"

using namespace map_tool;

namespace
{
	std::string env(const char* name)
	{
		char* value = nullptr;
		size_t size = 0;
		std::string out;
		if (_dupenv_s(&value, &size, name) == 0 && value)
		{
			out = value;
		}
		std::free(value);
		return out;
	}

	struct geometry_writer
	{
		std::ofstream stream;
		uint64_t offset = 0;

		uint64_t write(const std::vector<float>& positions, const std::vector<float>& normals, const std::vector<float>& uvs,
		    const std::vector<uint8_t>& colors, const std::vector<uint32_t>& indices)
		{
			const size_t n = positions.size() / 3;
			const uint64_t at = offset;
			const auto put = [&](const void* data, size_t bytes) {
				stream.write(static_cast<const char*>(data), static_cast<std::streamsize>(bytes));
				offset += bytes;
			};
			std::vector<float> nrm(normals), uv(uvs);
			std::vector<uint8_t> rgba(colors);
			nrm.resize(n * 3, 0.0f);
			uv.resize(n * 2, 0.0f);
			rgba.resize(n * 4, 255);
			put(positions.data(), n * 12);
			put(nrm.data(), n * 12);
			put(uv.data(), n * 8);
			put(rgba.data(), n * 4);
			put(indices.data(), indices.size() * 4);
			return at;
		}
	};

	std::string strip(const std::string& stem)
	{
		return stem.rfind("png:", 0) == 0 ? stem.substr(4) : stem;
	}
}

int main()
{
	const auto capture = env("XD_DUMP_CAPTURE");
	const auto out_text = env("XD_DUMP_OUT");
	if (capture.empty() || out_text.empty())
	{
		std::printf("xd_scene_dump_test: XD_DUMP_CAPTURE / XD_DUMP_OUT not set - skipped\n");
		return 0;
	}
	const std::filesystem::path out = out_text;
	std::filesystem::create_directories(out);

	scene::scene s;
	std::string error;
	scene::build_options options;
	CHECK(scene::build_capture(capture, options, s, error));
	if (!error.empty())
	{
		std::printf("build: %s\n", error.c_str());
	}
	std::printf("scene %s: %zu placements, %zu batches\n", s.name.c_str(), s.models.size(), s.batches.size());

	geometry_writer geometry;
	geometry.stream.open(out / "geometry.bin", std::ios::binary);
	rapidjson::StringBuffer buffer;
	json::writer w(buffer);
	w.StartObject();
	std::set<std::string> materials;

	std::set<std::string> names;
	for (const auto& m : s.models)
	{
		names.insert(m.model);
	}
	size_t mesh_count = 0;
	json::key(w, "models");
	w.StartObject();
	for (const auto& name : names)
	{
		const auto model = s.assets->load_model(name);
		if (!model)
		{
			continue;
		}
		json::key(w, name);
		w.StartObject();
		json::field(w, "radius", model->radius);
		json::key(w, "meshes");
		w.StartArray();
		for (const auto& mesh : model->meshes)
		{
			if (mesh.indices.empty())
			{
				continue;
			}
			w.StartObject();
			json::field(w, "material", mesh.material);
			json::key(w, "offset");
			w.Uint64(geometry.write(mesh.positions, mesh.normals, mesh.uvs, mesh.colors, mesh.indices));
			json::key(w, "vertices");
			w.Uint64(mesh.positions.size() / 3);
			json::key(w, "indices");
			w.Uint64(mesh.indices.size());
			w.EndObject();
			materials.insert(mesh.material);
			++mesh_count;
		}
		w.EndArray();
		w.EndObject();
	}
	w.EndObject();

	json::key(w, "instances");
	w.StartArray();
	for (const auto& m : s.models)
	{
		w.StartObject();
		json::field(w, "model", m.model);
		json::field(w, "kind", std::string_view(s.kind_of(m.model) == scene::model_kind::grass ? "grass"
		                                         : s.kind_of(m.model) == scene::model_kind::foliage ? "foliage"
		                                         : s.kind_of(m.model) == scene::model_kind::clutter ? "clutter" : "structure"));
		json::key(w, "m");
		w.StartArray();
		for (const auto& row : m.placement.m)
		{
			for (const double v : row)
			{
				w.Double(v);
			}
		}
		w.EndArray();
		w.EndObject();
	}
	w.EndArray();

	json::key(w, "batches");
	w.StartArray();
	for (const auto& [material, batch] : s.batches)
	{
		if (batch.indices.empty())
		{
			continue;
		}
		w.StartObject();
		json::field(w, "material", material);
		json::key(w, "offset");
		w.Uint64(geometry.write(batch.positions, batch.normals, batch.uvs, batch.colors, batch.indices));
		json::key(w, "vertices");
		w.Uint64(batch.positions.size() / 3);
		json::key(w, "indices");
		w.Uint64(batch.indices.size());
		w.EndObject();
		materials.insert(material);
	}
	w.EndArray();

	json::key(w, "materials");
	w.StartObject();
	for (const auto& name : materials)
	{
		const auto& m = s.assets->load_material(name);
		const auto path = [&](const std::string& stem)
		{
			if (stem.empty())
			{
				return std::string{};
			}
			const auto resolved = stem.rfind("png:", 0) == 0 ? std::filesystem::path(strip(stem)) : s.assets->image_path(stem);
			CHECK(!resolved.empty() && std::filesystem::is_regular_file(resolved));
			return resolved.string();
		};
		json::key(w, name);
		w.StartObject();
		json::field(w, "colour", path(m.color_map));
		json::field(w, "normal", path(m.normal_map));
		json::field(w, "gloss", path(m.gloss_map));
		json::field(w, "ao", path(m.ao_map));
		json::field(w, "tint_map", path(m.tint_map));
		json::field(w, "alpha_map", path(m.alpha_map));
		json::field(w, "reveal_map", path(m.reveal_map));
		json::field(w, "reveal_ramp", static_cast<double>(m.reveal_ramp));
		json::field(w, "reveal_soft_edge", static_cast<double>(m.reveal_soft_edge));
		json::field(w, "reveal_invert", m.reveal_invert);
		json::field(w, "tinted", m.tinted);
		json::key(w, "tint");
		w.StartArray();
		for (const float t : m.tint)
		{
			w.Double(t);
		}
		w.EndArray();
		json::field(w, "tint_from_colour_alpha", m.tint_from_colour_alpha);
		json::field(w, "vertex_colour", m.vertex_colour);
		json::field(w, "vertex_alpha", m.vertex_alpha);
		json::field(w, "alpha_scalar", static_cast<double>(m.alpha_scalar));
		json::field(w, "hidden", m.hidden);
		json::field(w, "blend", std::string_view(m.blend == cod4::blend_mode::alpha_test ? "alpha_test"
		                                          : m.blend == cod4::blend_mode::blend ? "blend"
		                                          : m.blend == cod4::blend_mode::multiply ? "multiply"
		                                          : m.blend == cod4::blend_mode::add ? "add" : "opaque"));
		w.EndObject();
	}
	w.EndObject();

	std::ofstream collision_file(out / "collision_geometry.bin", std::ios::binary);
	for (const auto& v : s.collision.vertices)
	{
		const float xyz[3]{static_cast<float>(v.x), static_cast<float>(v.y), static_cast<float>(v.z)};
		collision_file.write(reinterpret_cast<const char*>(xyz), sizeof(xyz));
	}
	collision_file.write(reinterpret_cast<const char*>(s.collision.indices.data()), s.collision.indices.size() * sizeof(uint32_t));
	collision_file.write(reinterpret_cast<const char*>(s.collision.flags.data()), s.collision.flags.size());
	collision_file.write(reinterpret_cast<const char*>(s.collision.source.data()), s.collision.source.size() * sizeof(uint32_t));
	collision_file.close();
	CHECK(bool(collision_file));
	CHECK(s.collision.indices.size() == s.collision.flags.size() * 3);
	CHECK(s.collision.source.size() == s.collision.flags.size());
	json::key(w, "collision");
	w.StartObject();
	json::field(w, "file", std::string_view("collision_geometry.bin"));
	json::field(w, "version", 1);
	json::key(w, "vertices"); w.Uint64(s.collision.vertices.size());
	json::key(w, "triangles"); w.Uint64(s.collision.flags.size());
	json::key(w, "sources"); w.StartArray();
	for (const auto& source : s.collision.sources) w.String(source.c_str());
	w.EndArray();
	w.EndObject();

	json::key(w, "markers");
	w.StartArray();
	for (const auto& m : s.markers)
	{
		w.StartObject();
		json::field(w, "classname", m.classname);
		json::key(w, "origin");
		w.StartArray();
		w.Double(m.origin.x);
		w.Double(m.origin.y);
		w.Double(m.origin.z);
		w.EndArray();
		json::key(w, "angles");
		w.StartArray();
		w.Double(m.angles.x);
		w.Double(m.angles.y);
		w.Double(m.angles.z);
		w.EndArray();
		w.EndObject();
	}
	w.EndArray();
	w.EndObject();
	geometry.stream.close();
	std::ofstream(out / "scene.json", std::ios::binary) << buffer.GetString();
	std::printf("dumped %zu models (%zu meshes), %zu placements, %zu batches, %zu materials, %.1f MB of geometry\n", names.size(), mesh_count,
	    s.models.size(), s.batches.size(), materials.size(), geometry.offset / 1048576.0);
	return test::exit_code("xd_scene_dump_test");
}
