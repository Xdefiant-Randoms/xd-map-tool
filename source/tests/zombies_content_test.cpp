#include "test_util.hpp"
#include "core/sha256.hpp"
#include "export/map_build.hpp"
#include "project/project.hpp"
#include "zombies/authoring.hpp"
#include <fstream>
#include <limits>

int main()
{
	using namespace map_tool;
	rapidjson::Document project;
	project::make_default(project, "pack", "test");
	CHECK(!zombies::compile_project(project).enabled);
	project.RemoveMember("zombies");
	CHECK(zombies::compile_project(project).diagnostics.empty());
	rapidjson::Value authored;
	zombies::make_default(authored, project.GetAllocator());
	project.AddMember("zombies", authored, project.GetAllocator());
	project["zombies"]["enabled"] = true;
	CHECK(!zombies::compile_project(project).diagnostics.empty());

	rapidjson::Document fixtures;
	fixtures.Parse(
	    R"({"spawners":[{"id":7,"zone":1,"p":[1,2,3],"yaw":5}],"zones":[{"id":1,"name":"Start","p":[1,2,3],"size":[4,5,6],"yaw":0,"active":true}],"wall_buys":[{"id":31,"position":[2,3,4],"radius":1.5,"weapon":"M870","price":1500,"ammo_price":750}],"scripts":[{"name":"main.zs","source":"fn main() { level.round = 1; wait(0); }"}]})");
	auto& allocator = project.GetAllocator();
	for (const char* key : {"spawners", "zones", "wall_buys", "scripts"})
	{
		project["zombies"][key].CopyFrom(fixtures[key], allocator);
	}
	project["zombies"]["enabled"] = false;
	CHECK(zombies::compile_scripts(project).diagnostics.empty());
	project["zombies"]["scripts"][0]["source"].SetString("fn main() { missing_native(); }", allocator);
	CHECK(!zombies::compile_scripts(project).diagnostics.empty());
	project["zombies"]["scripts"].CopyFrom(fixtures["scripts"], allocator);
	rapidjson::Document gsc_sources;
	gsc_sources.Parse(
	    R"GSC([{"name":"maps/main.gsc","source":"#include maps\\helper; main(){ init(); }"},{"name":"maps/helper.gsc","source":"init(){ level.ready=1; }"}])GSC");
	project["zombies"]["scripts"].CopyFrom(gsc_sources, allocator);
	CHECK(zombies::compile_scripts(project).diagnostics.empty());
	project["zombies"]["scripts"][1]["name"].SetString("helper.zs", allocator);
	CHECK(!zombies::compile_scripts(project).diagnostics.empty());
	project["zombies"]["scripts"].CopyFrom(fixtures["scripts"], allocator);
	project["zombies"]["enabled"] = true;
	project["import"]["scale"] = 2.0;
	project["import"]["yaw"] = 0.0;
	project["import"]["offset"][0] = 10.0;
	project["zombies"]["roundProfile"] = 1;
	project["zombies"]["meleeDamage"] = 50;
	const auto compiled = zombies::compile_project(project);
	CHECK(compiled.diagnostics.empty());
	CHECK(compiled.mode.spawners.size() == 1);
	CHECK(compiled.mode.profile == zscript::round_profile::nacht && compiled.mode.melee_damage == 50);
	CHECK(test::near(compiled.mode.spawners[0].position.x, 12));
	CHECK(test::near(compiled.mode.spawners[0].position.y, 4));
	CHECK(test::near(compiled.mode.spawners[0].yaw, 95));
	CHECK(test::near(compiled.mode.zones[0].size.z, 12));
	CHECK(compiled.mode.wall_buys.size() == 1);
	CHECK(test::near(compiled.mode.wall_buys[0].position.x, 14));
	CHECK(test::near(compiled.mode.wall_buys[0].position.y, 6));
	CHECK(test::near(compiled.mode.wall_buys[0].radius, 3));
	zscript::mode_definition decoded;
	std::string error;
	CHECK(zscript::decode_mode(compiled.metadata, decoded, error));
	CHECK(decoded.profile == zscript::round_profile::nacht && decoded.melee_damage == 50);
	CHECK(decoded.spawners[0].id == 7 && decoded.zones[0].name == "Start");
	CHECK(decoded.wall_buys[0].id == 31 && decoded.wall_buys[0].weapon == "M870");
	CHECK(decoded.wall_buys[0].price == 1500 && decoded.wall_buys[0].ammo_price == 750);
	auto legacy = compiled.metadata;
	const size_t wall_bytes = 4 + 4 + 12 + 4 + 4 + 4 + 4 + 4;
	legacy.resize(legacy.size() - wall_bytes - 4);
	legacy[0] = 2;
	CHECK(zscript::decode_mode(legacy, decoded, error));
	CHECK(decoded.wall_buys.empty() && decoded.profile == zscript::round_profile::nacht);
	legacy[0] = 1;
	legacy.erase(legacy.begin() + 28, legacy.begin() + 36);
	CHECK(zscript::decode_mode(legacy, decoded, error));
	CHECK(decoded.wall_buys.empty() && decoded.profile == zscript::round_profile::linear && decoded.melee_damage == 70);
	for (size_t length = 0; length < compiled.metadata.size(); ++length)
	{
		CHECK(!zscript::decode_mode(std::span(compiled.metadata).first(length), decoded, error));
	}
	auto trailing = compiled.metadata;
	trailing.push_back(0);
	CHECK(!zscript::decode_mode(trailing, decoded, error));
	decoded = compiled.mode;
	decoded.spawners[0].zone = 999;
	CHECK(!zscript::validate_mode(decoded, error));
	decoded = compiled.mode;
	decoded.spawners.push_back(decoded.spawners[0]);
	CHECK(!zscript::validate_mode(decoded, error));
	decoded = compiled.mode;
	decoded.spawners[0].position.x = std::numeric_limits<float>::infinity();
	CHECK(!zscript::validate_mode(decoded, error));

	decoded = compiled.mode;
	decoded.wall_buys.push_back(decoded.wall_buys[0]);
	CHECK(!zscript::validate_mode(decoded, error));
	decoded = compiled.mode;
	decoded.wall_buys[0].weapon = "M870/path";
	CHECK(!zscript::validate_mode(decoded, error));
	decoded = compiled.mode;
	decoded.wall_buys[0].radius = std::numeric_limits<float>::quiet_NaN();
	CHECK(!zscript::validate_mode(decoded, error));
	decoded = compiled.mode;
	decoded.wall_buys[0].price = 0;
	CHECK(!zscript::validate_mode(decoded, error));
	rapidjson::Document box_metadata;
	box_metadata.Parse(R"([{"id":300,"position":[2,3,4],"radius":1.5,"price":950,"weapons":["M870","M44"]}])");
	project["zombies"]["mystery_boxes"].CopyFrom(box_metadata, allocator);
	const auto with_box = zombies::compile_project(project);
	CHECK(with_box.diagnostics.empty());
	CHECK(with_box.mode.mystery_boxes.size() == 1);
	CHECK(test::near(with_box.mode.mystery_boxes[0].position.x, 14));
	CHECK(test::near(with_box.mode.mystery_boxes[0].radius, 3));
	CHECK(zscript::decode_mode(with_box.metadata, decoded, error));
	CHECK(decoded.mystery_boxes[0].price == 950 && decoded.mystery_boxes[0].claim_ms == 12000);
	CHECK(decoded.mystery_boxes[0].weapons.size() == 2);
	for (size_t length = 0; length < with_box.metadata.size(); ++length)
	{
		CHECK(!zscript::decode_mode(std::span(with_box.metadata).first(length), decoded, error));
	}
	decoded = with_box.mode;
	decoded.mystery_boxes[0].id = decoded.wall_buys[0].id;
	CHECK(!zscript::validate_mode(decoded, error));
	decoded = with_box.mode;
	decoded.mystery_boxes[0].weapons.push_back("M44");
	CHECK(!zscript::validate_mode(decoded, error));
	decoded = with_box.mode;
	decoded.mystery_boxes[0].weapons.clear();
	CHECK(!zscript::validate_mode(decoded, error));
	decoded = with_box.mode;
	decoded.mystery_boxes[0].roll_ms = 60001;
	CHECK(!zscript::validate_mode(decoded, error));
	decoded = with_box.mode;
	decoded.mystery_boxes[0].radius = std::numeric_limits<float>::quiet_NaN();
	CHECK(!zscript::validate_mode(decoded, error));
	project["zombies"]["mystery_boxes"][0]["weapons"][0].SetInt(1);
	CHECK(!zombies::compile_project(project).diagnostics.empty());
	project["zombies"]["mystery_boxes"].SetArray();
	auto v3 = compiled.metadata;
	v3.resize(v3.size() - 4);
	v3[0] = 3;
	CHECK(zscript::decode_mode(v3, decoded, error) && decoded.mystery_boxes.empty() && decoded.wall_buys.size() == 1);
	project["zombies"]["wall_buys"][0]["ammo_price"].SetString("free", allocator);
	CHECK(!zombies::compile_project(project).diagnostics.empty());
	project["zombies"]["wall_buys"].CopyFrom(fixtures["wall_buys"], allocator);
	project["zombies"]["wall_buys"].SetObject();
	CHECK(!zombies::compile_project(project).diagnostics.empty());
	project["zombies"]["wall_buys"].CopyFrom(fixtures["wall_buys"], allocator);

	project.AddMember("uid", "00112233445566778899AABBCCDDEEFF", allocator);
	scene::scene empty_scene;
	empty_scene.name = "test";
	const auto file = std::filesystem::temp_directory_path() / "xd_zombies_content_test.xdmap";
	const auto package = build::write_package(file, empty_scene, project, {});
	CHECK(package.ok);
	std::ifstream input(file, std::ios::binary);
	std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(input)), {});
	zscript::content_package content;
	CHECK(zscript::decode_package(bytes, content, error, sha256));
	CHECK(content.mode.spawners[0].id == 7 && content.program.functions.size() == 1);
	bytes.back() ^= 1;
	CHECK(!zscript::decode_package(bytes, content, error, sha256));
	input.close();
	std::error_code ignored;
	std::filesystem::remove(file, ignored);
	std::puts("Zombies content checks passed");
	return test::exit_code("zombies_content");
}
