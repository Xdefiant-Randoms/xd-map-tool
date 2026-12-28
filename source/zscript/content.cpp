#include "content.hpp"
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <set>

namespace zscript
{
	std::span<const native_import> zombie_native_imports()
	{
		static const native_import imports[] = {
		    {"get_players", 1, 0},        {"spawn_zombie", 1, 1},      {"is_alive", 1, 1},    {"round_count", 1, 1},
		    {"round_intermission", 1, 0}, {"round_started", 1, 1},     {"log", 1, 1},         {"stop_match", 1, 0},
		    {"prepare_round", 1, 0},      {"round_spawn_delay", 1, 1}, {"round_ended", 1, 1}, {"points", 1, 1},
		    {"buy_wall_weapon", 1, 2},    {"buy_wall_ammo", 1, 2},     {"start_box", 1, 2},   {"claim_box", 1, 2}};
		return imports;
	}

	namespace
	{
		struct writer
		{
			std::vector<uint8_t> bytes;

			void u32(uint32_t value)
			{
				for (unsigned n = 0; n < 4; ++n)
				{
					bytes.push_back(static_cast<uint8_t>(value >> (8 * n)));
				}
			}

			void real(float value)
			{
				u32(std::bit_cast<uint32_t>(value));
			}

			void vector(content_vector value)
			{
				real(value.x);
				real(value.y);
				real(value.z);
			}

			void text(const std::string& value)
			{
				u32(static_cast<uint32_t>(value.size()));
				bytes.insert(bytes.end(), value.begin(), value.end());
			}
		};

		struct reader
		{
			std::span<const uint8_t> bytes;
			size_t at = 0;
			bool failed = false;

			uint32_t u32()
			{
				if (bytes.size() - at < 4)
				{
					failed = true;
					return 0;
				}
				uint32_t value = 0;
				for (unsigned n = 0; n < 4; ++n)
				{
					value |= uint32_t(bytes[at++]) << (8 * n);
				}
				return value;
			}

			uint64_t u64()
			{
				const auto lo = u32();
				return lo | (uint64_t(u32()) << 32);
			}

			float real()
			{
				return std::bit_cast<float>(u32());
			}

			content_vector vector()
			{
				return {real(), real(), real()};
			}

			std::string text()
			{
				const auto count = u32();
				if (count > 1024 || count > bytes.size() - at)
				{
					failed = true;
					return {};
				}
				std::string value(reinterpret_cast<const char*>(bytes.data() + at), count);
				at += count;
				return value;
			}
		};

