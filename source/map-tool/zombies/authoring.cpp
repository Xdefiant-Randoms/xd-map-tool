#include "zombies/authoring.hpp"
#include "export/map_build.hpp"
#include <cmath>
#include <algorithm>
#include <limits>
#include <set>

namespace map_tool::zombies
{
	namespace
	{
		const rapidjson::Value* member(const rapidjson::Value& value, const char* key)
		{
			if (!value.IsObject())
			{
				return nullptr;
			}
			const auto it = value.FindMember(key);
			return it == value.MemberEnd() ? nullptr : &it->value;
		}

		uint32_t integer(const rapidjson::Value& value, const char* key, uint32_t fallback)
		{
			const auto* item = member(value, key);
			return !item ? fallback : item->IsUint() ? item->GetUint() : std::numeric_limits<uint32_t>::max();
		}

		double real(const rapidjson::Value& value, const char* key, double fallback)
		{
			const auto* item = member(value, key);
			return !item ? fallback : item->IsNumber() ? item->GetDouble() : std::numeric_limits<double>::quiet_NaN();
		}

		std::string text(const rapidjson::Value& value, const char* key, const char* fallback = "")
		{
			const auto* item = member(value, key);
			return item && item->IsString() ? std::string(item->GetString(), item->GetStringLength()) : fallback;
		}

		vec3 vector(const rapidjson::Value& value, const char* key)
		{
			const auto* item = member(value, key);
			if (!item || !item->IsArray() || item->Size() != 3 || !(*item)[0].IsNumber() || !(*item)[1].IsNumber() ||
			    !(*item)[2].IsNumber())
			{
				return {std::numeric_limits<double>::quiet_NaN(), 0, 0};
			}
			return {(*item)[0].GetDouble(), (*item)[1].GetDouble(), (*item)[2].GetDouble()};
		}

		zscript::content_vector convert(vec3 value)
		{
			return {static_cast<float>(value.x), static_cast<float>(value.y), static_cast<float>(value.z)};
		}
	}

	void make_default(rapidjson::Value& out, rapidjson::Document::AllocatorType& allocator)
	{
		out.SetObject();
		out.AddMember("schema", 1, allocator);
		out.AddMember("enabled", false, allocator);
		out.AddMember("entry", "main", allocator);
		out.AddMember("maxPlayers", 4, allocator);
		out.AddMember("maxAlive", 2, allocator);
		out.AddMember("firstRound", 1, allocator);
		out.AddMember("baseCount", 1, allocator);
		out.AddMember("perRound", 1, allocator);
		out.AddMember("intermission", 3.0, allocator);
		out.AddMember("roundProfile", 0, allocator);
		out.AddMember("meleeDamage", 70, allocator);
		out.AddMember("spawners", rapidjson::Value(rapidjson::kArrayType), allocator);
		out.AddMember("zones", rapidjson::Value(rapidjson::kArrayType), allocator);
		out.AddMember("wall_buys", rapidjson::Value(rapidjson::kArrayType), allocator);
		out.AddMember("mystery_boxes", rapidjson::Value(rapidjson::kArrayType), allocator);
		out.AddMember("scripts", rapidjson::Value(rapidjson::kArrayType), allocator);
	}

	zscript::compile_result compile_scripts(const rapidjson::Value& project)
	{
		zscript::compile_result result;
		const auto issue = [&](std::string message)
		{ result.diagnostics.push_back({{"zombies", 1, 1}, std::move(message)}); };
		const auto* authored = member(project, "zombies");
		if (!authored)
		{
			issue("add Zombies scripts first");
			return result;
		}
		const auto* scripts = member(*authored, "scripts");
		if (!scripts || !scripts->IsArray() || scripts->Empty() || scripts->Size() > 128)
		{
			issue("add 1..128 scripts");
			return result;
		}
		std::vector<zscript::source_file> sources;
		std::set<std::string> names;
		size_t total = 0;
		for (const auto& script : scripts->GetArray())
		{
			const auto name = text(script, "name"), source = text(script, "source");
			total += source.size();
			if (name.empty() || name.size() > 1024 || !names.insert(name).second || source.empty() ||
			    total > 4 * 1024 * 1024)
			{
				issue("scripts need unique names and nonempty source, with at most 4 MiB total");
				return result;
			}
			sources.push_back({name, source});
		}
		const bool gsc = sources.front().name.ends_with(".gsc");
		if (std::any_of(sources.begin(), sources.end(),
		                [&](const auto& source) { return source.name.ends_with(".gsc") != gsc; }))
		{
			issue("do not mix GSC migration modules and zscript sources in one workspace");
			return result;
		}
		if (gsc)
		{
			return zscript::convert_gsc(sources, text(*authored, "gscEntry", sources.front().name.c_str()),
			                            zscript::zombie_native_imports(), text(*authored, "entry", "main"));
		}
		return zscript::compile(sources, zscript::zombie_native_imports(), text(*authored, "entry", "main"));
	}

