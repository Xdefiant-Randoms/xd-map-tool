#include "capture/t9/assets.hpp"

#include <cctype>
#include <format>
#include <fstream>
#include <set>

namespace map_tool::capture::t9
{
	uint64_t fnv1a64(const std::string_view name)
	{
		uint64_t h = 0xCBF29CE484222325ull;
		for (const char c : name)
		{
			h ^= static_cast<uint8_t>(std::tolower(static_cast<unsigned char>(c)));
			h *= 0x100000001B3ull;
		}
		return h;
	}

	bool read_pool(game_process& game, const asset_type type, const uint32_t expected_item_size, pool& out, std::string& error)
	{
		out = {};
		const auto d = game.read_bytes(game.base() + k_pool_table_rva + uint64_t(type) * 0x20, 32);
		if (d.size() != 32)
		{
			error = "cannot read the asset pool table - is this Black Ops Cold War?";
			return false;
		}
		out.base = at<uint64_t>(d, 0);
		out.item_size = at<uint32_t>(d, 8);
		out.capacity = at<uint32_t>(d, 12);
		const uint64_t free_head = at<uint64_t>(d, 24);
		if (out.item_size != expected_item_size || out.capacity == 0 || out.capacity > 0x100000 || !is_pointer(out.base))
		{
			error = std::format("asset pool {:#x} does not match this build (item size {}, expected {})", uint32_t(type), out.item_size, expected_item_size);
			return false;
		}
		const uint64_t end = out.base + uint64_t(out.capacity) * out.item_size;
		std::set<uint64_t> free;
		for (uint64_t node = free_head; node >= out.base && node < end && free.size() <= out.capacity;)
		{
			if (!free.insert(node).second)
			{
				break;
			}
			node = game.u64(node).value_or(0);
		}
		for (uint32_t slot = 0; slot < out.capacity; ++slot)
		{
			const uint64_t address = out.base + uint64_t(slot) * out.item_size;
			if (!free.count(address))
			{
				out.live.push_back(address);
			}
		}
		return true;
	}

	bool first_asset(game_process& game, const asset_type type, const uint32_t expected_item_size, std::vector<uint8_t>& out, uint64_t& address, std::string& error)
	{
		pool p;
		if (!read_pool(game, type, expected_item_size, p, error))
		{
			return false;
		}
		for (const uint64_t slot : p.live)
		{
			out = game.read_bytes(slot, p.item_size);
			if (out.size() == p.item_size && at<uint64_t>(out, 0) != 0)
			{
				address = slot;
				return true;
			}
		}
		error = std::format("no asset of type {:#x} is loaded - is a map loaded?", uint32_t(type));
		return false;
	}

	std::string read_string(game_process& game, const uint64_t address, const size_t limit)
	{
		std::string out;
		if (!is_pointer(address))
		{
			return out;
		}
		for (uint64_t p = address; out.size() < limit;)
		{
			const size_t span = std::min<size_t>(limit - out.size(), 0x1000 - (p & 0xFFF));
			const auto bytes = game.read_bytes(p, span);
			if (bytes.empty())
			{
				break;
			}
			for (const uint8_t c : bytes)
			{
				if (!c)
				{
					return out;
				}
				out.push_back(static_cast<char>(c));
			}
			p += span;
		}
		return out;
	}

	size_t asset_names::load(const std::filesystem::path& folder)
	{
		std::error_code error;
		for (const auto& item : std::filesystem::directory_iterator(folder, error))
		{
			if (item.path().extension() != ".txt")
			{
				continue;
			}
			std::ifstream stream(item.path());
			for (std::string line; std::getline(stream, line);)
			{
				while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t'))
				{
					line.pop_back();
				}
				if (!line.empty() && line.front() != '#')
				{
					names_.emplace(fnv1a64(line) & k_hash60, line);
				}
			}
		}
		return names_.size();
	}

	std::string asset_names::name(const uint64_t hash, const char* prefix) const
	{
		const auto it = names_.find(hash & k_hash60);
		return it != names_.end() ? it->second : std::format("{}{:x}", prefix, hash & k_hash60);
	}
}
