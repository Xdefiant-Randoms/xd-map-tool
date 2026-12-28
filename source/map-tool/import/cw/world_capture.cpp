#include "import/cw/world_capture.hpp"

#include <cstring>
#include <format>
#include <fstream>

#include <rapidjson/document.h>

#include "import/cw/tint_table.hpp"

namespace map_tool::cw
{
	namespace
	{
		constexpr size_t k_surface_size = 96;
		constexpr size_t k_vertex_size = 20;
		constexpr uint32_t k_colour_map = 0xA0AB1041, k_normal_map = 0x59D30D0F, k_tint_mask = 0x199A03D3, k_alpha_mask = 0x0A301628, k_reveal_mask = 0x34D849D5, k_gloss_map = 0xE9817F0D, k_ao_map = 0x07176BF2;

		std::vector<uint8_t> read_file(const std::filesystem::path& file)
		{
			std::ifstream stream(file, std::ios::binary);
			return {std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
		}

		template <typename T>
		T at(const std::vector<uint8_t>& bytes, size_t offset)
		{
			T value{};
			if (offset + sizeof(T) <= bytes.size())
			{
				std::memcpy(&value, bytes.data() + offset, sizeof(T));
			}
			return value;
		}

		uint64_t hex(const char* text)
		{
			try
			{
				return std::stoull(text, nullptr, 16);
			}
			catch (...)
			{
				return 0;
			}
		}
	}

	std::filesystem::path world_capture::find(const std::filesystem::path& capture)
	{
		std::error_code error;
		const auto folder = capture / "world";
		return std::filesystem::is_regular_file(folder / "surfaces.bin", error) && std::filesystem::is_regular_file(folder / "draw_pos.bin", error) ? folder : std::filesystem::path{};
	}

	bool world_capture::load(const std::filesystem::path& folder, std::string& error)
	{
		const auto header = read_file(folder / "header.bin");
		const auto surfaces = read_file(folder / "surfaces.bin");
		const auto positions = read_file(folder / "draw_pos.bin");
		vertex_data_ = read_file(folder / "draw_nonpos.bin");
		const auto indices = read_file(folder / "draw_idx.bin");
		const uint32_t static_count = at<uint32_t>(header, 0x1BC);
		const uint32_t opaque_end = at<uint32_t>(header, 0x1C4);
		const size_t vertex_count = positions.size() / 12;
		if (header.size() < 0x200 || static_count == 0 || surfaces.size() < static_count * k_surface_size || vertex_data_.size() != vertex_count * k_vertex_size)
		{
			error = "world capture is incomplete (header, surfaces or vertex buffers)";
			return false;
		}
		positions_.resize(vertex_count * 3);
		std::memcpy(positions_.data(), positions.data(), positions_.size() * 4);
		indices_.resize(indices.size() / 2);
		std::memcpy(indices_.data(), indices.data(), indices_.size() * 2);

		surfaces_.clear();
		for (uint32_t i = 0; i < static_count; ++i)
		{
			const size_t r = i * k_surface_size;
			world_surface s;
			s.first_vertex = at<uint32_t>(surfaces, r + 12);
			s.vertex_count = at<uint16_t>(surfaces, r + 36);
			s.triangle_count = at<uint16_t>(surfaces, r + 38);
			s.first_index = at<uint32_t>(surfaces, r + 40);
			s.material = at<uint64_t>(surfaces, r + 72);
			s.decal = i >= opaque_end;
			if (s.triangle_count == 0 || s.first_vertex + s.vertex_count > vertex_count || s.first_index + s.triangle_count * 3ull > indices_.size())
			{
				continue;
			}
			surfaces_.push_back(s);
		}

		std::unordered_map<uint64_t, std::filesystem::path> images;
		std::error_code dir_error;
		for (auto it = std::filesystem::recursive_directory_iterator(folder / "images", dir_error); !dir_error && it != std::filesystem::recursive_directory_iterator(); it.increment(dir_error))
		{
			if (it->path().extension() == ".png")
			{
				const auto stem = it->path().stem().string();
				images[stem.rfind("ximage_", 0) == 0 ? hex(stem.c_str() + 7) : name_hash(stem)] = it->path();
			}
		}

		const auto text = read_file(folder / "materials.json");
		std::string storage(text.begin(), text.end());
		rapidjson::Document doc;
		doc.ParseInsitu(storage.data());
		if (doc.HasParseError() || !doc.IsObject())
		{
			error = "world capture materials.json is not readable";
			return false;
		}
		for (const auto& [key, value] : doc.GetObject())
		{
			if (!value.IsObject())
			{
				continue;
			}
			world_material m;
			if (const auto h = value.FindMember("name_hash"); h != value.MemberEnd() && h->value.IsString())
			{
				m.name_hash = hex(h->value.GetString());
			}
			if (const auto list = value.FindMember("images"); list != value.MemberEnd() && list->value.IsArray())
			{
				for (const auto& image : list->value.GetArray())
				{
					if (!image.IsObject() || !image.HasMember("semantic") || !image.HasMember("image_hash"))
					{
						continue;
					}
					const auto semantic = static_cast<uint32_t>(hex(image["semantic"].GetString()));
					const auto found = images.find(hex(image["image_hash"].GetString()) & 0x0FFFFFFFFFFFFFFFull);
					if (found == images.end())
					{
						continue;
					}
					if (semantic == k_colour_map)
					{
						m.colour = found->second;
					}
					else if (semantic == k_normal_map)
					{
						m.normal = found->second;
					}
					else if (semantic == k_tint_mask)
					{
						m.tint_mask = found->second;
					}
					else if (semantic == k_alpha_mask)
					{
						m.alpha_mask = found->second;
					}
					else if (semantic == k_reveal_mask)
					{
						m.reveal_mask = found->second;
					}
					else if (semantic == k_gloss_map)
					{
						m.gloss = found->second;
					}
					else if (semantic == k_ao_map)
					{
						m.ao = found->second;
					}
				}
			}
			materials_[hex(key.GetString())] = std::move(m);
		}
		if (surfaces_.empty())
		{
			error = "world capture has no usable surfaces";
			return false;
		}
		return true;
	}

	const world_material* world_capture::material(const uint64_t key) const
	{
		const auto it = materials_.find(key);
		return it == materials_.end() ? nullptr : &it->second;
	}

	vec3 world_capture::position(const uint32_t vertex) const
	{
		const float* p = &positions_[vertex * 3ull];
		return {p[0], p[1], p[2]};
	}

	vec3 world_capture::normal(const uint32_t vertex) const
	{
		uint32_t packed;
		std::memcpy(&packed, &vertex_data_[vertex * k_vertex_size + 12], 4);
		const auto unpack = [&](int shift) { return ((packed >> shift) & 1023) / 511.0 - 512.0 / 511.0; };
		return normalize(vec3{unpack(0), unpack(10), unpack(20)});
	}

	vec2 world_capture::uv(const uint32_t vertex) const
	{
		float uv[2];
		std::memcpy(uv, &vertex_data_[vertex * k_vertex_size + 4], 8);
		return {uv[0], uv[1]};
	}
}
