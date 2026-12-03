#include "../src/map/map.h"
#include "../src/map/mapdata.h"
#include "calendar.h"
#include "catch/catch.hpp"
#include "game.h"
#include "game_constants.h"
#include "map_helpers.h"
#include "monster.h"
#include "state_helpers.h"

#include <memory>

struct tripoint;

static auto spawn_and_clear(const tripoint_bub_ms& pos, bool set_floor) -> monster& {
    if (set_floor) { get_map().set(pos, t_floor, f_null); }
    return spawn_test_monster("mon_zombie", pos);
}

static const time_point midday = calendar::turn_zero + 12_hours;

TEST_CASE("monsters shouldn't see through floors", "[vision]") {
    clear_all_state();
    calendar::turn = midday;
    monster& upper = spawn_and_clear({5, 5, 0}, true);
    monster& adjacent = spawn_and_clear({5, 6, 0}, true);
    monster& distant = spawn_and_clear({5, 3, 0}, true);
    monster& lower = spawn_and_clear({5, 5, -1}, true);
    monster& deep = spawn_and_clear({5, 5, -2}, true);
    monster& sky = spawn_and_clear({5, 5, 1}, false);

    // First check monsters whose vision should be blocked by floors.
    // One intervening floor between monsters.
    CHECK(!upper.sees(lower));
    CHECK(!lower.sees(upper));
    // Two intervening floors between monsters.
    CHECK(!upper.sees(deep));
    CHECK(!deep.sees(upper));
    // One intervening floor and an open space between monsters.
    CHECK(!sky.sees(lower));
    CHECK(!lower.sees(sky));
    // One intervening floor between monsters, and offset one tile horizontally.
    CHECK(!adjacent.sees(lower));
    CHECK(!lower.sees(adjacent));
    // One intervening floor between monsters, and offset two tiles horizontally.
    CHECK(!distant.sees(lower));
    CHECK(!lower.sees(distant));
    // Two intervening floors between monsters, and offset one tile horizontally.
    CHECK(!adjacent.sees(deep));
    CHECK(!deep.sees(adjacent));
    // Two intervening floor between monsters, and offset two tiles horizontally.
    CHECK(!distant.sees(deep));
    CHECK(!deep.sees(distant));

    // Then cases where they should be able to see each other.
    // No floor between monsters
    CHECK(upper.sees(sky));
    CHECK(sky.sees(upper));
    // Adjacent monsters.
    CHECK(upper.sees(adjacent));
    CHECK(adjacent.sees(upper));
    // distant monsters.
    CHECK(upper.sees(distant));
    CHECK(distant.sees(upper));
    // One intervening vertical tile and one intervening horizontal tile.
    CHECK(sky.sees(adjacent));
    CHECK(adjacent.sees(sky));
    // One intervening vertical tile and two intervening horizontal tiles.
    CHECK(sky.sees(distant));
    CHECK(distant.sees(sky));
}

TEST_CASE("monsters_dont_see_through_vehicle_holes", "[vision]") {
    clear_all_state();
    calendar::turn = midday;
    move_player_out_of_the_way();
    tripoint_bub_ms origin(60, 60, 0);

    get_map().add_vehicle(vproto_id("apc"), origin, -45_degrees, 0, 0);
    get_map().build_map_cache(0);

    tripoint_bub_ms mon_origin = origin + tripoint_rel_ms(-2, 1, 0);

    monster& inside = spawn_test_monster("mon_zombie", mon_origin);

    auto second_origin = mon_origin + tripoint_north_west;

    monster& outside = spawn_test_monster("mon_zombie", second_origin);

    CHECK(!inside.sees(outside));
    CHECK(!outside.sees(inside));
}

/// Checks that a nemesis (the relentless hulk) sees across the reality bubble by day and night.
/// The test nemesis has the relentless hulk's JSON vision: 50 tiles by day and 8 tiles by night,
/// less than the bubble radius. Put it 55 tiles from another monster on open ground. Expect the
/// nemesis to see that monster at noon and at midnight.
/// https://github.com/cataclysmbn/Cataclysm-BN/issues/9553
TEST_CASE("nemesis_sees_across_the_reality_bubble", "[vision][nemesis]") {
    clear_all_state();
    REQUIRE(g_max_view_distance >= 55);
    calendar::turn = calendar::turn_zero + 7_days + time_duration::from_hours(GENERATE(12, 24));
    auto& nemesis = spawn_test_monster("mon_test_nemesis", {5, 5, 0});
    const auto& target = spawn_test_monster("debug_mon", {60, 5, 0});
    CHECK(nemesis.sees(target));
}
