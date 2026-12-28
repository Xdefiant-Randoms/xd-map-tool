#pragma once
#include <cstdint>
#include <filesystem>
#include <vector>

namespace map_tool::render
{
	struct rgba_image
	{
		uint32_t width = 0, height = 0;
		std::vector<uint8_t> pixels;
	};

	bool decode_image(const std::filesystem::path& file, uint32_t max_size, rgba_image& out);

	struct compressed_image
	{
		uint32_t dxgi = 0;
		uint32_t width = 0, height = 0;
		std::vector<std::vector<uint8_t>> levels;
	};

	bool load_dds(const std::filesystem::path& file, uint32_t max_size, compressed_image& out);
}
