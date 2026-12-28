#include "test_util.hpp"

#include <chrono>
#include <cstdlib>
#include <filesystem>

#include "scene/scene.hpp"

using namespace map_tool;

int main()
{
	std::filesystem::path pack = "../xd-server/mp_nuked_pack_map_source";
	char* env = nullptr;
	size_t env_size = 0;
	if (_dupenv_s(&env, &env_size, "XD_MAP_TOOL_PACK") == 0 && env)
	{
		pack = env;
	}
	std::free(env);
	if (!std::filesystem::exists(pack / "map_source"))
	{
		std::printf("nuked_smoke_test: skipped (no pack at %s)\n", pack.string().c_str());
		return 0;
	}

	const auto maps = scene::list_maps(pack);
	CHECK(!maps.empty());

	const auto start = std::chrono::steady_clock::now();
	scene::scene built;
	std::string error;
	const bool ok = scene::build(pack, "mp_nuked", {}, built, error);
	const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
	CHECK(ok);
	if (!ok)
	{
		std::printf("build failed: %s\n", error.c_str());
		return test::exit_code("nuked_smoke_test");
	}

	const auto& c = built.counts;
	std::printf("mp_nuked: %lld ms, %d entities, %d brushes (%d faces), %d patches, %d prefabs (%d missing), %d models, "
	            "%d markers, %zu materials, %d render tris, %d collision tris\n",
	    static_cast<long long>(ms), c.entities, c.brushes, c.faces, c.patches, c.prefabs, c.prefabs_missing, c.models,
	    static_cast<int>(built.markers.size()), built.batches.size(), c.render_triangles, c.collision_triangles);
	std::printf("bounds: (%.0f %.0f %.0f) - (%.0f %.0f %.0f)\n", built.bounds_min.x, built.bounds_min.y, built.bounds_min.z,
	    built.bounds_max.x, built.bounds_max.y, built.bounds_max.z);
	for (size_t i = 0; i < built.warnings.size() && i < 10; ++i)
	{
		std::printf("warning: %s\n", built.warnings[i].c_str());
	}

	CHECK(c.brushes > 1000);
	CHECK(c.patches > 100);
	CHECK(c.prefabs >= 303);
	CHECK(c.render_triangles > 10000);
	CHECK(c.collision_triangles > 10000);
	std::printf("models: %d unique loaded, %d placements missing a model\n", c.unique_models, c.models_missing);
	CHECK(c.unique_models > 100);
	CHECK(c.models_missing < c.models / 10);
	int missing_warnings = 0;
	for (const auto& warning : built.warnings)
	{
		if (warning.rfind("model ", 0) == 0)
		{
			++missing_warnings;
		}
		else
		{
			std::printf("unexpected warning: %s\n", warning.c_str());
			CHECK(false);
		}
	}
	CHECK(missing_warnings <= 7);
	CHECK(built.bounds_min.x > -131072 && built.bounds_max.x < 131072);
	return test::exit_code("nuked_smoke_test");
}
