#include "../src/map/map.h"
#include "activity_handlers.h"
#include "avatar.h"
#include "calendar.h"
#include "catch/catch.hpp"
#include "clzones.h"
#include "construction_partial.h"
#include "json.h"
#include "map_helpers.h"
#include "player_activity.h"
#include "state_helpers.h"
#include "type_id.h"

#include <memory>
#include <sstream>

/// Check that the player digs a deep pit with "Construct Plots" on a rebar cage blueprint.
/// The TEST rebar cage needs a tile with the PIT_DEEP flag, like the first step of a reinforced
/// concrete wall. The TEST deep pit makes such a tile. Put the blueprint on dirt next to the
/// player and run the construction activity once. The player must start the TEST deep pit there.
TEST_CASE("digs_pit_for_rebar_cage_blueprint", "[construction][zones]") {
    clear_all_state();
    build_test_map(ter_id("t_dirt"));
    set_time(calendar::turn_zero + 12_hours);
    auto& here = get_map();
    auto& you = get_avatar();
    you.setpos(tripoint_bub_ms(60, 60, 0));
    const auto site = tripoint_bub_ms(61, 60, 0);

    auto options = make_shared_fast<blueprint_options>();
    auto json = std::istringstream(
        R"({ "group": "test_build_rebar_cage", "index": "test_constr_rebar_cage" })");
    auto jsin = JsonIn(json);
    options->deserialize(jsin.get_object());
    const auto abs_site = bub_to_abs(site);
    zone_manager::get_manager()
        .add("cage", zone_type_id("CONSTRUCTION_BLUEPRINT"), faction_id("your_followers"), false,
             true, abs_site, abs_site, options);

    you.assign_activity(
        std::make_unique<player_activity>(activity_id("ACT_MULTIPLE_CONSTRUCTION")));
    generic_multi_activity_handler(*you.activity, you);
    zone_manager::reset_manager();

    const auto* pc = here.partial_con_at(site);
    REQUIRE(pc != nullptr);
    CHECK(pc->id == construction_str_id("test_constr_deep_pit").id());
}
