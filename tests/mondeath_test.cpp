#include "../src/map/map.h"
#include "avatar.h"
#include "catch/catch.hpp"
#include "coordinates.h"
#include "item.h"
#include "map_helpers.h"
#include "monster.h"
#include "state_helpers.h"
#include "type_id.h"

/// Checks the death flare of a milspec searchlight.
/// The searchlight keeps its beam aim in a `processor` item. monster::die drops that item before
/// it calls FOCUSEDBEAM, so FOCUSEDBEAM must read the aim from the dropped item.
/// Aims a searchlight 6 tiles east at the avatar, kills it, and expects a dazzling field on the
/// avatar's tile and a blind avatar.
TEST_CASE("flares_beam_at_spot_when_searchlight_dies", "[monster][field]") {
    clear_all_state();
    auto& here = get_map();
    auto& you = get_avatar();
    const auto origin = tripoint_bub_ms(60, 60, 0);
    const auto spot = tripoint_bub_ms(66, 60, 0);
    you.setpos(spot);
    auto& light = spawn_test_monster("mon_test_searchlight", origin);
    auto settings = item::spawn("processor", calendar::turn);
    settings->set_var("SL_SPOT_X", spot.x() - origin.x());
    settings->set_var("SL_SPOT_Y", 0);
    light.add_item(std::move(settings));

    light.die(&you);

    CHECK(here.get_field(spot, field_type_id("fd_dazzling")) != nullptr);
    CHECK(here.i_at(origin).empty());
    here.creature_in_field(you);
    CHECK(you.has_effect(efftype_id("blind")));
}
