#include "active_tile_data_def.h"
#include "avatar.h"
#include "cata_utility.h"
#include "catch/catch.hpp"
#include "client_screen_support.h"
#include "coordinates.h"
#include "dimension_info.h"
#include "filesystem.h"
#include "fresh_world.h"
#include "game.h"
#include "game/map_constants.h"
#include "game/world_type.h"
#include "game_client/client_memory.h"
#include "iexamine.h"
#include "input.h"
#include "map/map.h"
#include "map/mapbuffer.h"
#include "map/mapbuffer_registry.h"
#include "map/submap.h"
#include "output.h"
#include "overmap/overmap.h"
#include "overmap/overmapbuffer.h"
#include "overmap/overmapbuffer_registry.h"
#include "regional_settings.h"
#include "state_helpers.h"
#include "type_id.h"

#include <memory>
#include <optional>

namespace {

/// Whether exp-server put anything on the overmap. A blank one is all default terrain.
auto has_contents(const overmap& om) -> bool {
    const auto blank = om.get_settings().default_oter.id();
    for (auto x = 0; x < OMAPX; ++x) {
        for (auto y = 0; y < OMAPY; ++y) {
            if (om.ter({x, y, 0}) != blank) { return true; }
        }
    }
    return false;
}

} // namespace

/// A new portal makes the overmap of a dimension that nobody has entered. It took the region of
/// the player's world, and that overmap stays when somebody enters.
TEST_CASE("a portal makes its destination in the region of its world", "[overmap][dimension]") {
    clear_all_state();
    const auto place = format_world(save_format::V2_COMPRESSED_SQLITE3);
    const auto screen = client_screen_test::screen_guard{};
    const auto type = world_type_id("test_desert_world");
    const auto dim = dimension_id(type.str());
    const auto pos = get_avatar().bub_pos() + point_east;
    const auto split = project_remain<coords::sm>(bub_to_abs(pos));
    const auto inside = split.remainder;
    auto* const square = MAPBUFFER.lookup_submap(split.quotient_tripoint);
    REQUIRE(square != nullptr);
    auto tile = std::make_unique<portal_tile>();
    tile->target_dim_id = dim;
    tile->dynamic_special = overmap_special_id("test_special_args");
    auto& portal = *tile;
    square->active_furniture[inside].reset(tile.release());
    // Yes to the unknown destination, no to the step through it.
    auto asked = 0;
    game_client::memory::set_input_provider([&](const int /*timeout*/) {
        ++asked;
        return input_event(asked == 1 ? 'Y' : 'N', input_event_t::keyboard);
    });
    const auto cleanup = on_out_of_scope([&] {
        game_client::memory::set_input_provider({});
        square->active_furniture.erase(inside);
        unload_overmapbuffer_dimension(dim);
    });

    iexamine::portal(get_avatar(), pos);

    REQUIRE(portal.linked);
    const auto made = get_overmapbuffer(dim).get_om_global(
        project_to<coords::omt>(portal.target_pos));
    const auto& home =
        ACTIVE_OVERMAP_BUFFER.get_om_global(get_avatar().abs_omt_pos()).om->get_settings();
    CHECK(made.om->get_settings().id == type->region_settings_id);
    CHECK(made.om->get_settings().id != home.id);
}

/// A pocket dimension has only what its owner put there, but the world around it goes on. From
/// inside, a new overmap of home was blank, and it was saved so. From home, one of the pocket was
/// full.
TEST_CASE("a pocket dimension alone has blank overmaps", "[overmap][dimension][slow]") {
    clear_all_state();
    const auto place = format_world(save_format::V2_COMPRESSED_SQLITE3);
    const auto origin = player_reality_bubble_origin();
    const auto pocket = dimension_id("pocket_blank_" + get_pid_string());
    auto data = pocket_dimension_data{};
    const auto target = get_avatar().abs_omt_pos();
    data.entry_point = project_combine(target, point_omt_ms(SEEX, SEEY));
    data.bounds = dimension_bounds{
        .min_bound = project_to<coords::sm>(target),
        .max_bound = project_to<coords::sm>(target) + point_rel_sm::south_east(),
        .boundary_terrain = ter_str_id("t_pd_border"),
        .boundary_overmap_terrain = oter_str_id("pd_border"),
    };
    const auto go_home = [&] {
        return g->travel_to_dimension(dimension_id(), world_type_id(), std::nullopt, origin);
    };
    const auto cleanup = on_out_of_scope([&] {
        go_home();
        g->delete_dimension(pocket);
        clear_all_state();
    });
    REQUIRE(g->travel_to_dimension(
        pocket, world_type_id("pocket_dimension"), data,
        project_to<coords::sm>(data.entry_point)
            - tripoint_rel_sm(g_half_mapsize, g_half_mapsize, 0)));

    CHECK(has_contents(get_overmapbuffer(dimension_id()).get(point_abs_om(7, 7))));

    REQUIRE(go_home());
    CHECK_FALSE(has_contents(get_overmapbuffer(pocket).get(point_abs_om(7, 7))));
}
