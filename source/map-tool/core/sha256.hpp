#pragma once
#include <array>
#include <cstdint>
#include <span>
#include <string>

namespace map_tool
{
	using sha256_digest = std::array<uint8_t, 32>;

	sha256_digest sha256(std::span<const uint8_t> data);
	std::string to_hex(std::span<const uint8_t> bytes);
}
