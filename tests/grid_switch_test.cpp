#include "../src/map/map.h"
#include "avatar.h"
#include "catch/catch.hpp"
#include "iexamine.h"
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
