#include "overmap_helpers.h"

#include "game_client/client_interaction.h"
#include "overmap/discovery.h"
#include "state_helpers.h"
#include "uistate.h"

namespace overmap_helpers {

// The state is cleared before the guard turns off test mode: clearing eats, which asks.
fixed_world::fixed_world() {
    clear_all_state();
    center = get_avatar().abs_omt_pos();
    cities.emplace(center);
    // A mission an earlier case laid would add its marker and distance.
    get_avatar().reset_all_missions();
    overmap_helpers::lay_terrain(center);
    uistate.overmap_show_overlays = true;
    uistate.overmap_blinking = false;
    uistate.overmap_show_land_use_codes = false;
    uistate.overmap_show_forest_trails = true;
    uistate.overmap_show_map_notes = true;
    uistate.overmap_show_hordes = false;
    uistate.overmap_show_city_labels = false;
    get_avatar().omt_path = {};
}
fixed_world::~fixed_world() {
    game_client::set_overmap_tiles(false);
    clear_all_state();
}

auto lay_terrain(const tripoint_abs_omt& center) -> void {
    constexpr auto kinds = std::array{
        "forest", "field", "road_ns", "road_ew", "forest_trail_ns", "lake_surface", "forest_thick"};
    auto found = overmap_notes::discovery(ACTIVE_OVERMAP_BUFFER);
    for (auto y = -25; y <= 25; ++y) {
        for (auto x = -40; x <= 40; ++x) {
            const auto at = center + point(x, y);
            ACTIVE_OVERMAP_BUFFER
                .ter_set(at, oter_id(kinds[static_cast<std::size_t>((x * 7 + y * 3 + 1000) % 7)]));
            found.set(at, (x + 2 * y + 1001) % 5 != 0);
            const auto explored = (x * 3 + y + 1000) % 11 == 0 && found.seen(at);
            if (ACTIVE_OVERMAP_BUFFER.is_explored(at) != explored) {
                ACTIVE_OVERMAP_BUFFER.toggle_explored(at);
            }
            if (ACTIVE_OVERMAP_BUFFER.is_path(at)) { ACTIVE_OVERMAP_BUFFER.toggle_path(at); }
            if (ACTIVE_OVERMAP_BUFFER.has_note(at)) { ACTIVE_OVERMAP_BUFFER.delete_note(at); }
        }
    }
    REQUIRE_FALSE(found.commit().refused);
}

auto lay_city(const tripoint_abs_omt& center, const point& offset, const std::string& name)
    -> void {
    const auto at = center + offset;
    ACTIVE_OVERMAP_BUFFER.set_seen(at, true);
    auto& overmap = *ACTIVE_OVERMAP_BUFFER.get_om_global(at).om;
    auto made = city(ACTIVE_OVERMAP_BUFFER.get_om_global(at).local.xy(), 4);
    made.name = name;
    overmap.cities.push_back(made);
}

auto lay_mission(const tripoint_abs_omt& at) -> void {
    auto& you = get_avatar();
    you.reset_all_missions();
    auto* assigned = static_cast<mission*>(nullptr);
    for (const mission_type& type : mission_type::get_all()) {
        if (type.goal == MGOAL_ASSASSINATE) {
            assigned = mission::reserve_new(type.id, you.getID());
            break;
        }
    }
    REQUIRE(assigned != nullptr);
    if (assigned->get_assigned_player_id() == you.getID()) {
        you.on_mission_assignment(*assigned);
    } else {
        assigned->assign(you);
    }
    assigned->set_target(at);
}

} // namespace overmap_helpers
