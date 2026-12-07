#include "avatar.h"
#include "calendar.h"
#include "cata_utility.h"
#include "catch/catch.hpp"
#include "game.h"
#include "map/map.h"
#include "map_helpers.h"
#include "math/line.h"
#include "monster.h"
#include "player_helpers.h"
#include "state_helpers.h"
#include "type_id.h"

namespace {

auto refresh_monster_info() -> void {
    get_map().invalidate_map_cache(0);
    g->refresh_player_visibility_cache_if_needed();
    g->mon_info_update();
}

/// Puts walls on the 8 tiles around `center`, so the avatar cannot see a monster there.
auto build_wall_box(const tripoint_bub_ms& center) -> void {
    auto& here = get_map();
    for (const auto& p : here.points_in_radius(center, 1)) {
        if (p != center) { here.ter_set(p, ter_id("t_test_indestructible_wall")); }
    }
}

} // namespace

/// Checks that safe mode remembers an ignored monster after the avatar loses sight of it.
/// The "Turns to remember ignored monsters" option keeps an ignored monster quiet for 200 turns.
/// Steps: safe mode stops for a monster 5 tiles away. The player ignores it. On the next update
/// the avatar cannot see it (walls around it). On the turn after that, the monster is in view
/// again. Expected: safe mode stays on, and no new warning stops the player.
/// If the monster comes back 201 turns after the ignore, safe mode stops the player again.
/// https://github.com/cataclysmbn/Cataclysm-BN/issues/6421
TEST_CASE("safe_mode_remembers_ignored_monster_out_of_sight", "[safemode][monster]") {
    const auto restore_turn = restore_on_out_of_scope<time_point>(calendar::turn);
    const auto cleanup = on_out_of_scope([]() { clear_all_state(); });
    clear_all_state();
    clear_avatar();
    clear_map();
    set_time(calendar::turn_zero + 12_hours);

    auto& you = get_avatar();
    const auto you_pos = tripoint_bub_ms(60, 60, 0);
    const auto mon_pos = you_pos + point_rel_ms(5, 0);
    const auto hidden_pos = you_pos + point_rel_ms(0, 10);
    you.setpos(you_pos);
    build_wall_box(hidden_pos);
    auto& mon = spawn_test_monster("mon_test_bash", mon_pos);

    g->set_safe_mode(SAFE_MODE_ON);
    g->mostseen = 0;
    refresh_monster_info();
    REQUIRE(g->safe_mode == SAFE_MODE_STOP);
    REQUIRE(you.get_mon_visible().new_seen_mon.size() == 1);

    g->ignore_new_enemies();

    mon.setpos(hidden_pos);
    refresh_monster_info();
    REQUIRE(g->safe_mode == SAFE_MODE_ON);
    REQUIRE_FALSE(you.sees(mon));

    SECTION("back in view on the next turn") {
        calendar::turn += 1_turns;
        mon.setpos(mon_pos);
        refresh_monster_info();
        REQUIRE(you.sees(mon));

        CHECK(g->safe_mode == SAFE_MODE_ON);
        CHECK(g->mostseen == 0);
    }
    SECTION("back in view after the remember time") {
        calendar::turn += 201_turns;
        mon.setpos(mon_pos);
        refresh_monster_info();
        REQUIRE(you.sees(mon));

        CHECK(g->safe_mode == SAFE_MODE_STOP);
    }
}
