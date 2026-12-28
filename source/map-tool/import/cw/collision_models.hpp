#pragma once
#include <cstdint>
#include <filesystem>
#include <string>
#include <unordered_map>
#include <vector>

namespace map_tool::cw
{
	struct model_collision
	{
		std::vector<float> triangles;
		std::vector<uint8_t> flags;
	};

	class collision_models
	{
	public:
		static std::filesystem::path find(const std::filesystem::path& capture);

		bool load(const std::filesystem::path& file, std::string& error);

		const model_collision* find_model(const std::string& name) const;
		size_t size() const { return models_.size(); }

	private:
		std::unordered_map<std::string, model_collision> models_;
	};
}
