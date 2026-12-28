#include "test_util.hpp"

#include <cstring>
#include <filesystem>

#include "import/cast/cast_file.hpp"

using namespace map_tool;

namespace
{
	struct builder
	{
		std::vector<uint8_t> out;
		void raw(const void* p, size_t n) { out.insert(out.end(), static_cast<const uint8_t*>(p), static_cast<const uint8_t*>(p) + n); }
		void u16(uint16_t v) { raw(&v, 2); }
		void u32(uint32_t v) { raw(&v, 4); }
		void u64(uint64_t v) { raw(&v, 8); }
	};

	std::vector<uint8_t> prop(const char t0, const char t1, const std::string& name, const uint32_t count, const void* data, size_t bytes)
	{
		builder b;
		b.out.push_back(static_cast<uint8_t>(t0));
		b.out.push_back(static_cast<uint8_t>(t1));
		b.u16(static_cast<uint16_t>(name.size()));
		b.u32(count);
		b.raw(name.data(), name.size());
		b.raw(data, bytes);
		return b.out;
	}

	std::vector<uint8_t> node(const char* id, uint64_t hash, const std::vector<std::vector<uint8_t>>& props, const std::vector<std::vector<uint8_t>>& children)
	{
		size_t size = 24;
		for (const auto& p : props) size += p.size();
		for (const auto& c : children) size += c.size();
		builder b;
		b.raw(id, 4);
		b.u32(static_cast<uint32_t>(size));
		b.u64(hash);
		b.u32(static_cast<uint32_t>(props.size()));
		b.u32(static_cast<uint32_t>(children.size()));
		for (const auto& p : props) b.raw(p.data(), p.size());
		for (const auto& c : children) b.raw(c.data(), c.size());
		return b.out;
	}

	std::vector<uint8_t> str(const std::string& name, const std::string& value)
	{
		std::string v = value;
		v.push_back('\0');
		return prop('s', 0, name, 1, v.data(), v.size());
	}
}

int main()
{
	const float vp[] = {0, 0, 0, 254, 0, 0, 0, 254, 0};
	const float vn[] = {0, 0, 1, 0, 0, 1, 0, 0, 1};
	const float uv[] = {0, 0, 1, 0, 0, 1};
	const uint8_t faces[] = {0, 1, 2, 0, 0, 1};
	const uint64_t file_hash = 7, matl_hash = 5;

	const auto file_node = node("file", file_hash, {str("p", "images/crate_c.png")}, {});
	const auto matl = node("matl", matl_hash, {str("n", "crate_mtl"), str("t", "pbr"), prop('l', 0, "albedo", 1, &file_hash, 8)}, {file_node});
	const auto mesh = node("mesh", 9, {prop('3', 'v', "vp", 3, vp, sizeof(vp)), prop('3', 'v', "vn", 3, vn, sizeof(vn)),
	                                   prop('2', 'v', "u0", 3, uv, sizeof(uv)), prop('b', 0, "f", 6, faces, sizeof(faces)),
	                                   prop('l', 0, "m", 1, &matl_hash, 8)}, {});
	const auto modl = node("modl", 2, {}, {matl, mesh});
	const auto meta = node("meta", 3, {str("a", "test"), str("up", "z")}, {});
	const auto root = node("root", 1, {}, {meta, modl});

	builder file;
	file.raw("cast", 4);
	file.u32(1);
	file.u32(1);
	file.u32(0);
	file.raw(root.data(), root.size());

	cast::file parsed;
	std::string error;
	CHECK(cast::parse(file.out, cast::units::centimetres, parsed, error));
	CHECK(error.empty());
	CHECK(parsed.meshes.size() == 1);
	CHECK(parsed.materials.size() == 1 && parsed.materials[0].albedo == "images/crate_c.png");
	if (!parsed.meshes.empty())
	{
		const auto& m = parsed.meshes[0];
		CHECK(m.material == "crate_mtl");
		CHECK(m.indices.size() == 3);
		CHECK(test::near(m.positions[3], 100.0));
		CHECK(m.uvs.size() == 6 && test::near(m.uvs[2], 1.0));
	}
	CHECK(!cast::parse({'n', 'o', 'p', 'e'}, cast::units::inches, parsed, error));

	const std::filesystem::path hunter = "../xd-server/Dumps/exported_files/models";
	int checked = 0;
	if (std::filesystem::exists(hunter))
	{
		for (const auto& entry : std::filesystem::recursive_directory_iterator(hunter))
		{
			if (entry.path().extension() != ".cast" || entry.file_size() > 4 * 1024 * 1024)
			{
				continue;
			}
			cast::file real;
			const bool ok = cast::load(entry.path(), cast::units::centimetres, real, error);
			if (!ok)
			{
				std::printf("failed %s: %s\n", entry.path().string().c_str(), error.c_str());
			}
			CHECK(ok);
			if (++checked >= 40)
			{
				break;
			}
		}
		std::printf("parsed %d real Hunter casts\n", checked);
	}
	return test::exit_code("cast_test");
}
