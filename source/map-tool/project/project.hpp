#pragma once
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include <rapidjson/document.h>

namespace map_tool::project
{
	inline constexpr uint32_t k_version = 1;

	std::vector<uint8_t> encode(const rapidjson::Value& value);
	bool decode(const std::vector<uint8_t>& bytes, rapidjson::Document& out);

	bool save(const std::filesystem::path& file, const rapidjson::Value& value, std::string& error);
	bool load(const std::filesystem::path& file, rapidjson::Document& out, std::string& error);

	void make_default(rapidjson::Document& out, const std::string& pack, const std::string& map);
}