	authored_content compile_project(const rapidjson::Value& project)
	{
		authored_content result;
		const auto issue = [&](std::string message)
		{ result.diagnostics.push_back({{"zombies", 1, 1}, std::move(message)}); };
		const auto* authored = member(project, "zombies");
		if (!authored)
		{
			return result;
		}
		const auto* enabled = member(*authored, "enabled");
		if (!enabled || (enabled->IsBool() && !enabled->GetBool()))
		{
			return result;
		}
		result.enabled = true;
		if (!enabled->IsBool() || integer(*authored, "schema", 0) != 1)
		{
			issue("unsupported Zombies metadata schema");
			return result;
		}
		result.mode.max_players = integer(*authored, "maxPlayers", 4);
		result.mode.max_alive = integer(*authored, "maxAlive", 2);
		result.mode.first_round = integer(*authored, "firstRound", 1);
		result.mode.base_count = integer(*authored, "baseCount", 1);
		result.mode.per_round = integer(*authored, "perRound", 1);
		result.mode.intermission_seconds = static_cast<float>(real(*authored, "intermission", 3));
		result.mode.profile = static_cast<zscript::round_profile>(integer(*authored, "roundProfile", 0));
		result.mode.melee_damage = integer(*authored, "meleeDamage", 70);
		const auto scale = build::placement_of(project).scale / xd_space::k_inch_to_metre;
		const auto yaw = build::placement_of(project).yaw_deg + 90;
		for (const char* key : {"spawners", "zones"})
		{
			const auto* items = member(*authored, key);
			if (!items || !items->IsArray() || items->Size() > 4096)
			{
				issue(std::string(key) + " must be an array with at most 4096 entries");
				return result;
			}
			for (const auto& item : items->GetArray())
			{
				const auto position = convert(build::local_to_world(vector(item, "p"), project));
				const auto facing = static_cast<float>(real(item, "yaw", 0) + yaw);
				if (std::string_view(key) == "spawners")
				{
					result.mode.spawners.push_back(
					    {integer(item, "id", 0), integer(item, "zone", 0), position, facing});
				}
				else
				{
					const auto* active = member(item, "active");
					if (active && !active->IsBool())
					{
						issue("zone active must be a boolean");
						return result;
					}
					result.mode.zones.push_back({integer(item, "id", 0), text(item, "name"), position,
					                             convert(vector(item, "size") * scale), facing,
					                             !active || active->GetBool()});
				}
			}
		}
		if (const auto* walls = member(*authored, "wall_buys"))
		{
			if (!walls->IsArray() || walls->Size() > 4096)
			{
				issue("wall_buys must be an array with at most 4096 entries");
				return result;
			}
			for (const auto& item : walls->GetArray())
			{
				result.mode.wall_buys.push_back(
				    {integer(item, "id", 0), convert(build::local_to_world(vector(item, "position"), project)),
				     static_cast<float>(real(item, "radius", 1.5) * scale), text(item, "weapon"),
				     integer(item, "price", 0), integer(item, "ammo_price", 0)});
			}
		}
		if (const auto* boxes = member(*authored, "mystery_boxes"))
		{
			if (!boxes->IsArray() || boxes->Size() > 256)
			{
				issue("mystery_boxes must be an array with at most 256 entries");
				return result;
			}
			for (const auto& item : boxes->GetArray())
			{
				zscript::mystery_box box;
				box.id = integer(item, "id", 0);
				box.position = convert(build::local_to_world(vector(item, "position"), project));
				box.radius = static_cast<float>(real(item, "radius", 1.5) * scale);
				box.price = integer(item, "price", 950);
				box.roll_ms = integer(item, "roll_ms", 3900);
				box.claim_ms = integer(item, "claim_ms", 12000);
				box.cooldown_ms = integer(item, "cooldown_ms", 3000);
				const auto* weapons = member(item, "weapons");
				if (!weapons || !weapons->IsArray() || weapons->Size() > 128)
				{
					issue("box weapons must be an array with 1..128 supported identifiers");
					return result;
				}
				for (const auto& weapon : weapons->GetArray())
				{
					if (!weapon.IsString())
					{
						issue("box weapon must be a string");
						return result;
					}
					box.weapons.emplace_back(weapon.GetString(), weapon.GetStringLength());
				}
				result.mode.mystery_boxes.push_back(std::move(box));
			}
		}
		std::string error;
		result.metadata = zscript::encode_mode(result.mode, error);
		if (!error.empty())
		{
			issue(error);
			return result;
		}
		const auto compiled = compile_scripts(project);
		result.diagnostics = compiled.diagnostics;
		if (result.diagnostics.empty())
		{
			result.bytecode = zscript::encode(compiled.program);
		}
		return result;
	}
}
