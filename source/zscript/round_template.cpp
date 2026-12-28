#include "round_template.hpp"

namespace zscript
{
	std::string_view zombie_round_template()
	{
		return R"ZS(fn main()
{
    spawn wall_purchase_loop();
    level.round = level.first_round;
    level.remaining = 0;
    while (level.round <= 10000)
    {
        prepare_round();
        level.pending = round_count(level.round);
        round_started(level.round);
        emit(level, "round_started", level.round, level.pending);
        while (level.pending > 0 || level.remaining > 0)
        {
            if (level.pending > 0 && level.remaining < level.max_alive)
            {
                let zombie = spawn_zombie(0);
                if (zombie != undefined)
                {
                    level.pending = level.pending - 1;
                    level.remaining = level.remaining + 1;
                    spawn watch_zombie(zombie);
                    wait(round_spawn_delay(level.round));
                }
                else
                {
                    wait(0.2);
                }
            }
            wait(0);
        }
        round_ended(level.round);
        emit(level, "round_ended", level.round);
        wait(round_intermission());
        level.round = level.round + 1;
    }
    stop_match();
}

fn wall_purchase_loop()
{
    while (true)
    {
        let request = await_event(level, "player_interaction");
        let player = request[0];
        let kind = request[1];
        let wall_id = request[2];
        if (is_alive(player))
        {
            let accepted = false;
            if (kind == "wall_weapon")
            {
                accepted = buy_wall_weapon(player, wall_id);
            }
            else
            {
                if (kind == "wall_ammo")
                {
                    accepted = buy_wall_ammo(player, wall_id);
                }
            }
            if (kind == "wall_weapon" || kind == "wall_ammo")
            {
                emit(level, "wall_purchase_result", player, kind, wall_id, accepted, points(player));
            }
        }
    }
}

fn watch_zombie(zombie)
{
    if (is_alive(zombie))
    {
        let death = await_event(zombie, "death");
    }
    level.remaining = level.remaining - 1;
}
)ZS";
	}
}
