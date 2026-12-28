#include "import/cod4/tool_materials.hpp"

#include <array>
#include <cctype>
#include <string>

namespace map_tool::cod4
{
	namespace
	{
		struct prefix_rule
		{
			std::string_view prefix;
			bool exact = false;
			surface_rule rule;
		};

		constexpr surface_rule k_hidden_solid{false, true, true, false};
		constexpr surface_rule k_player_clip{false, false, true, false};
		constexpr surface_rule k_weapon_clip{false, true, false, false};
		constexpr surface_rule k_nothing{false, false, false, false};
		constexpr surface_rule k_sky{false, true, true, true};

		constexpr std::array k_rules = {
		    prefix_rule{"clip_missile", false, k_weapon_clip},
		    prefix_rule{"clip_weap", false, k_weapon_clip},
		    prefix_rule{"clip_full", false, k_hidden_solid},
		    prefix_rule{"clip_vehicle", false, k_hidden_solid},
		    prefix_rule{"clip", false, k_player_clip},
		    prefix_rule{"ladder", false, k_player_clip},
		    prefix_rule{"caulk", false, k_hidden_solid},
		    prefix_rule{"nodraw_decal", true, k_nothing},
		    prefix_rule{"nodraw_notsolid", true, k_nothing},
		    prefix_rule{"nodraw", false, k_hidden_solid},
		    prefix_rule{"sky", false, k_sky},
		    prefix_rule{"trigger", false, k_nothing},
		    prefix_rule{"hint", false, k_nothing},
		    prefix_rule{"skip", true, k_nothing},
		    prefix_rule{"origin", true, k_nothing},
		    prefix_rule{"portal", false, k_nothing},
		    prefix_rule{"mantle_", false, k_nothing},
		    prefix_rule{"lightgrid_volume", true, k_nothing},
		    prefix_rule{"volume_", false, k_nothing},
		    prefix_rule{"reflection_probe", false, k_nothing},
		};

		std::string lower(const std::string_view text)
		{
			std::string out(text);
			for (char& c : out)
			{
				c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
			}
			return out;
		}
	}

	surface_rule classify_surface(const std::string_view material, const std::string_view contents)
	{
		const auto name = lower(material);
		surface_rule rule;
		for (const auto& candidate : k_rules)
		{
			const bool match = candidate.exact ? name == candidate.prefix : name.rfind(candidate.prefix, 0) == 0;
			if (match)
			{
				rule = candidate.rule;
				break;
			}
		}

		const auto flags = lower(contents);
		if (flags == "noncolliding")
		{
			rule.blocks_bullets = false;
			rule.blocks_players = false;
		}
		else if (flags == "weaponclip")
		{
			rule.blocks_players = false;
		}
		else if (flags == "playerclip")
		{
			rule.blocks_bullets = false;
		}
		return rule;
	}
}
