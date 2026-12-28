#include "import/cw/collision_models.hpp"

#include <cctype>
#include <cstring>
#include <fstream>

namespace map_tool::cw
{
	namespace
	{
		std::string lower(std::string text)
		{
			for (char& c : text)
			{
				c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
			}
			return text;
		}
	}

	std::filesystem::path collision_models::find(const std::filesystem::path& capture)
	{
		std::error_code error;
		const auto file = capture / "collision" / "models.bin";
		return std::filesystem::is_regular_file(file, error) ? file : std::filesystem::path{};
	}

	bool collision_models::load(const std::filesystem::path& file, std::string& error)
	{
		models_.clear();
		std::ifstream stream(file, std::ios::binary);
		const std::vector<uint8_t> bytes{std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
		size_t at = 0;
		const auto take = [&](void* out, size_t size)
		{
			if (at + size > bytes.size())
			{
				return false;
			}
			std::memcpy(out, bytes.data() + at, size);
			at += size;
			return true;
		};
		char magic[4];
		uint32_t version = 0, count = 0;
		if (!take(magic, 4) || std::memcmp(magic, "CWCM", 4) != 0 || !take(&version, 4) || version != 1 || !take(&count, 4))
		{
			error = file.string() + " is not a CWCM v1 collision file";
			return false;
		}
		for (uint32_t i = 0; i < count; ++i)
		{
			uint16_t name_size = 0;
			uint32_t triangles = 0;
			std::string name;
			if (!take(&name_size, 2))
			{
				error = "truncated collision file";
				return false;
			}
			name.resize(name_size);
			model_collision model;
			if (!take(name.data(), name_size) || !take(&triangles, 4))
			{
				error = "truncated collision file";
				return false;
			}
			model.triangles.resize(triangles * 9ull);
			model.flags.resize(triangles);
			if (!take(model.triangles.data(), model.triangles.size() * 4) || !take(model.flags.data(), triangles))
			{
				error = "truncated collision file";
				return false;
			}
			models_[lower(name)] = std::move(model);
		}
		return true;
	}

	const model_collision* collision_models::find_model(const std::string& name) const
	{
		const auto it = models_.find(lower(name));
		return it == models_.end() ? nullptr : &it->second;
	}
}
