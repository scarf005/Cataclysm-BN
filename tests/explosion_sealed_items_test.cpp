#include "../src/map/map.h"
#include "catch/catch.hpp"
#include "explosion.h"
#include "explosion_queue.h"
#include "item.h"
#include "map_helpers.h"
#include "options_helpers.h"
#include "player_helpers.h"
#include "state_helpers.h"
#include "type_id.h"

/// Checks that an explosion does not throw items out of sealed furniture.
/// A planted seed is an item inside sealed plant furniture. If a blast throws the seed and the
/// fertilizer out, the plant stays without a seed.
/// See https://github.com/cataclysmbn/Cataclysm-BN/issues/7557
/// How: put a `test_rock` in a test sealed planter next to a blast of 50 damage and radius 5, and
/// expect the rock to stay in the planter.
TEST_CASE("keeps_items_in_sealed_furniture_during_explosion", "[explosion][furniture]") {
    clear_all_state();
    const auto opt = override_option("OLD_EXPLOSIONS", "false");
    move_player_out_of_the_way();
    auto& here = get_map();
    const auto center = tripoint_bub_ms(30, 30, 0);
    const auto planter = center + tripoint_east;
    here.furn_set(planter, furn_str_id("f_batch9_sealed_planter"));
    here.add_item(planter, item::spawn("test_rock"));
    REQUIRE(here.i_at(planter).size() == 1);

    explosion_handler::get_explosion_queue().clear();
    explosion_handler::explosion(center, {.damage = 50, .radius = 5.0f}, nullptr);
    explosion_handler::get_explosion_queue().execute();

    REQUIRE(here.furn(planter) == furn_str_id("f_batch9_sealed_planter"));
    CHECK(here.i_at(planter).size() == 1);
}

/// Checks that the blast of an explosion does not shatter glass in sealed furniture.
/// The blast bashes the items on each tile many times, and each bash shatters glass at random.
/// If the bash reaches items in sealed furniture, glass inside a planter breaks while the planter
/// stays. See https://github.com/cataclysmbn/Cataclysm-BN/issues/7557
/// How: put 10 test glass beads in a test sealed planter next to a blast of 300 damage and
/// radius 5, with old and new explosions, and expect 10 beads in the planter.
TEST_CASE("keeps_glass_in_sealed_furniture_during_explosion", "[explosion][furniture]") {
    const auto old_explosions = GENERATE("false", "true");
    CAPTURE(old_explosions);
    clear_all_state();
    const auto opt = override_option("OLD_EXPLOSIONS", old_explosions);
    move_player_out_of_the_way();
    auto& here = get_map();
    const auto center = tripoint_bub_ms(30, 30, 0);
    const auto planter = center + tripoint_east;
    here.furn_set(planter, furn_str_id("f_batch9_sealed_planter"));
    for (auto i = 0; i < 10; i++) { here.add_item(planter, item::spawn("test_batch9_glass_bead")); }
    REQUIRE(here.i_at(planter).size() == 10);

    explosion_handler::get_explosion_queue().clear();
    explosion_handler::explosion(center, {.damage = 300, .radius = 5.0f}, nullptr);
    explosion_handler::get_explosion_queue().execute();

    REQUIRE(here.furn(planter) == furn_str_id("f_batch9_sealed_planter"));
    CHECK(here.i_at(planter).size() == 10);
}
