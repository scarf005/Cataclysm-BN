#include "avatar.h"
#include "cata_utility.h"
#include "catch/catch.hpp"
#include "game.h"
#include "map/map.h"
#include "map_helpers.h"
#include "monster.h"
#include "mtype.h"
#include "state_helpers.h"
#include "type_id.h"

/// Mapgen stores fixed monsters as submap spawn points. `map::spawn_monsters` turns each spawn
/// point into a monster. A monster with the `STATIONARY` flag, like the cult cabin blood sacrifice,
/// cannot move. Add a spawn point for such a monster 5 tiles east of the player, spawn monsters,
/// and expect the monster on that tile.
TEST_CASE("spawns_stationary_monster_from_spawn_point", "[map][monster][spawn][regression]") {
    clear_all_state();
    const auto cleanup = on_out_of_scope([] { clear_creatures(); });
    auto& here = get_map();
    const auto stationary = mtype_id("mon_test_stationary");
    REQUIRE(stationary->has_flag(MF_STATIONARY));
    const auto target = g->u.bub_pos() + tripoint_rel_ms(5, 0, 0);
    REQUIRE(g->critter_at(target) == nullptr);

    here.add_spawn(stationary, 1, target);
    here.spawn_monsters(true);

    const auto* spawned = g->critter_at<monster>(target);
    REQUIRE(spawned != nullptr);
    CHECK(spawned->type->id == stationary);
}
