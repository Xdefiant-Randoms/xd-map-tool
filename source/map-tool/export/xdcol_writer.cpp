#include "export/xdcol_writer.hpp"

#include <cstring>
#include <format>
#include <fstream>
#include <unordered_map>

namespace map_tool::xdcol
{
	namespace
	{
		void put_u32(std::vector<uint8_t>& out, const uint32_t value)
		{
			for (int i = 0; i < 4; ++i)
			{
				out.push_back(static_cast<uint8_t>(value >> (i * 8)));
			}
		}

		uint32_t float_bits(const double value)
		{
			const auto f = static_cast<float>(value);
			uint32_t bits = 0;
			std::memcpy(&bits, &f, sizeof(bits));
			return bits;
		}

		void put_vec3(std::vector<uint8_t>& out, const vec3& v)
		{
			put_u32(out, float_bits(v.x));
			put_u32(out, float_bits(v.y));
			put_u32(out, float_bits(v.z));
		}

		int hex_value(const char c)
		{
			if (c >= '0' && c <= '9')
			{
				return c - '0';
			}
			if (c >= 'a' && c <= 'f')
			{
				return c - 'a' + 10;
			}
			if (c >= 'A' && c <= 'F')
			{
				return c - 'A' + 10;
			}
			return -1;
		}

		struct weld_key
		{
			uint32_t x, y, z;
			bool operator==(const weld_key&) const = default;
		};

		struct weld_hash
		{
			size_t operator()(const weld_key& k) const
			{
				return (static_cast<size_t>(k.x) * 73856093u) ^ (static_cast<size_t>(k.y) * 19349663u) ^ (static_cast<size_t>(k.z) * 83492791u);
			}
		};
	}

	bool parse_uid(const std::string& hex, std::array<uint8_t, 16>& out)
	{
		if (hex.size() != 32)
		{
			return false;
		}
		for (size_t i = 0; i < 16; ++i)
		{
			const int hi = hex_value(hex[i * 2]);
			const int lo = hex_value(hex[i * 2 + 1]);
			if (hi < 0 || lo < 0)
			{
				return false;
			}
			out[i] = static_cast<uint8_t>(hi * 16 + lo);
		}
		return true;
	}

	world_mesh to_world(const scene::collision_mesh& mesh, const xd_space::placement& place)
	{
		world_mesh out;
		out.vertices.reserve(mesh.vertices.size());
		for (const auto& v : mesh.vertices)
		{
			out.vertices.push_back(xd_space::to_xd(v, place));
		}
		out.indices = mesh.indices;
		out.flags = mesh.flags;
		return out;
	}

	std::vector<uint8_t> encode_world(const world_mesh& mesh, const std::array<uint8_t, 16>& map_uid)
	{
		std::vector<vec3> vertices;
		std::vector<uint32_t> indices;
		std::vector<uint8_t> flags;
		std::unordered_map<weld_key, uint32_t, weld_hash> welded;
		vec3 lo{1e30, 1e30, 1e30}, hi{-1e30, -1e30, -1e30};
		const auto weld = [&](const vec3& p)
		{
			const weld_key key{float_bits(p.x), float_bits(p.y), float_bits(p.z)};
			const auto [it, inserted] = welded.emplace(key, static_cast<uint32_t>(vertices.size()));
			if (inserted)
			{
				vertices.push_back(p);
				lo = vmin(lo, p);
				hi = vmax(hi, p);
			}
			return it->second;
		};
		for (size_t t = 0; t < mesh.flags.size(); ++t)
		{
			if (!mesh.flags[t])
			{
				continue;
			}
			for (int k = 0; k < 3; ++k)
			{
				indices.push_back(weld(mesh.vertices[mesh.indices[t * 3 + k]]));
			}
			flags.push_back(mesh.flags[t]);
		}
		if (vertices.empty())
		{
			lo = hi = vec3{};
		}

		const auto triangle_count = static_cast<uint32_t>(flags.size());
		std::vector<uint8_t> out;
		out.reserve(56 + vertices.size() * 12 + triangle_count * 13 + 4);
		out.insert(out.end(), {'X', 'D', 'C', 'L'});
		put_u32(out, k_version);
		out.insert(out.end(), map_uid.begin(), map_uid.end());
		put_vec3(out, lo);
		put_vec3(out, hi);
		put_u32(out, static_cast<uint32_t>(vertices.size()));
		put_u32(out, triangle_count);
		for (const auto& v : vertices)
		{
			put_vec3(out, v);
		}
		for (const uint32_t i : indices)
		{
			put_u32(out, i);
		}
		out.insert(out.end(), flags.begin(), flags.end());
		while (out.size() % 4 != 0)
		{
			out.push_back(0);
		}
		return out;
	}

	std::vector<uint8_t> encode(const scene::collision_mesh& mesh, const std::array<uint8_t, 16>& map_uid,
	                            const xd_space::placement& place)
	{
		return encode_world(to_world(mesh, place), map_uid);
	}

	bool write(const std::filesystem::path& file, const std::vector<uint8_t>& bytes, std::string& error)
	{
		std::error_code ignored;
		std::filesystem::create_directories(file.parent_path(), ignored);
		std::ofstream stream(file, std::ios::binary | std::ios::trunc);
		if (!stream)
		{
			error = std::format("cannot write {}", file.string());
			return false;
		}
		stream.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
		return stream.good();
	}
}
