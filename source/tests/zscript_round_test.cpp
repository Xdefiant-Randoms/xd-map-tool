#include "zscript/compiler.hpp"
#include "zscript/content.hpp"
#include "zscript/round_template.hpp"
#include "zscript/runtime.hpp"
#include <iostream>
#include <map>
#include <set>
#include <stdexcept>

namespace
{
	void require(bool ok, const char* message)
	{
		if (!ok)
		{
			throw std::runtime_error(message);
		}
	}

	void round_trip(unsigned allocation_failures)
	{
		std::string authored(zscript::zombie_round_template());
		const auto entry = authored.find("    level.round = level.first_round;");
		require(entry != std::string::npos, "round entry missing");
		authored.insert(entry, "    spawn observe_rounds();\n");
		authored += R"ZS(
fn observe_rounds()
{
    while (true)
    {
        let started = await_event(level, "round_started");
        level.observed_round = started[0];
        level.observed_population = started[1];
        let ended = await_event(level, "round_ended");
        level.observed_end = ended[0];
    }
}
)ZS";
		const zscript::source_file source{"rounds.zs", std::move(authored)};
		const auto compiled = zscript::compile(std::span(&source, 1), zscript::zombie_native_imports());
		for (const auto& d : compiled.diagnostics)
		{
			std::cerr << d.location.line << ": " << d.message << "\n";
		}
		require(compiled.diagnostics.empty(), "round template does not compile");
		std::map<uint32_t, uint32_t> generations;
		std::vector<zscript::entity_ref> spawned;
		std::vector<int> rounds;
		std::set<uint32_t> living;
		bool stopped = false;
		unsigned attempts = 0;
		zscript::native_registry bindings;
		for (const auto& signature : zscript::zombie_native_imports())
		{
			if (signature.name == "get_players" || signature.name == "log" || signature.name == "prepare_round" ||
			    signature.name == "round_ended" || signature.name == "points" || signature.name == "buy_wall_weapon" ||
			    signature.name == "buy_wall_ammo" || signature.name == "start_box" || signature.name == "claim_box")
			{
				bindings.bind(signature, [](auto&, auto, auto) -> zscript::value { return {}; });
			}
		}
		bindings.bind({"spawn_zombie", 1, 1},
		              [&](auto& vm, auto, auto) -> zscript::value
		              {
			              if (attempts++ < allocation_failures)
			              {
				              return {};
			              }
			              const uint32_t slot = static_cast<uint32_t>(spawned.size() + 1);
			              const zscript::entity_ref actor{vm.epoch(), 2, slot, ++generations[slot]};
			              spawned.push_back(actor);
			              living.insert(slot);
			              return actor;
		              });
		bindings.bind({"is_alive", 1, 1},
		              [&](auto&, auto args, auto) -> zscript::value
		              {
			              const auto* actor = std::get_if<zscript::entity_ref>(&args[0]);
			              return actor && living.contains(actor->id);
		              });
		bindings.bind({"round_spawn_delay", 1, 1}, [](auto&, auto, auto) -> zscript::value { return 0.0; });
		bindings.bind({"round_count", 1, 1}, [](auto&, auto args, auto) -> zscript::value { return args[0]; });
		bindings.bind({"round_intermission", 1, 0}, [](auto&, auto, auto) -> zscript::value { return 0.06; });
		bindings.bind({"round_started", 1, 1},
		              [&](auto&, auto args, auto) -> zscript::value
		              {
			              rounds.push_back(static_cast<int>(zscript::number(args[0])));
			              return {};
		              });
		bindings.bind({"stop_match", 1, 0},
		              [&](auto&, auto, auto) -> zscript::value
		              {
			              stopped = true;
			              return {};
		              });
		zscript::runtime vm(bindings);
		vm.set_entity_validator(
		    [&](auto e) { return e.epoch == 7 && generations.contains(e.id) && generations[e.id] == e.generation; });
		std::string error;
		require(vm.start(compiled.program, 7, {}, &error), error.c_str());
		vm.set(vm.level(), std::string("first_round"), int64_t(1));
		vm.set(vm.level(), std::string("max_alive"), int64_t(2));
		vm.advance(0);
		uint64_t offset = 0;
		while (spawned.empty() && offset < 5000)
		{
			require(zscript::number(vm.get(vm.level(), std::string("pending"))) == 1 &&
			            zscript::number(vm.get(vm.level(), std::string("remaining"))) == 0,
			        "allocation failure consumed population or invented a live actor");
			offset += 20;
			vm.advance(offset);
		}
		require(attempts == allocation_failures + 1, "allocation retry attempts were lost");
		require(rounds == std::vector<int>{1} && spawned.size() == 1, "round one did not spawn one actor");
		living.erase(spawned[0].id);
		require(vm.enqueue(spawned[0], "death"), "first death rejected");
		vm.advance(offset + 20);
		vm.advance(offset + 40);
		vm.advance(offset + 100);
		vm.advance(offset + 120);
		vm.advance(offset + 140);
		require(rounds == std::vector<int>({1, 2}) && spawned.size() == 3, "round two did not spawn two actors");
		living.erase(spawned[1].id);
		living.erase(spawned[2].id);
		require(vm.enqueue(spawned[1], "death") && vm.enqueue(spawned[2], "death"), "simultaneous deaths rejected");
		vm.advance(offset + 160);
		require(zscript::number(vm.get(vm.level(), std::string("remaining"))) == 0, "simultaneous deaths lost");
		vm.enqueue(spawned[1], "death");
		vm.advance(offset + 180);
		require(zscript::number(vm.get(vm.level(), std::string("remaining"))) == 0, "duplicate death counted twice");
		vm.advance(offset + 240);
		vm.advance(offset + 260);
		vm.advance(offset + 280);
		require(rounds == std::vector<int>({1, 2, 3}) && spawned.size() == 5 && living.size() == 2 &&
		            zscript::number(vm.get(vm.level(), std::string("pending"))) == 1,
		        "third round did not retain pending population at the live cap");
		require(zscript::number(vm.get(vm.level(), std::string("observed_round"))) == 3 &&
		            zscript::number(vm.get(vm.level(), std::string("observed_population"))) == 3 &&
		            zscript::number(vm.get(vm.level(), std::string("observed_end"))) == 2,
		        "authored round callbacks missed completion or population payload");
		living.erase(spawned[3].id);
		require(vm.enqueue(spawned[3], "death"), "third round death rejected");
		vm.advance(offset + 300);
		vm.advance(offset + 320);
		require(spawned.size() == 6 && living.size() == 2 &&
		            zscript::number(vm.get(vm.level(), std::string("pending"))) == 0,
		        "third round did not replace dead actor with pending spawn");
		for (const auto& fault : vm.faults())
		{
			std::cerr << fault.location.line << ": " << fault.message << "\n";
		}
		require(!stopped && vm.faults().empty(), "round script faulted");
	}

	void wall_purchase_events()
	{
		std::string authored(zscript::zombie_round_template());
		authored += R"ZS(
fn purchase_test_entry()
{
    spawn observe_purchase();
    spawn wall_purchase_loop();
}
fn observe_purchase()
{
    while (true)
    {
        let result = await_event(level, "wall_purchase_result");
        level.purchase_result = result;
    }
}
)ZS";
		const zscript::source_file source{"wall_buy.zs", std::move(authored)};
		const auto compiled =
		    zscript::compile(std::span(&source, 1), zscript::zombie_native_imports(), "purchase_test_entry");
		require(compiled.diagnostics.empty(), "wall purchase script does not compile");
		zscript::native_registry bindings;
		for (const auto& signature : zscript::zombie_native_imports())
		{
			if (signature.name != "is_alive" && signature.name != "points" && signature.name != "buy_wall_weapon" &&
			    signature.name != "buy_wall_ammo")
			{
				bindings.bind(signature, [](auto&, auto, auto) -> zscript::value { return {}; });
			}
		}
		const zscript::entity_ref player{19, 1, 3, 2};
		bool alive = true;
		unsigned weapons = 0, ammo = 0;
		int64_t balance = 500;
		bindings.bind({"is_alive", 1, 1}, [&](auto&, auto args, auto) -> zscript::value
		              { return alive && args[0] == zscript::value(player); });
		bindings.bind({"points", 1, 1},
		              [&](auto&, auto args, auto) -> zscript::value
		              {
			              require(args[0] == zscript::value(player), "points received wrong player");
			              return balance;
		              });
		bindings.bind({"buy_wall_weapon", 1, 2},
		              [&](auto&, auto args, auto) -> zscript::value
		              {
			              require(args[0] == zscript::value(player) && zscript::number(args[1]) == 31,
			                      "purchase payload changed");
			              ++weapons;
			              if (balance < 200)
			              {
				              return false;
			              }
			              balance -= 200;
			              return true;
		              });
		bindings.bind({"buy_wall_ammo", 1, 2},
		              [&](auto&, auto args, auto) -> zscript::value
		              {
			              require(args[0] == zscript::value(player) && zscript::number(args[1]) == 31,
			                      "ammo payload changed");
			              ++ammo;
			              return false;
		              });
		zscript::runtime vm(bindings);
		vm.set_entity_validator([&](auto entity) { return entity == player; });
		std::string error;
		require(vm.start(compiled.program, 19, {}, &error), error.c_str());
		vm.advance(0);
		require(vm.enqueue(vm.level(), "player_interaction", {player, std::string("wall_weapon"), int64_t(31)}),
		        "request refused");
		vm.advance(20);
		vm.advance(40);
		auto result = vm.array_values(vm.get(vm.level(), std::string("purchase_result")));
		require(weapons == 1 && ammo == 0 && balance == 300 && result.size() == 5 && zscript::truthy(result[3]) &&
		            zscript::number(result[4]) == 300,
		        "accepted purchase result was lost");
		vm.enqueue(vm.level(), "player_interaction", {player, std::string("wall_ammo"), int64_t(31)});
		vm.advance(60);
		vm.advance(80);
		result = vm.array_values(vm.get(vm.level(), std::string("purchase_result")));
		require(weapons == 1 && ammo == 1 && balance == 300 && !zscript::truthy(result[3]),
		        "rejected ammo purchase changed balance/result");
		alive = false;
		vm.enqueue(vm.level(), "player_interaction", {player, std::string("wall_weapon"), int64_t(31)});
		vm.advance(100);
		vm.advance(120);
		require(weapons == 1 && ammo == 1 && vm.faults().empty(), "dead player reached purchase native");
		vm.stop();
		require(!vm.running() && vm.tasks().empty(), "purchase listener survived match cleanup");
	}
}

int main()
{
	try
	{
		round_trip(0);
		round_trip(5);
		wall_purchase_events();
		std::cout << "zscript round template test passed\n";
		return 0;
	}
	catch (const std::exception& e)
	{
		std::cerr << e.what() << "\n";
		return 1;
	}
}
