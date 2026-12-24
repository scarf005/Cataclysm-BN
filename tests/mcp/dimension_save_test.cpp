#include "avatar.h"
#include "catacharset.h"
#include "catch/catch.hpp"
#include "coordinates.h"
#include "fluid_grid.h"
#include "fresh_world.h"
#include "game.h"
#include "map/map.h"
#include "map/mapbuffer.h"
#include "map/mapbuffer_registry.h"
#include "overmap/overmap.h"
#include "overmap/overmapbuffer.h"
#include "overmap/overmapbuffer_registry.h"
#include "state_helpers.h"
#include "type_id.h"
#include "world.h"

#include <iterator>
#include <ostream>
#include <string>

namespace {

/// A fresh world and a second dimension in it, with the player at home.
struct two_dimensions {
    two_dimensions()
        : place(save_format::V2_COMPRESSED_SQLITE3),
          other("other_" + get_pid_string()) {}
    two_dimensions(const two_dimensions&) = delete;
    auto operator=(const two_dimensions&) -> two_dimensions& = delete;
    ~two_dimensions() {
        go(dimension_id());
        g->delete_dimension(other);
    }
    auto go(const dimension_id& to) const -> bool {
        const auto type = to.is_empty() ? world_type_id() : world_type_id("default");
        return g->travel_to_dimension(to, type, std::nullopt, origin);
    }

    format_world place;
    dimension_id other;
    const tripoint_abs_sm origin = player_reality_bubble_origin();
};

/// What the saved overmap of `at` says about pipes and liquids.
auto saved_fluid(const dimension_id& dimension, const tripoint_abs_omt& at) -> std::string {
    auto text = std::string{};
    REQUIRE(g->get_active_world()->read_overmap(
        dimension.str(), project_to<coords::om>(at.xy()),
        [&](std::istream& in) { text.assign(std::istreambuf_iterator<char>(in), {}); }));
    const auto from = text.find("\"fluid_grid_connections\"");
    const auto to = text.find("\"joins_used\"");
    REQUIRE(from < to);
    return text.substr(from, to - from);
}

/// Where put_water() puts its tank.
auto tank_place() -> tripoint_bub_ms { return get_avatar().bub_pos() + tripoint_rel_ms(3, 0, 0); }

/// A tank with `charges` of water next to the player, and a pipe to the square east of it.
/// Returns where the water is.
auto put_water(int charges) -> tripoint_abs_omt {
    auto& here = get_map();
    // Clearing overmaps drops what the pipes have cached until the next load.
    fluid_grid::load(here);
    here.furn_set(tank_place(), furn_str_id("test_fluid_tank"));
    fluid_grid::load(here);
    const auto at = project_to<coords::omt>(map_local_to_abs(here, tank_place()));
    REQUIRE(fluid_grid::add_grid_connection(at, at + point_east));
    REQUIRE(fluid_grid::add_liquid_charges(at, itype_id("water"), charges) == charges);
    return at;
}

auto water_at(const tripoint_abs_omt& at) -> int {
    return fluid_grid::liquid_charges_at(at, itype_id("water"));
}

} // namespace

/// The pipes and liquids of all dimensions were in one store, keyed by position alone, and every
/// travel emptied it.
TEST_CASE("travel there and back keeps the liquids of home", "[dimension][save][fluid]") {
    clear_all_state();
    const auto two = two_dimensions();
    const auto at = put_water(10);
    REQUIRE(g->save(false));
    const auto expected = saved_fluid(dimension_id(), at);
    REQUIRE_THAT(expected, Catch::Matchers::Contains("water"));

    REQUIRE(two.go(two.other));
    REQUIRE(two.go(dimension_id()));

    CHECK(saved_fluid(dimension_id(), at) == expected);
    fluid_grid::load(get_map());
    CHECK(water_at(at) == 10);
}

TEST_CASE("a save in another dimension keeps the liquids of home", "[dimension][save][fluid]") {
    clear_all_state();
    const auto two = two_dimensions();
    const auto at = put_water(10);
    REQUIRE(two.go(two.other));
    const auto expected = saved_fluid(dimension_id(), at);
    REQUIRE_THAT(expected, Catch::Matchers::Contains("water"));

    REQUIRE(g->save(false));

    CHECK(saved_fluid(dimension_id(), at) == expected);
}

TEST_CASE("two dimensions keep their own liquids at the same place", "[dimension][save][fluid]") {
    clear_all_state();
    const auto two = two_dimensions();
    const auto at = put_water(10);
    REQUIRE(two.go(two.other));
    const auto expected = saved_fluid(dimension_id(), at);
    REQUIRE(put_water(4) == at);
    CHECK(water_at(at) == 4);
    get_overmapbuffer(dimension_id()).get_om_global(at);

    REQUIRE(g->save(false));

    CHECK(saved_fluid(dimension_id(), at) == expected);
    const auto there = saved_fluid(two.other, at);
    CHECK_THAT(there, Catch::Matchers::Contains("water"));
    CHECK(there != expected);
}

