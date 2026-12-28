#include "test_util.hpp"

#include <cstring>
#include <filesystem>
#include <fstream>

#include "export/xdcol_writer.hpp"
#include "scene/scene.hpp"

using namespace map_tool;

namespace
{
	void write_file(const std::filesystem::path& file, const char* text)
	{
		std::filesystem::create_directories(file.parent_path());
		std::ofstream(file, std::ios::binary) << text;
	}

	constexpr const char* k_prefab = R"(iwmap 4
{
"classname" "worldspawn"
{
 ( 16 16 16 ) ( 16 0 16 ) ( 0 0 16 ) wall 128 128 0 0 0 0 lightmap_gray 16384 16384 0 0 0 0
 ( 0 0 0 ) ( 16 0 0 ) ( 16 16 0 ) caulk 128 128 0 0 0 0 lightmap_gray 16384 16384 0 0 0 0
 ( 0 0 16 ) ( 0 0 0 ) ( 0 16 0 ) caulk 128 128 0 0 0 0 lightmap_gray 16384 16384 0 0 0 0
 ( 16 16 0 ) ( 16 0 0 ) ( 16 0 16 ) caulk 128 128 0 0 0 0 lightmap_gray 16384 16384 0 0 0 0
 ( 16 0 0 ) ( 0 0 0 ) ( 0 0 16 ) caulk 128 128 0 0 0 0 lightmap_gray 16384 16384 0 0 0 0
 ( 0 16 16 ) ( 0 16 0 ) ( 16 16 0 ) caulk 128 128 0 0 0 0 lightmap_gray 16384 16384 0 0 0 0
}
}
{
"classname" "misc_model"
"model" "crate_a"
"origin" "8 8 0"
}
)";

	constexpr const char* k_map = R"(iwmap 4
{
"classname" "worldspawn"
}
{
"classname" "misc_prefab"
"model" "prefabs/test/box.map"
"origin" "100 0 0"
"angles" "0 0 0"
}
{
"classname" "misc_prefab"
"model" "prefabs/test/missing.map"
"origin" "0 0 0"
}
{
"classname" "mp_tdm_spawn"
"origin" "1 2 3"
"angles" "0 90 0"
}
{
"classname" "trigger_multiple"
{
 ( 0 0 16 ) ( 16 0 16 ) ( 16 16 16 ) trigger 128 128 0 0 0 0 lightmap_gray 16384 16384 0 0 0 0
 ( 16 16 0 ) ( 16 0 0 ) ( 0 0 0 ) trigger 128 128 0 0 0 0 lightmap_gray 16384 16384 0 0 0 0
 ( 0 0 0 ) ( 0 0 16 ) ( 0 16 16 ) trigger 128 128 0 0 0 0 lightmap_gray 16384 16384 0 0 0 0
 ( 16 16 16 ) ( 16 0 16 ) ( 16 0 0 ) trigger 128 128 0 0 0 0 lightmap_gray 16384 16384 0 0 0 0
}
}
)";
}

int main()
{
	const auto root = std::filesystem::temp_directory_path() / "xd_map_tool_scene_test";
	std::filesystem::remove_all(root);
	write_file(root / "map_source" / "test_map.map", k_map);
	write_file(root / "map_source" / "prefabs" / "test" / "box.map", k_prefab);

	CHECK(scene::list_maps(root) == std::vector<std::string>{"test_map"});

	scene::scene built;
	std::string error;
	CHECK(scene::build(root, "test_map", {}, built, error));
	CHECK(error.empty());

	CHECK(built.name == "test_map");
	CHECK(built.counts.prefabs == 2);
	CHECK(built.counts.prefabs_missing == 1);
	CHECK(built.counts.brushes == 1);
	CHECK(built.counts.faces == 6);
	CHECK(built.counts.models == 1);
	CHECK(built.models.size() == 1 && built.models[0].model == "crate_a");
	CHECK(test::near(built.models[0].placement.m[0][3], 108));

	CHECK(built.batches.size() == 1 && built.batches.count("wall") == 1);
	CHECK(built.counts.render_triangles == 2);
	CHECK(built.counts.collision_triangles == 12);
	CHECK(test::near(built.bounds_min.x, 100) && test::near(built.bounds_max.x, 116));

	CHECK(built.markers.size() == 1 && built.markers[0].classname == "mp_tdm_spawn");
	CHECK(built.warnings.size() == 2);
	CHECK(built.counts.models_missing == 1);

	std::array<uint8_t, 16> uid{};
	CHECK(xdcol::parse_uid("D025271467056F0D000CA9523838D326", uid));
	CHECK(uid[0] == 0xD0 && uid[15] == 0x26);
	CHECK(!xdcol::parse_uid("XYZ", uid));
	const auto bytes = xdcol::encode(built.collision, uid, {});
	CHECK(std::memcmp(bytes.data(), "XDCL", 4) == 0);
	uint32_t vertex_count = 0, triangle_count = 0;
	std::memcpy(&vertex_count, bytes.data() + 48, 4);
	std::memcpy(&triangle_count, bytes.data() + 52, 4);
	CHECK(vertex_count == 8);
	CHECK(triangle_count == 12);
	size_t expected = 56 + 8 * 12 + 12 * 12 + 12;
	expected = (expected + 3) & ~size_t{3};
	CHECK(bytes.size() == expected);
	float max_y = 0;
	std::memcpy(&max_y, bytes.data() + 36 + 4, 4);
	CHECK(test::near(max_y, 16 * 0.0254, 1e-5));

	std::filesystem::remove_all(root);
	return test::exit_code("scene_test");
}
