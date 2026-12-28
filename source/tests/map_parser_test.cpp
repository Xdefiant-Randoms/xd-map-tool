#include "test_util.hpp"

#include "import/cod4/map_file.hpp"
#include "import/cod4/tool_materials.hpp"

using namespace map_tool;

namespace
{
	constexpr const char* k_map = R"(iwmap 4
"000_Global" flags  active
"The Map" flags
// entity 0
{
"classname" "worldspawn"
"sundirection" "-37 221 0"
// brush 0
{
  contents detail;
 ( 1784 523 8 ) ( 1784 523 -64 ) ( 1778 520 -64 ) us_art_wall_woodplank_clean 128 128 0 0 0 0 lightmap_gray 16384 16384 0 0 0 0
 ( 1784 523 -64 ) ( 1782 529 -64 ) ( 1775 527 -64 ) caulk 64 64 0 0 0 0 lightmap_gray 16384 16384 0 0 0 0
}
// brush 1
 {
  curve
  {
  contents weaponClip;
   us_art_color_red
   lightmap_gray
   3 3 16 2
   (
	v 0 0 0 t 1 1 1 1
	v 0 0 8 t 1 23 1 3
	v 8 0 8 t 1 47 1 5
   )
   (
	v 0 8 0 t 25 1 3 1
	v 0 8 8 t 25 23 3 3
	v 8 8 8 t 25 47 3 5
   )
   (
	v 0 16 0 t 49 1 5 1
	v 0 16 8 t 49 23 5 3
	v 8 16 8 t 49 47 5 5
   )
  }
 }
// brush 2
 {
  mesh
  {
  contents nonColliding;
   us_ter_grass
   lightmap_gray
   1 2 16 8
   (
	v 221.7803 -908.75 -60 c 255 128 64 0 t 1774.2424 7270 13.861269 56.796875
	v 222.3096 -586.5 -61.25 t 1778.4768 4692 13.89435 36.65625
   )
  }
 }
}
// entity 1
{
"classname" "misc_prefab"
"model" "prefabs/mp_nuked/misc/mp_nuked_fence.map"
"origin" "621.0 -242.0 -80.0"
"angles" "0.0000 105.0000 0.0000"
"modelscale" "1"
}
// entity 2
{
"classname" "mp_tdm_spawn"
"origin" "1 2 3"
}
)";
}

int main()
{
	const auto result = cod4::parse_map(k_map);
	CHECK(result.map.has_value());
	if (!result.map)
	{
		std::printf("parse error: %s\n", result.error.c_str());
		return test::exit_code("map_parser_test");
	}
	const auto& map = *result.map;
	CHECK(map.version == 4);
	CHECK(map.entities.size() == 3);

	const auto& world = map.entities[0];
	CHECK(world.classname() == "worldspawn");
	CHECK(world.brushes.size() == 1);
	CHECK(world.patches.size() == 2);
	CHECK(world.brushes[0].contents == "detail");
	CHECK(world.brushes[0].faces.size() == 2);
	CHECK(world.brushes[0].faces[0].material == "us_art_wall_woodplank_clean");
	CHECK(test::near(world.brushes[0].faces[0].size_x, 128));
	CHECK(world.brushes[0].faces[1].material == "caulk");
	CHECK(test::near(world.brushes[0].faces[1].points[2].x, 1775));

	const auto& curve = world.patches[0];
	CHECK(curve.kind == cod4::patch::kind_type::curve);
	CHECK(curve.contents == "weaponClip");
	CHECK(curve.material == "us_art_color_red");
	CHECK(curve.rows == 3 && curve.cols == 3);
	CHECK(curve.vertices.size() == 9);
	CHECK(test::near(curve.vertices[4].position.z, 8));
	CHECK(test::near(curve.vertices[4].uv.x, 25) && test::near(curve.vertices[4].lightmap_uv.y, 3));

	const auto& mesh = world.patches[1];
	CHECK(mesh.kind == cod4::patch::kind_type::mesh);
	CHECK(mesh.vertices.size() == 2);
	CHECK(mesh.vertices[0].has_color && mesh.vertices[0].color[1] == 128);
	CHECK(!mesh.vertices[1].has_color);
	CHECK(test::near(mesh.vertices[1].uv.y, 4692));

	const auto& prefab = map.entities[1];
	CHECK(prefab.classname() == "misc_prefab");
	CHECK(prefab.get("model") == "prefabs/mp_nuked/misc/mp_nuked_fence.map");
	CHECK(prefab.get_vec3("angles").has_value() && test::near(prefab.get_vec3("angles")->y, 105));
	CHECK(test::near(prefab.get_double("modelscale", 0), 1));

	std::string waw_map(k_map);
	const auto prelude_at = waw_map.find("contents detail;");
	waw_map.insert(prelude_at, "toolFlags shadow noDraw; layer WaW/Start;\n");
	const auto waw = cod4::parse_map(waw_map);
	CHECK(waw.map.has_value());
	if (waw.map)
	{
		const auto& brush = waw.map->entities[0].brushes[0];
		CHECK(brush.tool_flags == "shadow noDraw");
		CHECK(brush.layer == "WaW/Start");
		CHECK(brush.contents == "detail" && brush.faces.size() == 2);
	}

	const auto broken = cod4::parse_map("iwmap 4\n{\n\"classname\" \"worldspawn\"\n{\n ( 0 0 0 ) ( 1 0 0 )\n}\n");
	CHECK(!broken.map.has_value());
	CHECK(broken.error.rfind("line ", 0) == 0);

	const auto caulk = cod4::classify_surface("caulk", "");
	CHECK(!caulk.render && caulk.blocks_bullets && caulk.blocks_players);
	const auto clip = cod4::classify_surface("clip_nosight_metal", "");
	CHECK(!clip.render && !clip.blocks_bullets && clip.blocks_players);
	const auto trigger = cod4::classify_surface("trigger", "");
	CHECK(!trigger.render && !trigger.blocks_bullets && !trigger.blocks_players);
	const auto wall = cod4::classify_surface("us_art_color_red", "weaponClip");
	CHECK(wall.render && wall.blocks_bullets && !wall.blocks_players);
	const auto grass = cod4::classify_surface("us_ter_grass", "nonColliding");
	CHECK(grass.render && !grass.blocks_bullets && !grass.blocks_players);
	CHECK(cod4::classify_surface("sky_cobra", "").sky);

	return test::exit_code("map_parser_test");
}
