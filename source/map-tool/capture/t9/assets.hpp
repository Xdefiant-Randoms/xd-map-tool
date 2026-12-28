#pragma once
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "capture/game_process.hpp"

namespace map_tool::capture::t9
{
	constexpr uint64_t k_pool_table_rva = 0x123E2E70;
	constexpr uint64_t k_hash60 = 0x0FFFFFFFFFFFFFFFull;

	enum asset_type : uint32_t
	{
		xmodel = 0x06,
		material = 0x0A,
		image = 0x10,
		clip_map = 0x18,
		gfx_map = 0x1B,
		entitylist = 0x8E,
		districts = 0xAB,
		terraingfx = 0xB1,
	};

	uint64_t fnv1a64(std::string_view name);

	template <typename T>
	T at(const std::vector<uint8_t>& b, size_t o)
	{
		T v{};
		if (o + sizeof(T) <= b.size())
		{
			std::memcpy(&v, b.data() + o, sizeof(T));
		}
		return v;
	}

	inline bool is_pointer(uint64_t p) { return game_process::looks_like_pointer(p); }

	struct pool
	{
		uint64_t base = 0;
		uint32_t item_size = 0, capacity = 0;
		std::vector<uint64_t> live;
	};
	bool read_pool(game_process& game, asset_type type, uint32_t expected_item_size, pool& out, std::string& error);
	bool first_asset(game_process& game, asset_type type, uint32_t expected_item_size, std::vector<uint8_t>& out, uint64_t& address, std::string& error);

	std::string read_string(game_process& game, uint64_t address, size_t limit = 256);

	class asset_names
	{
	public:
		size_t load(const std::filesystem::path& folder);
		size_t size() const { return names_.size(); }
		bool known(uint64_t hash) const { return names_.count(hash & k_hash60) != 0; }
		std::string model(uint64_t hash) const { return name(hash, "xmodel_"); }
		std::string material(uint64_t hash) const { return name(hash, "xmaterial_"); }
		std::string image(uint64_t hash) const { return name(hash, "ximage_"); }

	private:
		std::string name(uint64_t hash, const char* prefix) const;
		std::unordered_map<uint64_t, std::string> names_;
	};
}
