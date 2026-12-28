#pragma once
#include <array>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <unordered_map>

namespace map_tool::cw
{
	uint64_t name_hash(std::string_view name);

	class tint_table
	{
	public:
		static std::filesystem::path find(const std::filesystem::path& capture);

		bool load(const std::filesystem::path& file, std::string& error);

		const std::array<float, 3>* find_by_name(std::string_view name) const;
		const std::array<float, 3>* find_by_hash(uint64_t hash) const;
		size_t size() const { return tints_.size(); }

	private:
		std::unordered_map<uint64_t, std::array<float, 3>> tints_;
	};
}
