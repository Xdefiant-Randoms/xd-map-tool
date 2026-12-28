#include "test_util.hpp"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>

#include <rapidjson/document.h>

#include "import/cw/spline_deform.hpp"
#include "import/cw/terrain_capture.hpp"
#include "import/cw/tint_table.hpp"
#include "scene/scene.hpp"

using namespace map_tool;

int main()
{
	std::filesystem::path capture = "E:/Tools/Tools/Greyhound-kxboo/exports/nuketown84";
	char* env = nullptr;
	size_t env_size = 0;
	if (_dupenv_s(&env, &env_size, "XD_MAP_TOOL_CAPTURE") == 0 && env)
	{
		capture = env;
	}
	std::free(env);
	if (!scene::is_capture(capture))
	{
		std::printf("capture_smoke_test: skipped (no capture at %s)\n", capture.string().c_str());
		return 0;
	}

	CHECK(!scene::list_maps(capture.parent_path()).empty());

	const auto start = std::chrono::steady_clock::now();
	scene::scene built;
	std::string error;
	const bool ok = scene::build_capture(capture, {}, built, error);
	const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
	CHECK(ok);
	if (!ok)
	{
		std::printf("failed: %s\n", error.c_str());
		return test::exit_code("capture_smoke_test");
	}
	const auto& c = built.counts;
	std::printf("%s: %lld ms, %d placements, %d unique loaded, %d missing, %zu markers, %d collision tris, %zu warnings\n", built.name.c_str(),
	    static_cast<long long>(ms), c.models, c.unique_models, c.models_missing, built.markers.size(), c.collision_triangles, built.warnings.size());
	for (const auto& warning : built.warnings)
	{
		std::printf("  warning: %s\n", warning.c_str());
	}

	CHECK(c.models > 10000);
	CHECK(c.unique_models > 50);
	CHECK(built.markers.size() > 100);

	int png = 0;
	for (const auto& instance : built.models)
	{
		const auto model = built.assets->load_model(instance.model);
		if (!model)
		{
			continue;
		}
		for (const auto& mesh : model->meshes)
		{
			const auto& m = built.assets->load_material(mesh.material);
			if (m.color_map.rfind("png:", 0) == 0 && !built.assets->image_path(m.color_map).empty())
			{
				++png;
			}
		}
		if (png > 20)
		{
			break;
		}
	}
	std::printf("materials with a PNG colour map found: %d\n", png);
	CHECK(png > 0);
	CHECK(built.bounds_max.x - built.bounds_min.x < 400000);
	const auto terrain_folder = cw::terrain_capture::find(capture);
	if (terrain_folder.empty())
	{
		CHECK(built.batches.count("generated_ground") == 1);
	}
	else
	{
		CHECK(built.batches.count("terrain_near") == 1 && built.batches.count("terrain_far") == 1);
		cw::terrain_capture terrain;
		std::string terrain_error;
		CHECK(terrain.load(terrain_folder, terrain_error));
		std::vector<double> offsets;
		for (const auto& m : built.models)
		{
			if (const auto kind = built.kind_of(m.model); kind != scene::model_kind::foliage && kind != scene::model_kind::grass)
			{
				continue;
			}
			const vec3 p = m.placement.apply({});
			if (std::abs(p.x) > 6000 || std::abs(p.y) > 6000)
			{
				offsets.push_back(std::abs(p.z - terrain.height(p.x, p.y)));
			}
		}
		std::sort(offsets.begin(), offsets.end());
		const double median = offsets.empty() ? 1e9 : offsets[offsets.size() / 2];
		std::printf("terrain: %zu far foliage placements, median |z - ground| %.2f in, p95 %.2f in; ground at origin %.1f in\n", offsets.size(), median,
		    offsets.empty() ? 0.0 : offsets[offsets.size() * 95 / 100], terrain.height(0, 0));
		CHECK(offsets.size() > 1000 && median < 2.0);
	}
	if (std::filesystem::exists(capture / "world" / "surfaces.bin"))
	{
		size_t world_batches = 0, world_triangles = 0, tinted = 0;
		for (const auto& [name, batch] : built.batches)
		{
			if (name.rfind("world_", 0) == 0)
			{
				++world_batches;
				world_triangles += batch.indices.size() / 3;
				tinted += built.assets->load_material(name).tinted;
			}
		}
		std::printf("world: %zu materials, %zu triangles, %zu tinted\n", world_batches, world_triangles, tinted);
		CHECK(world_batches > 0 && world_triangles > 100000);
	}
	if (!cw::tint_table::find(capture).empty())
	{
		const auto& named = built.assets->load_material("t9_nt6_wood_painted_planks_03");
		const auto& planks = named.found ? named : built.assets->load_material(std::format("xmaterial_{:x}", cw::name_hash("mc/t9_nt6_wood_painted_planks_03")));
		std::printf("t9_nt6_wood_painted_planks_03: found %d tinted %d (%.3f %.3f %.3f) blend %d vertex rgb %d alpha %d\n  colour %s\n  mask %s\n  reveal %s\n",
		    planks.found, planks.tinted, planks.tint[0], planks.tint[1], planks.tint[2], static_cast<int>(planks.blend), planks.vertex_colour, planks.vertex_alpha,
		    planks.color_map.c_str(), planks.tint_map.c_str(), planks.reveal_map.c_str());
	}

	{
		std::filesystem::path run;
		for (const auto& item : std::filesystem::directory_iterator(capture / "black_ops_cw" / "placements"))
		{
			if (item.path().filename().string().rfind("run_", 0) == 0 && item.path().filename() > run.filename())
			{
				run = item.path();
			}
		}
		std::ifstream stream(run / "models" / "static.json", std::ios::binary);
		std::string text((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
		rapidjson::Document doc;
		doc.ParseInsitu(text.data());
		size_t slot = 0;
		int checked = 0, within = 0;
		double worst = 0;
		std::string worst_name;
		for (const auto& item : doc.GetArray())
		{
			if (item["RequiresSplineDeformation"].IsTrue())
			{
				continue;
			}
			const auto& placed = built.models[slot++];
			if (slot % 7 != 0)
			{
				continue;
			}
			const auto model = built.assets->load_model(placed.model);
			if (!model)
			{
				continue;
			}
			const auto xyz = [&](const char* key) { const auto& v = item[key]; return vec3{v["X"].GetDouble(), v["Y"].GetDouble(), v["Z"].GetDouble()}; };
			const vec3 lo = xyz("BoundsMin"), hi = xyz("BoundsMax");
			vec3 got_lo{1e30, 1e30, 1e30}, got_hi{-1e30, -1e30, -1e30};
			for (const auto& mesh : model->meshes)
			{
				for (size_t i = 0; i + 2 < mesh.positions.size(); i += 3)
				{
					const vec3 p = placed.placement.apply({mesh.positions[i], mesh.positions[i + 1], mesh.positions[i + 2]});
					got_lo = vmin(got_lo, p);
					got_hi = vmax(got_hi, p);
				}
			}
			const double bounds_error = std::max({std::abs(got_lo.x - lo.x), std::abs(got_lo.y - lo.y), std::abs(got_lo.z - lo.z),
			    std::abs(got_hi.x - hi.x), std::abs(got_hi.y - hi.y), std::abs(got_hi.z - hi.z)});
			++checked;
			within += bounds_error < 2.0;
			if (bounds_error > worst)
			{
				worst = bounds_error;
				worst_name = placed.model;
			}
		}
		std::printf("rigid bounds: %d/%d within 2 in of the game's, worst %.2f in (%s)\n", within, checked, worst, worst_name.c_str());
	}

	if (std::filesystem::exists(capture / "splines"))
	{
		int spline_warnings = 0;
		for (const auto& warning : built.warnings)
		{
			spline_warnings += warning.find("spline") != std::string::npos;
		}
		CHECK(spline_warnings == 0);

		cw::spline_deform controls;
		std::string spline_error;
		CHECK(controls.load(cw::spline_deform::find(capture), spline_error));
		std::filesystem::path run;
		for (const auto& item : std::filesystem::directory_iterator(capture / "black_ops_cw" / "placements"))
		{
			if (item.path().filename().string().rfind("run_", 0) == 0 && item.path().filename() > run.filename())
			{
				run = item.path();
			}
		}
		std::ifstream stream(run / "models" / "spline.json", std::ios::binary);
		std::string text((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
		rapidjson::Document doc;
		doc.ParseInsitu(text.data());
		CHECK(doc.IsArray());
		int checked = 0, within = 0;
		double worst = 0;
		std::string worst_name;
		for (const auto& item : doc.GetArray())
		{
			const auto model = built.assets->load_model(item["Name"].GetString());
			if (!model)
			{
				continue;
			}
			const auto xyz = [&](const char* key) { const auto& v = item[key]; return vec3{v["X"].GetDouble(), v["Y"].GetDouble(), v["Z"].GetDouble()}; };
			const vec3 lo = xyz("BoundsMin"), hi = xyz("BoundsMax");
			vec3 got_lo{1e30, 1e30, 1e30}, got_hi{-1e30, -1e30, -1e30};
			for (const auto& mesh : model->meshes)
			{
				for (size_t i = 0; i + 2 < mesh.positions.size(); i += 3)
				{
					vec3 p;
					if (controls.deform({mesh.positions[i], mesh.positions[i + 1], mesh.positions[i + 2]}, item["SplineInstanceIndex"].GetUint(), p))
					{
						got_lo = vmin(got_lo, p);
						got_hi = vmax(got_hi, p);
					}
				}
			}
			const double bounds_error = std::max({std::abs(got_lo.x - lo.x), std::abs(got_lo.y - lo.y), std::abs(got_lo.z - lo.z),
			    std::abs(got_hi.x - hi.x), std::abs(got_hi.y - hi.y), std::abs(got_hi.z - hi.z)});
			++checked;
			within += bounds_error < 2.0;
			if (bounds_error > worst)
			{
				worst = bounds_error;
				worst_name = item["Name"].GetString();
			}
		}
		std::printf("spline bounds: %d/%d within 2 in of the game's, worst %.2f in (%s)\n", within, checked, worst, worst_name.c_str());
		CHECK(checked > 0 && within * 100 >= checked * 95);
	}
	return test::exit_code("capture_smoke_test");
}
