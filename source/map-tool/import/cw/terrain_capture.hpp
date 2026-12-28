#pragma once
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace map_tool::cw
{
	struct terrain_mapping
	{
		double origin_x = 0, origin_y = 0, cell = 0;
		int cells_w = 0, cells_h = 0;
		std::filesystem::path colour_dds;
		double max_x() const { return origin_x + cell * cells_w; }
		double max_y() const { return origin_y + cell * cells_h; }
	};

	class terrain_capture
	{
	public:
		static std::filesystem::path find(const std::filesystem::path& capture);

		bool load(const std::filesystem::path& folder, std::string& error);

		double height(double x, double y) const;

		const std::vector<terrain_mapping>& mappings() const { return mappings_; }
		const terrain_mapping& whole() const { return mappings_.front(); }
		const terrain_mapping& finest() const;

		static bool colour_to_png(const std::filesystem::path& dds, const std::filesystem::path& out, std::string& error);

		static bool load_colour(const terrain_mapping& mapping, std::vector<uint8_t>& bgr, int& width, int& height);

	private:
		std::vector<uint16_t> heights_;
		int size_ = 0;
		double origin_x_ = 0, origin_y_ = 0, spacing_ = 0;
		double bias_ = 0, range_ = 0, z_offset_ = 0;
		std::vector<terrain_mapping> mappings_;
	};
}
