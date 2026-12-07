#include "../src/map/map.h"
#include "avatar.h"
#include "catch/catch.hpp"
#include "coordinates.h"
#include "game.h"
#include "map_helpers.h"
#include "monster.h"
#include "player_activity.h"
#include "player_helpers.h"
#include "type_id.h"

namespace {

const auto t_batch9_dug_floor = ter_str_id("t_batch9_dug_floor");
const auto t_batch9_quarry_hole = ter_str_id("t_batch9_quarry_hole");

} // namespace

/// Checks that a creature falls when the floor under it is removed.
/// If a wall under a roof breaks, the roof becomes a hole. Without a fall, the creature on that
/// hole stands in the air. See https://github.com/cataclysmbn/Cataclysm-BN/issues/5766
/// How: put a test monster on a test floor at z 1, change the floor to a test hole with a ledge,
/// run the falling check, and expect the monster at z 0.
TEST_CASE("drops_creature_when_floor_under_it_is_removed", "[map][falling]") {
    clear_map();
    clear_avatar();
    auto& here = get_map();
    const auto ground = get_avatar().bub_pos() + tripoint_rel_ms(2, 0, 0);
    const auto roof = ground + tripoint_rel_ms::above();
    here.ter_set(roof, t_batch9_dug_floor);
    REQUIRE(here.passable(ground));
    auto& mon = spawn_test_monster("mon_test_special_attack", roof);
    REQUIRE(mon.bub_pos() == roof);

    here.ter_set(roof, t_batch9_quarry_hole);
    here.process_falling();

    CHECK(mon.bub_pos() == ground);
}

/// Checks that the avatar falls when the floor under it is removed during auto-travel.
/// A fall from a lost floor is forced. If safe mode stops the fall of an auto-travelling avatar,
/// the avatar takes the fall damage but stays in the air.
/// See https://github.com/cataclysmbn/Cataclysm-BN/issues/5766
/// How: put a test floor at z -1 under the avatar, give the avatar an auto-travel route with safe
/// mode set to stop, change the floor of the avatar to a test hole with a ledge, run the
/// falling check, and expect the avatar one z-level lower.
TEST_CASE("drops_auto_travelling_avatar_when_floor_under_it_is_removed", "[map][falling]") {
    clear_map();
    clear_avatar();
    auto& here = get_map();
    auto& you = get_avatar();
    const auto start = you.abs_pos();
    here.ter_set(you.bub_pos() + tripoint_rel_ms::below(), t_batch9_dug_floor);
    you.set_destination({you.bub_pos() + tripoint_rel_ms(1, 0, 0)});
    g->safe_mode = SAFE_MODE_STOP;

    here.ter_set(you.bub_pos(), t_batch9_quarry_hole);
    here.process_falling();

    g->safe_mode = SAFE_MODE_ON;
    you.clear_destination();
    CHECK(you.abs_pos().z() == start.z() - 1);
}
