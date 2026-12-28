#pragma once
#include "module.hpp"
#include <array>
#include <functional>
#include <span>

namespace zscript
{
	struct content_vector
	{
		float x = 0, y = 0, z = 0;
	};

	struct zombie_spawner
	{
		uint32_t id = 0, zone = 0;
		content_vector position;
		float yaw = 0;
	};

	struct zombie_zone
	{
		uint32_t id = 0;
		std::string name;
		content_vector position, size;
		float yaw = 0;
		bool initial_active = true;
	};

	enum class round_profile : uint32_t
	{
		linear = 0,
		nacht = 1
	};

	struct wall_buy
	{
		uint32_t id = 0;
		content_vector position;
		float radius = 1.5f;
		std::string weapon;
		uint32_t price = 0, ammo_price = 0;
	};

	struct mystery_box
	{
		uint32_t id = 0;
		content_vector position;
		float radius = 1.5f;
		uint32_t price = 950, roll_ms = 3900, claim_ms = 12000, cooldown_ms = 3000;
		std::vector<std::string> weapons;
	};

	struct mode_definition
	{
		uint32_t max_players = 4, max_alive = 2, first_round = 1, base_count = 1, per_round = 1;
		float intermission_seconds = 3;
		round_profile profile = round_profile::linear;
		uint32_t melee_damage = 70;
		std::vector<zombie_spawner> spawners;
		std::vector<zombie_zone> zones;
		std::vector<wall_buy> wall_buys;
		std::vector<mystery_box> mystery_boxes;
	};

	struct content_package
	{
		std::array<uint8_t, 16> map_uid{}, world_uid{};
		mode_definition mode;
		zscript::module program;
	};

	using content_hash = std::function<std::array<uint8_t, 32>(std::span<const uint8_t>)>;
	std::span<const native_import> zombie_native_imports();
	bool validate_mode(const mode_definition& mode, std::string& error);
	std::vector<uint8_t> encode_mode(const mode_definition& mode, std::string& error);
	bool decode_mode(std::span<const uint8_t> bytes, mode_definition& mode, std::string& error);
	bool decode_package(std::span<const uint8_t> bytes, content_package& package, std::string& error,
	                    const content_hash& hash);
}
