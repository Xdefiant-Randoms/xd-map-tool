#include "test_util.hpp"

#include <filesystem>
#include <fstream>

#include <rapidjson/document.h>

#include "export/map_build.hpp"
#include "project/project.hpp"

using namespace map_tool;

namespace
{
	xdcol::world_mesh test_world()
	{
		xdcol::world_mesh mesh;
		const auto quad = [&](const vec3 a, const vec3 b, const vec3 c, const vec3 d)
		{
			const auto base = static_cast<uint32_t>(mesh.vertices.size());
			mesh.vertices.insert(mesh.vertices.end(), {a, b, c, d});
			mesh.indices.insert(mesh.indices.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
			mesh.flags.push_back(3);
			mesh.flags.push_back(3);
		};
		quad({-20, 0, -20}, {20, 0, -20}, {20, 0, 20}, {-20, 0, 20});
		quad({-5, 3, -5}, {5, 3, -5}, {5, 3, 5}, {-5, 3, 5});
		return mesh;
	}
}

int main()
{
	{
		rapidjson::Document doc;
		project::make_default(doc, "C:/pack", "mp_test");
		auto& a = doc.GetAllocator();
		rapidjson::Value spawn(rapidjson::kObjectType);
		spawn.AddMember("id", 7, a).AddMember("team", 1, a).AddMember("modes", 3, a);
		rapidjson::Value p(rapidjson::kArrayType);
		p.PushBack(1.5, a).PushBack(0.0, a).PushBack(-2.25, a);
		spawn.AddMember("p", p, a).AddMember("yaw", 90.0, a);
		doc["spawns"].PushBack(spawn, a);
		doc.AddMember("uid", "00112233445566778899AABBCCDDEEFF", a);

		const auto bytes = project::encode(doc);
		rapidjson::Document back;
		CHECK(project::decode(bytes, back));
		CHECK(back.IsObject() && back["map"] == "mp_test");
		CHECK(back["spawns"].Size() == 1 && back["spawns"][0]["team"].GetInt() == 1);
		CHECK(test::near(back["spawns"][0]["p"][2].GetDouble(), -2.25));
		CHECK(test::near(back["lighting"]["hour"].GetDouble(), 14.0));
		CHECK(back == doc);
		auto broken = bytes;
		broken.resize(broken.size() / 2);
		rapidjson::Document junk;
		CHECK(!project::decode(broken, junk));
		CHECK(!project::decode({'n', 'o', 'p', 'e', 0, 0, 0, 0}, junk));
	}

	const auto mesh = test_world();
	const auto world = build::world_bvh(mesh);
	{
		const auto down = world.cast({0, 10, 0}, {0, -1, 0}, 100);
		CHECK(down && test::near(down->point.y, 3.0));
		const auto outside = world.cast({15, 10, 15}, {0, -1, 0}, 100);
		CHECK(outside && test::near(outside->point.y, 0.0));
		CHECK(!world.cast({30, 10, 30}, {0, -1, 0}, 100));
		CHECK(!world.cast({15, 10, 15}, {0, -1, 0}, 5));
		CHECK(!world.cast({15, 10, 15}, {0, -1, 0}, 100, 4));
	}

	{
		nav::waypoint_options options;
		options.cell = 2.0;
		options.bounds_min = {-18, -2, -18};
		options.bounds_max = {18, 5, 18};
		const auto graph = nav::generate(world, options);
		int on_roof = 0, on_floor = 0;
		for (const auto& n : graph.nodes)
		{
			(n.y > 2.5 ? on_roof : on_floor)++;
		}
		std::printf("waypoints: %zu nodes (%d roof, %d floor), %zu links\n", graph.nodes.size(), on_roof, on_floor, graph.links.size());
		CHECK(on_roof > 10);
		CHECK(on_floor > 200);
		CHECK(graph.links.size() > graph.nodes.size());
		for (const auto& [x, y] : graph.links)
		{
			CHECK(std::fabs(graph.nodes[x].y - graph.nodes[y].y) < 0.6);
		}
	}

	{
		rapidjson::Document doc;
		project::make_default(doc, "C:/pack", "mp_test");
		doc.AddMember("uid", "00112233445566778899AABBCCDDEEFF", doc.GetAllocator());
		scene::scene empty;
		empty.name = "mp_test";
		const auto file = std::filesystem::temp_directory_path() / "xd_map_tool_build_test.xdmap";
		const auto result = build::write_package(file, empty, doc, {0x89, 'P', 'N', 'G'});
		CHECK(result.ok);
		std::ifstream stream(file, std::ios::binary);
		const std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
		stream.close();
		bool content_ok = false;
		const auto table = build::read_package_table(bytes, content_ok);
		CHECK(content_ok);
		CHECK(table.size() == result.sections.size());
		bool all_ok = !table.empty();
		for (const auto& s : table)
		{
			all_ok = all_ok && s.hash_ok;
		}
		CHECK(all_ok);
		CHECK(!table.empty() && table[0].kind == "META");
		auto tampered = bytes;
		tampered.back() ^= 0xFF;
		build::read_package_table(tampered, content_ok);
		CHECK(!content_ok);
		std::filesystem::remove(file);
	}

	return test::exit_code("build_test");
}
