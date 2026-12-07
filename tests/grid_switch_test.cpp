#include "../src/map/map.h"
#include "../src/overmap/overmapbuffer.h"
#include "avatar.h"
#include "catch/catch.hpp"
#include "distribution_grid.h"
#include "iexamine.h"
#include "map_helpers.h"
#include "player_helpers.h"
#include "state_helpers.h"
#include "type_id.h"

/// Checks that a grid lamp lights up in the same turn as the player switches it on.
/// The switch makes a lamp that waits for grid power. If the grid checks the lamp only on the next
/// turn, the lamp stays dark until the player moves or waits.
/// See https://github.com/cataclysmbn/Cataclysm-BN/issues/1991
/// How: examine a test lamp that needs 0 J of stored power and expect the lit test lamp at once.
TEST_CASE("lights_grid_lamp_in_the_turn_it_is_switched_on", "[grids][furniture]") {
    clear_all_state();
    auto& here = get_map();
    auto& you = get_avatar();
    const auto lamp = you.bub_pos() + tripoint_east;
    here.furn_set(lamp, furn_str_id("f_batch9_lamp_off"));

    iexamine::transform(you, lamp);

    CHECK(here.furn(lamp) == furn_str_id("f_batch9_lamp_on"));
}

/// Checks that switching on a grid lamp updates only the grid of that lamp.
/// The rest of the grids update at the end of the turn. If the switch updates every grid, lamps
/// and other grid furniture far away react in the middle of the player action.
/// See https://github.com/cataclysmbn/Cataclysm-BN/issues/1991
/// How: put a test lamp that waits for power 30 tiles away, in another grid, and switch on a test
/// lamp next to the avatar. Expect the far lamp to still wait for power.
/// World generation can link the OMTs of both lamps into one grid. To check that clear_all_state()
/// removes such a link, link the two OMTs before clear_all_state().
TEST_CASE("switching_grid_lamp_updates_only_its_own_grid", "[grids][furniture]") {
    clear_all_state();
    auto& here = get_map();
    auto& you = get_avatar();
    const auto lamp = you.bub_pos() + tripoint_east;
    const auto far_lamp = you.bub_pos() + tripoint_rel_ms(30, 0, 0);
    REQUIRE(ACTIVE_OVERMAP_BUFFER.add_grid_connection(
        project_to<coords::omt>(bub_to_abs(lamp)), project_to<coords::omt>(bub_to_abs(far_lamp))));
    clear_all_state();
    here.furn_set(lamp, furn_str_id("f_batch9_lamp_off"));
    here.furn_set(far_lamp, furn_str_id("f_batch9_lamp"));
    get_distribution_grid_tracker().grid_at(bub_to_abs(far_lamp));

    iexamine::transform(you, lamp);

    CHECK(here.furn(lamp) == furn_str_id("f_batch9_lamp_on"));
    CHECK(here.furn(far_lamp) == furn_str_id("f_batch9_lamp"));
}