		bool finite(content_vector value)
		{
			return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z) &&
			       std::abs(value.x) <= 1000000 && std::abs(value.y) <= 1000000 && std::abs(value.z) <= 1000000;
		}
	}

	bool validate_mode(const mode_definition& mode, std::string& error)
	{
		if (mode.max_players < 1 || mode.max_players > 4 || mode.max_alive < 1 || mode.max_alive > 6 ||
		    mode.first_round < 1 || mode.first_round > 10000 || mode.base_count < 1 || mode.base_count > 6 ||
		    mode.per_round > 6 || !std::isfinite(mode.intermission_seconds) || mode.intermission_seconds < 0 ||
		    mode.intermission_seconds > 60 || static_cast<uint32_t>(mode.profile) > 1 || mode.melee_damage < 1 ||
		    mode.melee_damage > 1000)
		{
			error = "invalid Zombies round settings";
			return false;
		}
		if (mode.spawners.empty() || mode.spawners.size() > 4096 || mode.zones.size() > 4096 ||
		    mode.wall_buys.size() > 4096)
		{
			error = "Zombies needs 1..4096 spawners and at most 4096 zones/wall buys";
			return false;
		}
		std::set<uint32_t> ids, zones;
		for (const auto& zone : mode.zones)
		{
			if (!zone.id || !zones.insert(zone.id).second || !finite(zone.position) || !finite(zone.size) ||
			    zone.size.x <= 0 || zone.size.y <= 0 || zone.size.z <= 0 || !std::isfinite(zone.yaw) ||
			    zone.name.size() > 1024)
			{
				error = "invalid or duplicate Zombies zone";
				return false;
			}
		}
		bool available = false;
		for (const auto& spawner : mode.spawners)
		{
			if (!spawner.id || !ids.insert(spawner.id).second || !finite(spawner.position) ||
			    !std::isfinite(spawner.yaw) || (spawner.zone && !zones.contains(spawner.zone)))
			{
				error = "invalid Zombies spawner or unresolved zone";
				return false;
			}
			available = available || !spawner.zone ||
			            std::any_of(mode.zones.begin(), mode.zones.end(),
			                        [&](const auto& zone) { return zone.id == spawner.zone && zone.initial_active; });
		}
		if (!available)
		{
			error = "at least one Zombies spawner must be initially active";
			return false;
		}
		std::set<uint32_t> walls;
		for (const auto& wall : mode.wall_buys)
		{
			const bool identifier =
			    !wall.weapon.empty() && wall.weapon.size() <= 128 &&
			    std::all_of(
			        wall.weapon.begin(), wall.weapon.end(), [](unsigned char c)
			        { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_'; });
			if (!wall.id || !walls.insert(wall.id).second || !finite(wall.position) || !std::isfinite(wall.radius) ||
			    wall.radius <= 0 || wall.radius > 10 || !identifier || !wall.price || wall.price > 1000000 ||
			    !wall.ammo_price || wall.ammo_price > 1000000)
			{
				error = "invalid or duplicate Zombies wall buy";
				return false;
			}
		}
		if (mode.mystery_boxes.size() > 256)
		{
			error = "too many mystery boxes";
			return false;
		}
		for (const auto& box : mode.mystery_boxes)
		{
			if (!box.id || !walls.insert(box.id).second || !finite(box.position) || !std::isfinite(box.radius) ||
			    box.radius <= 0 || box.radius > 10 || !box.price || box.price > 1000000 || !box.roll_ms ||
			    box.roll_ms > 60000 || !box.claim_ms || box.claim_ms > 60000 || box.cooldown_ms > 60000 ||
			    box.weapons.empty() || box.weapons.size() > 128)
			{
				error = "invalid or duplicate mystery box";
				return false;
			}
			std::set<std::string> weapons;
			for (const auto& weapon : box.weapons)
			{
				if (weapon.empty() || weapon.size() > 128 || !weapons.insert(weapon).second ||
				    !std::all_of(weapon.begin(), weapon.end(),
				                 [](unsigned char c)
				                 {
					                 return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
					                        (c >= '0' && c <= '9') || c == '_';
				                 }))
				{
					error = "invalid or duplicate mystery box weapon";
					return false;
				}
			}
		}
		return true;
	}

	std::vector<uint8_t> encode_mode(const mode_definition& mode, std::string& error)
	{
		if (!validate_mode(mode, error))
		{
			return {};
		}
		writer out;
		out.u32(4);
		out.u32(mode.max_players);
		out.u32(mode.max_alive);
		out.u32(mode.first_round);
		out.u32(mode.base_count);
		out.u32(mode.per_round);
		out.real(mode.intermission_seconds);
		out.u32(static_cast<uint32_t>(mode.profile));
		out.u32(mode.melee_damage);
		out.u32(static_cast<uint32_t>(mode.spawners.size()));
		for (const auto& spawner : mode.spawners)
		{
			out.u32(spawner.id);
			out.u32(spawner.zone);
			out.vector(spawner.position);
			out.real(spawner.yaw);
		}
		out.u32(static_cast<uint32_t>(mode.zones.size()));
		for (const auto& zone : mode.zones)
		{
			out.u32(zone.id);
			out.text(zone.name);
			out.vector(zone.position);
			out.vector(zone.size);
			out.real(zone.yaw);
			out.u32(zone.initial_active ? 1 : 0);
		}
		out.u32(static_cast<uint32_t>(mode.wall_buys.size()));
		for (const auto& wall : mode.wall_buys)
		{
			out.u32(wall.id);
			out.vector(wall.position);
			out.real(wall.radius);
			out.text(wall.weapon);
			out.u32(wall.price);
			out.u32(wall.ammo_price);
		}
		out.u32(static_cast<uint32_t>(mode.mystery_boxes.size()));
		for (const auto& box : mode.mystery_boxes)
		{
			out.u32(box.id);
			out.vector(box.position);
			out.real(box.radius);
			out.u32(box.price);
			out.u32(box.roll_ms);
			out.u32(box.claim_ms);
			out.u32(box.cooldown_ms);
			out.u32(static_cast<uint32_t>(box.weapons.size()));
			for (const auto& weapon : box.weapons)
			{
				out.text(weapon);
			}
		}
		return std::move(out.bytes);
	}

	bool decode_mode(std::span<const uint8_t> bytes, mode_definition& mode, std::string& error)
	{
		reader in{bytes};
		mode_definition candidate;
		const auto version = in.u32();
		if (version != 1 && version != 2 && version != 3 && version != 4)
		{
			error = "unsupported ZMOD schema";
			return false;
		}
		candidate.max_players = in.u32();
		candidate.max_alive = in.u32();
		candidate.first_round = in.u32();
		candidate.base_count = in.u32();
		candidate.per_round = in.u32();
		candidate.intermission_seconds = in.real();
		if (version >= 2)
		{
			candidate.profile = static_cast<round_profile>(in.u32());
			candidate.melee_damage = in.u32();
		}
		const auto count = in.u32();
		if (count > 4096)
		{
			error = "too many spawners";
			return false;
		}
		for (uint32_t n = 0; n < count && !in.failed; ++n)
		{
			candidate.spawners.push_back({in.u32(), in.u32(), in.vector(), in.real()});
		}
		const auto zone_count = in.u32();
		if (zone_count > 4096)
		{
			error = "too many zones";
			return false;
		}
		for (uint32_t n = 0; n < zone_count && !in.failed; ++n)
		{
			zombie_zone zone;
			zone.id = in.u32();
			zone.name = in.text();
			zone.position = in.vector();
			zone.size = in.vector();
			zone.yaw = in.real();
			const auto active = in.u32();
			if (active > 1)
			{
				in.failed = true;
			}
			zone.initial_active = active != 0;
			candidate.zones.push_back(std::move(zone));
		}
		if (version >= 3)
		{
			const auto wall_count = in.u32();
			if (wall_count > 4096)
			{
				error = "too many wall buys";
				return false;
			}
			for (uint32_t n = 0; n < wall_count && !in.failed; ++n)
			{
				wall_buy wall;
				wall.id = in.u32();
				wall.position = in.vector();
				wall.radius = in.real();
				wall.weapon = in.text();
				wall.price = in.u32();
				wall.ammo_price = in.u32();
				candidate.wall_buys.push_back(std::move(wall));
			}
		}
		if (version >= 4)
		{
			const auto boxes = in.u32();
			if (boxes > 256)
			{
				error = "too many mystery boxes";
				return false;
			}
			for (uint32_t n = 0; n < boxes && !in.failed; ++n)
			{
				mystery_box box;
				box.id = in.u32();
				box.position = in.vector();
				box.radius = in.real();
				box.price = in.u32();
				box.roll_ms = in.u32();
				box.claim_ms = in.u32();
				box.cooldown_ms = in.u32();
				const auto weapons = in.u32();
				if (weapons > 128)
				{
					error = "too many mystery box weapons";
					return false;
				}
				for (uint32_t w = 0; w < weapons && !in.failed; ++w)
				{
					box.weapons.push_back(in.text());
				}
				candidate.mystery_boxes.push_back(std::move(box));
			}
		}
		if (in.failed || in.at != bytes.size())
		{
			error = "truncated ZMOD or trailing bytes";
			return false;
		}
		if (!validate_mode(candidate, error))
		{
			return false;
		}
		mode = std::move(candidate);
		return true;
	}

	bool decode_package(std::span<const uint8_t> bytes, content_package& package, std::string& error,
	                    const content_hash& hash)
	{
		if (!hash || bytes.size() < 80 || bytes.size() > 64 * 1024 * 1024 || std::memcmp(bytes.data(), "XDMP", 4))
		{
			error = "invalid XDMP package";
			return false;
		}
		reader head{bytes.subspan(4)};
		const auto version = head.u32(), flags = head.u32(), count = head.u32();
		const size_t data_start = 80 + size_t(count) * 64;
		if (version != 1 || flags || count > 128 || data_start > bytes.size())
		{
			error = "unsupported XDMP header";
			return false;
		}
		const auto content_digest = hash(bytes.subspan(data_start));
		if (std::memcmp(content_digest.data(), bytes.data() + 48, 32))
		{
			error = "XDMP content hash mismatch";
			return false;
		}
		content_package candidate;
		std::copy_n(bytes.begin() + 16, 16, candidate.map_uid.begin());
		std::copy_n(bytes.begin() + 32, 16, candidate.world_uid.begin());
		std::set<uint32_t> kinds;
		std::vector<std::pair<uint64_t, uint64_t>> ranges;
		std::span<const uint8_t> mode_bytes, script_bytes;
		for (uint32_t n = 0; n < count; ++n)
		{
			const auto table = bytes.subspan(80 + size_t(n) * 64, 64);
			reader in{table};
			const auto kind = in.u32(), codec = in.u32();
			const auto offset = in.u64(), size = in.u64(), raw_size = in.u64();
			if (codec || raw_size != size || offset < data_start || offset % 16 || offset > bytes.size() ||
			    size > bytes.size() - offset || !kinds.insert(kind).second)
			{
				error = "invalid XDMP section table";
				return false;
			}
			for (const auto& range : ranges)
			{
				if (offset < range.second && offset + size > range.first)
				{
					error = "overlapping XDMP sections";
					return false;
				}
			}
			ranges.emplace_back(offset, offset + size);
			const auto section = bytes.subspan(static_cast<size_t>(offset), static_cast<size_t>(size));
			const auto digest = hash(section);
			if (std::memcmp(digest.data(), table.data() + 32, 32))
			{
				error = "XDMP section hash mismatch";
				return false;
			}
			if (kind == 0x444f4d5a)
			{
				mode_bytes = section;
			}
			if (kind == 0x5243535a)
			{
				script_bytes = section;
			}
		}
		if (mode_bytes.empty() || script_bytes.empty())
		{
			error = "missing ZMOD or ZSCR section";
			return false;
		}
		if (!decode_mode(mode_bytes, candidate.mode, error) || !decode(script_bytes, candidate.program, error))
		{
			return false;
		}
		package = std::move(candidate);
		return true;
	}
}