/// Dropping the overmaps of one dimension unbound the pipes of all, and the next tank that changed
/// ended the game.
TEST_CASE("dropping another dimension leaves the pipes bound", "[dimension][fluid]") {
    clear_all_state();
    const auto two = two_dimensions();
    const auto at = put_water(10);
    auto& here = get_map();
    const auto touch = [&] {
        here.furn_set(tank_place() + point_south, furn_str_id("test_fluid_tank"));
        here.furn_set(tank_place() + point_south, furn_str_id("f_null"));
    };

    get_overmapbuffer(two.other).get_om_global(at);
    get_overmapbuffer(two.other).clear();
    touch();
    CHECK(water_at(at) == 10);

    REQUIRE(two.go(two.other));
    REQUIRE(two.go(dimension_id()));
    REQUIRE(g->delete_dimension(two.other));
    touch();
    CHECK(water_at(at) == 10);
}

/// Saves of before can hold the pipes of another dimension. They load as pipes that lead nowhere,
/// and the liquid that was lost stays lost.
TEST_CASE("an overmap saved with foreign pipes loads", "[dimension][save][fluid]") {
    clear_all_state();
    const auto two = two_dimensions();
    const auto at = put_water(10);
    REQUIRE(g->save(false));
    const auto pos = project_to<coords::om>(at.xy());
    auto text = std::string{};
    REQUIRE(g->get_active_world()->read_overmap("", pos, [&](std::istream& in) {
        text.assign(std::istreambuf_iterator<char>(in), {});
    }));
    // Pipes with one end only, another dimension's column, and no liquid: as such a save has them.
    const auto from = text.find("\"fluid_grid_connections\"");
    const auto to = text.find("\"joins_used\"");
    REQUIRE(from < to);
    text.replace(
        from, to - from,
        "\"fluid_grid_connections\":[[[2,2,0],[1,0,0]],[[116,128,-1],[0,0,1]]],"
        "\"fluid_grid_storage\":[],");
    g->get_active_world()->start_save_tx();
    g->get_active_world()->write_overmap("", pos, [&](std::ostream& out) { out << text; });
    g->get_active_world()->commit_save_tx();

    get_overmapbuffer(dimension_id()).clear();
    fluid_grid::load(get_map());

    CHECK(water_at(at) == 0);
    CHECK(fluid_grid::grid_at(at).contains(at + point_east));
    CHECK(fluid_grid::add_liquid_charges(at, itype_id("water"), 3) == 3);
    REQUIRE(g->save(false));
}

/// Squares change while a dimension loads, after the pipes are bound to it and before they are
/// loaded. They read their tanks from the buffer of the dimension that was left, found none, and
/// cut the liquid to what no tank holds. No square of this game changes a grid at that time, so
/// this makes the calls of game::load_map itself.
TEST_CASE("a tank that changes while home loads keeps the liquid", "[dimension][fluid]") {
    clear_all_state();
    const auto two = two_dimensions();
    const auto at = put_water(10);
    const auto tank = map_local_to_abs(get_map(), tank_place() + point_south);
    REQUIRE(two.go(two.other));
    const auto bind = [](const dimension_id& to) {
        get_map().bind_dimension(to);
        fluid_grid::bind_dimension(to);
    };

    bind(dimension_id());
    auto& home = MAPBUFFER_REGISTRY.get(dimension_id());
    REQUIRE(home.lookup_submap(project_to<coords::sm>(tank)) != nullptr);
    CHECK(home.set_furn(
        tank, furn_str_id("test_fluid_tank").id(), {.mode = mapbuffer_lookup_mode::resident_only}));
    CHECK(water_at(at) == 10);
    bind(two.other);

    REQUIRE(two.go(dimension_id()));
    CHECK(water_at(at) == 10);
}

/// Resetting a dimension removes what was in it, the pipes and liquids too.
TEST_CASE("a reset dimension keeps no liquid", "[dimension][save][fluid]") {
    clear_all_state();
    const auto two = two_dimensions();
    REQUIRE(two.go(two.other));
    const auto at = put_water(10);
    REQUIRE(two.go(dimension_id()));
    REQUIRE(g->reset_dimension(two.other));

    REQUIRE(two.go(two.other));
    fluid_grid::load(get_map());

    CHECK(water_at(at) == 0);
    CHECK(fluid_grid::grid_at(at).size() == 1);
}
