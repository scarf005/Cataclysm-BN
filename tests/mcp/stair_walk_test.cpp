#include "avatar.h"
#include "calendar.h"
#include "cata_utility.h"
#include "catch/catch.hpp"
#include "client_screen_support.h"
#include "coordinates.h"
#include "effect.h"
#include "game.h"
#include "game/bodypart.h"
#include "map/map.h"
#include "map/mapdata.h"
#include "map_helpers.h"
#include "state_helpers.h"
#include "type_id.h"

#include <optional>
#include <string>

namespace {

/// Accepts the walk that is offered when no stairs are here. Returns the stairs it leads to, which
/// come before the step to the other level; nothing when no walk is offered.
auto accepted_walk_to_stairs(const std::string& direction) -> std::optional<tripoint_bub_ms> {
    const auto screen = client_screen_test::screen_guard{};
    auto accepted = false;
    client_screen_test::open_stack(
        [&]() { accepted = g->suggest_auto_walk_to_stairs(g->u, get_map(), direction); },
        [](const auto&, const auto& top) { return client_screen_test::invoke_event(top, "YES"); });
    const auto& route = g->u.get_auto_move_route();
    if (!accepted || route.size() < 2) { return std::nullopt; }
    return route[route.size() - 2];
}

} // namespace

/// The map shows a floor where the avatar remembers stairs: the memory is enough for the offer.
TEST_CASE("a walk is offered to remembered stairs", "[map][stair][autotravel]") {
    clear_all_state();
    const auto cleanup = on_out_of_scope([]() { clear_all_state(); });
    g->u.clear_map_memory();

    const auto origin = tripoint_bub_ms(60, 60, 0);
    const auto remembered_stairs = origin + tripoint_rel_ms::east() * 5;
    auto& here = get_map();

    g->u.setpos(origin);
    here.ter_set(remembered_stairs, ter_id("t_floor"));
    g->u.memorize_terrain_tile(bub_to_abs(remembered_stairs), "t_stairs_up", 0, 0);

    const auto found_stairs = accepted_walk_to_stairs("up");

    REQUIRE(found_stairs);
    CHECK(*found_stairs == remembered_stairs);
}

/// A blind avatar is offered the walk to stairs on the loaded map.
TEST_CASE("a walk is offered to stairs that are not seen", "[map][stair][autotravel]") {
    clear_all_state();
    const auto cleanup = on_out_of_scope([]() { clear_all_state(); });
    g->u.clear_map_memory();

    const auto origin = tripoint_bub_ms(60, 60, 0);
    const auto unseen_stairs = origin + tripoint_rel_ms::east() * 5;
    auto& you = g->u;
    auto& here = get_map();

    you.setpos(origin);
    here.ter_set(unseen_stairs, ter_id("t_stairs_up"));
    // The avatar has seen the stairs before it goes blind, whatever ran before this case.
    const auto noon = calendar::turn_zero + 12_hours;
    set_time(noon);
    REQUIRE(you.sees(unseen_stairs));
    you.add_effect(efftype_id("blind"), 1_days, bodypart_str_id::NULL_ID());
    // As the next turn does: the sight limits first, then the view.
    you.recalc_sight_limits();
    set_time(noon);
    REQUIRE(!you.sees(unseen_stairs));
    const auto found_stairs = accepted_walk_to_stairs("up");

    REQUIRE(found_stairs);
    CHECK(*found_stairs == unseen_stairs);
}

/// A ramp counts as a way down.
TEST_CASE("a walk is offered to a ramp down", "[map][stair][autotravel]") {
    clear_all_state();
    const auto cleanup = on_out_of_scope([]() { clear_all_state(); });

    const auto origin = tripoint_bub_ms(60, 60, 0);
    const auto ramp_down = origin + tripoint_rel_ms::east() * 5;
    auto& you = g->u;
    auto& here = get_map();

    you.setpos(origin);
    here.ter_set(ramp_down, ter_id("t_ramp_down_low"));

    const auto found_stairs = accepted_walk_to_stairs("down");

    REQUIRE(found_stairs);
    CHECK(*found_stairs == ramp_down);
}
