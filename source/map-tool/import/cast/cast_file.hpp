#pragma once
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include "import/cod4/raw_assets.hpp"

namespace map_tool::cast
{
	enum class units
	{
		inches,
		centimetres,
		metres,
	};

	struct material
	{
		std::string name;
		std::string albedo;
		std::string normal;
		std::string specular;
	};

	struct file
	{
		std::vector<cod4::model_mesh> meshes;
		std::vector<material> materials;
		std::string author;
		std::string up = "z";
	};

	bool load(const std::filesystem::path& path, units source_units, file& out, std::string& error);
	bool parse(const std::vector<uint8_t>& bytes, units source_units, file& out, std::string& error);
}
