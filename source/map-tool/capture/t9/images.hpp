#pragma once
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include "capture/game_process.hpp"
#include "capture/t9/xpak.hpp"

namespace map_tool::capture::t9
{
	constexpr uint32_t k_image_size = 208;

	struct image_info
	{
		uint64_t address = 0;
		uint64_t hash = 0;
		uint64_t pixels = 0, entries = 0, embedded_pixels = 0;
		uint32_t flags = 0, chain_bytes = 0, format = 0;
		uint16_t width = 0, height = 0, depth = 1;
		uint8_t streams = 0;
	};

	struct mip
	{
		uint32_t format = 0, width = 0, height = 0, depth = 1, level = 0;
		std::vector<uint8_t> bytes;
	};

	bool read_image(game_process& game, uint64_t address, image_info& out);
	uint64_t mip_bytes(uint32_t format, uint32_t width, uint32_t height, uint32_t depth = 1);
	bool is_block_compressed(uint32_t format);
	bool mip_chain(game_process& game, const xpak_set& packs, const image_info& image, std::vector<mip>& levels, std::string& error);
	bool top_mip(game_process& game, const xpak_set& packs, const image_info& image, mip& out, std::string& error);

	bool decode_rgba8(const mip& image, std::vector<uint8_t>& rgba);

	bool write_image(const std::filesystem::path& stem, const std::vector<mip>& levels, std::filesystem::path& written, std::string& error);
	bool write_image(const std::filesystem::path& stem, const mip& image, std::filesystem::path& written, std::string& error);
	bool write_dds(const std::filesystem::path& file, const std::vector<mip>& levels, std::string& error);
	bool write_dds(const std::filesystem::path& file, const mip& image, std::string& error);
}
