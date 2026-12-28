#pragma once
#include <cstdint>
#include <string_view>

namespace map_tool::cod4
{
	struct surface_rule
	{
		bool render = true;
		bool blocks_bullets = true;
		bool blocks_players = true;
		bool sky = false;
	};

	surface_rule classify_surface(std::string_view material, std::string_view contents);
}
