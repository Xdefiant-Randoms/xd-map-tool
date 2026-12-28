#include "import/cw/tint_table.hpp"

#include <cctype>
#include <cmath>
#include <fstream>

#include <rapidjson/document.h>

namespace map_tool::cw
{
	uint64_t name_hash(std::string_view name)
	{
		uint64_t h = 0xCBF29CE484222325ull;
		for (const char c : name)
		{
			h ^= static_cast<uint8_t>(std::tolower(static_cast<unsigned char>(c)));
			h *= 0x100000001B3ull;
		}
		return h & 0x0FFFFFFFFFFFFFFFull;
	}

	std::filesystem::path tint_table::find(const std::filesystem::path& capture)
	{
		std::filesystem::path best;
		std::filesystem::file_time_type best_time{};
		std::error_code error;
		for (auto it = std::filesystem::recursive_directory_iterator(capture / "tints", error); !error && it != std::filesystem::recursive_directory_iterator(); it.increment(error))
		{
			std::error_code item_error;
			if (it->path().filename() != "materials.jsonl" || !it->is_regular_file(item_error))
			{
				continue;
			}
			const auto time = std::filesystem::last_write_time(it->path(), item_error);
			if (best.empty() || time > best_time)
			{
				best = it->path();
				best_time = time;
			}
		}
		return best;
	}

	bool tint_table::load(const std::filesystem::path& file, std::string& error)
	{
		tints_.clear();
		std::ifstream stream(file, std::ios::binary);
		if (!stream)
		{
			error = "cannot open " + file.string();
			return false;
		}
		std::string line;
		while (std::getline(stream, line))
		{
			if (line.find("\"colorTint\": [") == std::string::npos && line.find("\"colorTint\":[") == std::string::npos)
			{
				continue;
			}
			rapidjson::Document doc;
			doc.ParseInsitu(line.data());
			if (doc.HasParseError() || !doc.IsObject())
			{
				continue;
			}
			const auto hash = doc.FindMember("name_hash");
			const auto tint = doc.FindMember("colorTint");
			if (hash == doc.MemberEnd() || !hash->value.IsString() || tint == doc.MemberEnd() || !tint->value.IsArray() || tint->value.Size() < 3)
			{
				continue;
			}
			std::array<float, 3> rgb{};
			bool ok = true;
			for (rapidjson::SizeType i = 0; i < 3; ++i)
			{
				ok = ok && tint->value[i].IsNumber() && std::isfinite(tint->value[i].GetDouble());
				rgb[i] = ok ? static_cast<float>(tint->value[i].GetDouble()) : 1.0f;
			}
			if (ok)
			{
				tints_[std::stoull(hash->value.GetString(), nullptr, 16) & 0x0FFFFFFFFFFFFFFFull] = rgb;
			}
		}
		if (tints_.empty())
		{
			error = "no tints in " + file.string();
			return false;
		}
		return true;
	}

	const std::array<float, 3>* tint_table::find_by_hash(const uint64_t hash) const
	{
		const auto it = tints_.find(hash & 0x0FFFFFFFFFFFFFFFull);
		return it == tints_.end() ? nullptr : &it->second;
	}

	const std::array<float, 3>* tint_table::find_by_name(std::string_view name) const
	{
		if (name.rfind("xmaterial_", 0) == 0)
		{
			try
			{
				return find_by_hash(std::stoull(std::string(name.substr(10)), nullptr, 16));
			}
			catch (...)
			{
				return nullptr;
			}
		}
		if (const auto* found = find_by_hash(name_hash(name)))
		{
			return found;
		}
		return name.rfind("mc/", 0) == 0 ? nullptr : find_by_hash(name_hash("mc/" + std::string(name)));
	}
}
