#include "avatar.h"
#include "cata_utility.h"
#include "catch/catch.hpp"
#include "coordinates.h"
#include "game.h"
#include "game_constants.h"
#include "item.h"
#include "map/map.h"
#include "map/mapbuffer.h"
#include "map/submap.h"
#include "state_helpers.h"
#include "type_id.h"
#include "units.h"
#include "vehicle/vehicle.h"

#include <algorithm>
#include <memory>
#include <ranges>
#include <utility>

extern bool disable_mapgen;

namespace {

/// A frame, with a tow cable if it is one of a pair.
auto put_vehicle(const tripoint_abs_ms& place, const bool cable) -> vehicle& {
    auto& here = get_map();
    auto* const veh =
        here.add_vehicle(vproto_id("none"), abs_to_map_local(here, place), 0_degrees, 0, 0);
    REQUIRE(veh != nullptr);
    REQUIRE(veh->install_part({0, 0, 0}, vpart_id("frame_vertical"), true) >= 0);
    if (cable) { REQUIRE(veh->install_part({0, 0, 0}, vpart_id("hd_tow_cable"), true) >= 0); }
    here.add_vehicle_to_cache(veh);
    return *veh;
}

/// Drops the squares around a place as the game does for one that the player left long ago.
/// Without `save`, the server keeps what it has of them.
auto unload(const tripoint_abs_ms& place, const bool save = true) -> void {
    // Mapgen that is off also keeps the squares out of a save.
    const auto restore_mapgen = restore_on_out_of_scope(disable_mapgen);
    disable_mapgen = false;
    MAPBUFFER.unload_omt(project_to<coords::omt>(place), save);
    REQUIRE(MAPBUFFER.lookup_submap_in_memory(project_to<coords::sm>(place)) == nullptr);
}

auto save_squares() -> void {
    const auto restore_mapgen = restore_on_out_of_scope(disable_mapgen);
    disable_mapgen = false;
    MAPBUFFER.save();
}

/// The only vehicle on the square of a place, which is read again if it was unloaded.
auto vehicle_near(const tripoint_abs_ms& place) -> vehicle& {
    auto* const square = MAPBUFFER.lookup_submap(project_to<coords::sm>(place));
    REQUIRE(square != nullptr);
    REQUIRE(square->vehicles.size() == 1);
    return *square->vehicles.front();
}

/// The first tile of the overmap square in the middle of the map.
auto middle_square() -> tripoint_abs_ms {
    const auto middle = map_local_to_abs(get_map(), tripoint_bub_ms(60, 60, 0));
    return project_to<coords::ms>(project_to<coords::omt>(middle));
}

/// Where the map stands when a case begins. It goes back there at the end.
struct map_place {
    map_place() { clear_all_state(); }
    map_place(const map_place&) = delete;
    auto operator=(const map_place&) -> map_place& = delete;
    ~map_place() {
        go_back();
        clear_all_state();
        forget_saved_vehicles();
    }

    /// The server keeps the squares that a case has saved, for every later case in the process.
    /// Gives it the squares again now that no vehicle is on them.
    auto forget_saved_vehicles() const -> void {
        const auto west = project_to<coords::omt>(middle_square());
        const auto squares = {west, west + tripoint_east};
        for (const auto& omt : squares) {
            const auto base = project_to<coords::sm>(omt);
            for (const auto offset : {point_zero, point_east, point_south, point_south_east}) {
                // One without a change would not be written.
                if (auto* const sm = MAPBUFFER.lookup_submap_in_memory(base + offset)) {
                    sm->is_uniform = false;
                }
            }
        }
        leave();
        {
            const auto restore_mapgen = restore_on_out_of_scope(disable_mapgen);
            disable_mapgen = false;
            for (const auto& omt : squares) { MAPBUFFER.unload_omt(omt, true); }
        }
        go_back();
    }

    auto leave() const -> void { here.load(origin + point_rel_sm(here.getmapsize() + 1, 0), true); }
    auto go_back() const -> void { here.load(origin, true); }

    map& here = get_map();
    const point_abs_sm origin = here.get_abs_sub();
};

/// Two vehicles that a tow cable joins, eight tiles apart, on one overmap square or on two.
struct towed_pair {
    explicit towed_pair(const bool on_one_square)
        : tower_at(middle_square() + tripoint_rel_ms(on_one_square ? 8 : 20, 3, 0)),
          towed_at(tower_at + tripoint_rel_ms(8, 0, 0)),
          tower(&put_vehicle(tower_at, true)),
          towed(&put_vehicle(towed_at, true)) {
        REQUIRE((project_to<coords::omt>(tower_at) == project_to<coords::omt>(towed_at))
                == on_one_square);
        REQUIRE(tower->tow_data.set_towing(tower, towed));
        REQUIRE(tower->is_towing());
        REQUIRE(towed->is_towed());
    }

    /// What the save of the towed vehicle says while the two are linked.
    auto saved_point() const -> tripoint_bub_ms { return abs_to_map_local(get_map(), tower_at); }

    const tripoint_abs_ms tower_at;
    const tripoint_abs_ms towed_at;
    vehicle* tower;
    vehicle* towed;
};

/// Saves the pair, reads it again and links it as the start of a saved game does.
auto save_and_reopen(const map_place& start, const towed_pair& pair) -> void {
    save_squares();
    start.leave();
    unload(pair.tower_at, false);
    unload(pair.towed_at, false);
    start.go_back();
    g->validate_linked_vehicles();
}

/// Moves a vehicle that is five tiles from the east edge so far off the map that no part of its
/// overmap square is on it.
auto roll_off_map(vehicle& veh, const int south = 0) -> void {
    auto& here = get_map();
    const auto way = tripoint_rel_ms(5 + 2 * SEEX, south, 0);
    const auto end = veh.abs_ms_location() + way;
    const auto square = project_to<coords::sm>(end);
    if (MAPBUFFER.lookup_submap_in_memory(square) == nullptr) {
        auto made = std::make_unique<submap>(square, here.get_bound_dimension());
        made->set_all_ter(ter_id("t_grass"));
        REQUIRE(MAPBUFFER.add_submap(square, made));
    }
    REQUIRE(here.displace_vehicle(veh, way));
    REQUIRE(veh.abs_ms_location() == end);
}

auto near_east_edge(const int y) -> tripoint_abs_ms {
    auto& here = get_map();
    return map_local_to_abs(here, tripoint_bub_ms(here.getmapsize() * SEEX - 5, y, 0));
}

} // namespace

/// Each of the two keeps a pointer to the other. The squares leave the memory one after the other,
/// and writing the towed one read the tower, which was gone.
TEST_CASE("a towed vehicle is saved after its tower has left the memory", "[map][vehicle]") {
    const auto start = map_place();
    const auto pair = towed_pair(false);
    start.leave();

    unload(pair.tower_at);
    // To go on would read the tower.
    REQUIRE(pair.towed->tow_data.get_towed_by() == nullptr);
    CHECK_FALSE(pair.towed->is_towed());
    CHECK(pair.towed->has_tow_attached());

    SECTION("its square leaves the memory as well") { unload(pair.towed_at); }
    SECTION("the game is saved while it is still there") {
        save_squares();
        unload(pair.towed_at, false);
    }

    CHECK(vehicle_near(pair.towed_at).tow_data.other_towing_point == pair.saved_point());
    CHECK(vehicle_near(pair.tower_at).tow_data.other_towing_point == tripoint_bub_ms::zero());
}

TEST_CASE("a tower is saved after its towed vehicle has left the memory", "[map][vehicle]") {
    const auto start = map_place();
    const auto pair = towed_pair(false);
    start.leave();

    unload(pair.towed_at);
    REQUIRE(pair.tower->tow_data.get_towed() == nullptr);
    CHECK_FALSE(pair.tower->is_towing());
    CHECK(pair.tower->has_tow_attached());

    SECTION("its square leaves the memory as well") { unload(pair.tower_at); }
    SECTION("the game is saved while it is still there") {
        save_squares();
        unload(pair.tower_at, false);
    }

    CHECK(vehicle_near(pair.towed_at).tow_data.other_towing_point == pair.saved_point());
    CHECK(vehicle_near(pair.tower_at).tow_data.other_towing_point == tripoint_bub_ms::zero());
}

TEST_CASE("a towed pair on one square is saved with its link", "[map][vehicle]") {
    const auto start = map_place();
    const auto pair = towed_pair(true);
    start.leave();

    unload(pair.tower_at);

    CHECK(vehicle_near(pair.towed_at).tow_data.other_towing_point == pair.saved_point());
    CHECK(vehicle_near(pair.tower_at).tow_data.other_towing_point == tripoint_bub_ms::zero());
}

/// The turns after the return ask the vehicle that stayed for the other one.
TEST_CASE("the player returns to a pair of which one had left the memory", "[map][vehicle]") {
    const auto tower_left = GENERATE(true, false);
    CAPTURE(tower_left);
    const auto start = map_place();
    const auto pair = towed_pair(false);
    start.leave();
    unload(tower_left ? pair.tower_at : pair.towed_at);
    // Only the one that stayed can be asked.
    if (tower_left) {
        REQUIRE(pair.towed->tow_data.get_towed_by() == nullptr);
    } else {
        REQUIRE(pair.tower->tow_data.get_towed() == nullptr);
    }

    start.go_back();
    start.here.vehmove();

    CHECK(start.here.get_vehicles().size() == 2);
    CHECK_FALSE(vehicle_near(pair.tower_at).is_towing());
    CHECK_FALSE(vehicle_near(pair.towed_at).is_towed());
}

/// The towed vehicle remembers where the cable went, so the next start of the game links the two.
TEST_CASE("a later load links a pair again whose tower had left the memory", "[map][vehicle]") {
    const auto start = map_place();
    const auto pair = towed_pair(false);
    start.leave();
    unload(pair.tower_at);
    REQUIRE(pair.towed->tow_data.get_towed_by() == nullptr);
    start.go_back();

    save_and_reopen(start, pair);

    auto& tower = vehicle_near(pair.tower_at);
    auto& towed = vehicle_near(pair.towed_at);
    CHECK(tower.tow_data.get_towed() == &towed);
    CHECK(towed.tow_data.get_towed_by() == &tower);
}

/// The vehicle that now tows still remembered its own tower, so the load linked both ways.
TEST_CASE("a pair tied the other way round keeps the new direction", "[map][vehicle]") {
    const auto start = map_place();
    const auto pair = towed_pair(false);
    start.leave();
    unload(pair.tower_at);
    REQUIRE(pair.towed->tow_data.get_towed_by() == nullptr);
    start.go_back();
    REQUIRE(pair.towed->tow_data.set_towing(pair.towed, &vehicle_near(pair.tower_at)));

    save_and_reopen(start, pair);

    auto& before_tower = vehicle_near(pair.tower_at);
    auto& before_towed = vehicle_near(pair.towed_at);
    CHECK(before_towed.tow_data.get_towed() == &before_tower);
    CHECK(before_tower.tow_data.get_towed_by() == &before_towed);
    CHECK(before_towed.tow_data.get_towed_by() == nullptr);
    CHECK(before_tower.tow_data.get_towed() == nullptr);
}

/// Only the newest cable of a tower or of a towed vehicle pulls. The vehicle that was tied before
/// kept its pointer, and a save read it after the other vehicle was destroyed.
TEST_CASE("a new cable unlinks the vehicle that was tied before", "[map][vehicle]") {
    const auto start = map_place();
    const auto pair = towed_pair(false);
    auto& other = put_vehicle(pair.towed_at + tripoint_rel_ms(0, 4, 0), true);
    auto* const tower = pair.tower;
    auto* const towed = pair.towed;

    SECTION("the tower gets another vehicle to tow") {
        REQUIRE(tower->tow_data.set_towing(tower, &other));

        CHECK(tower->tow_data.get_towed() == &other);
        CHECK(other.tow_data.get_towed_by() == tower);
        REQUIRE(towed->tow_data.get_towed_by() == nullptr);
        CHECK(towed->has_tow_attached());
        start.here.destroy_vehicle(tower);
        CHECK(other.tow_data.get_towed_by() == nullptr);
    }
    SECTION("the towed vehicle gets another tower") {
        REQUIRE(tower->tow_data.set_towing(&other, towed));

        CHECK(other.tow_data.get_towed() == towed);
        CHECK(towed->tow_data.get_towed_by() == &other);
        REQUIRE(tower->tow_data.get_towed() == nullptr);
        CHECK(tower->has_tow_attached());
        start.here.destroy_vehicle(towed);
        CHECK(other.tow_data.get_towed() == nullptr);
    }
    SECTION("two saved vehicles name the same tower") {
        tower->tow_data.clear_towing();
        towed->tow_data.clear_towing();
        for (auto* const veh : {towed, &other}) {
            veh->tow_data.other_towing_point = pair.saved_point();
        }
        g->validate_linked_vehicles();

        const auto* const pulled = tower->tow_data.get_towed();
        REQUIRE((pulled == towed || pulled == &other));
        auto* const left = pulled == towed ? &other : towed;
        CHECK(pulled->tow_data.get_towed_by() == tower);
        REQUIRE(left->tow_data.get_towed_by() == nullptr);
        start.here.destroy_vehicle(tower);
        CHECK(pulled->tow_data.get_towed_by() == nullptr);
    }

    // Asks each vehicle that is left for the other one.
    save_squares();
}

/// The one in the middle told only the vehicle that it tows. Its own tower kept a pointer to it and
/// read it on the next move.
TEST_CASE("both neighbors in a chain let go of a destroyed vehicle", "[map][vehicle]") {
    const auto start = map_place();
    auto& here = start.here;
    const auto pair = towed_pair(false);
    auto& first = put_vehicle(pair.tower_at + tripoint_rel_ms(-8, 0, 0), true);
    auto* const middle = pair.tower;
    auto* const last = pair.towed;
    REQUIRE(first.tow_data.set_towing(&first, middle));
    REQUIRE(middle->is_towing());
    REQUIRE(middle->is_towed());

    here.destroy_vehicle(middle);

    // To go on would read the destroyed vehicle.
    REQUIRE(first.tow_data.get_towed() == nullptr);
    REQUIRE(last->tow_data.get_towed_by() == nullptr);
    // A vehicle that stands is not moved.
    first.velocity = 100;
    last->velocity = 100;
    CHECK(here.move_vehicle(first, tripoint_rel_ms(0, 1, 0), first.face) == &first);
    CHECK(here.move_vehicle(*last, tripoint_rel_ms(0, 1, 0), last->face) == last);
    CHECK_FALSE(first.is_towing());

    here.destroy_vehicle(last);
    here.destroy_vehicle(&first);
    CHECK(here.get_vehicles().empty());
}

/// The place of the tower belongs to the cable, as a link does.
TEST_CASE("a split takes the place of the tower along with the cable", "[map][vehicle]") {
    const auto start = map_place();
    const auto pair = towed_pair(false);
    start.leave();
    unload(pair.tower_at);
    REQUIRE(pair.towed->tow_data.get_towed_by() == nullptr);
    start.go_back();
    auto& towed = *pair.towed;
    REQUIRE(towed.install_part({1, 0, 0}, vpart_id("frame_vertical"), true) >= 0);
    REQUIRE(towed.tow_data.unloaded_tower == pair.tower_at);

    // The first frame and the cable on it.
    REQUIRE(towed.split_vehicles({{0, 1}}));

    auto vehicles = start.here.get_vehicles();
    const auto split_off = std::ranges::find_if(vehicles, [&](const wrapped_vehicle& veh) {
        return veh.v != &towed && veh.v->has_tow_attached()
            && veh.v->abs_ms_location() != pair.tower_at;
    });
    REQUIRE(split_off != vehicles.end());
    CHECK(split_off->v->tow_data.unloaded_tower == pair.tower_at);
    CHECK_FALSE(towed.tow_data.unloaded_tower);
}

/// The saved point counts from the corner of the map of its time. Any vehicle can be there later.
TEST_CASE("a load does not link a vehicle that has no tow cable", "[map][vehicle]") {
    const auto start = map_place();
    const auto place = middle_square() + tripoint_rel_ms(8, 3, 0);
    const auto cable_on_first = GENERATE(true, false);
    CAPTURE(cable_on_first);
    auto& first = put_vehicle(place, cable_on_first);
    auto& second = put_vehicle(place + tripoint_rel_ms(8, 0, 0), !cable_on_first);
    second.tow_data.other_towing_point = abs_to_map_local(start.here, place);

    g->validate_linked_vehicles();

    CHECK(first.tow_data.get_towed() == nullptr);
    CHECK(second.tow_data.get_towed_by() == nullptr);
}

TEST_CASE("a load does not link a vehicle to itself", "[map][vehicle]") {
    const auto start = map_place();
    const auto place = middle_square() + tripoint_rel_ms(8, 3, 0);
    auto& veh = put_vehicle(place, true);
    veh.tow_data.other_towing_point = abs_to_map_local(start.here, place);

    g->validate_linked_vehicles();

    CHECK(veh.tow_data.get_towed() == nullptr);
    CHECK(veh.tow_data.get_towed_by() == nullptr);
}

/// A vehicle that rolls off the map stays listed until the map moves. Its square can leave the
/// memory before that, and the next turn read the vehicle.
TEST_CASE("the map forgets a vehicle that rolled away and left the memory", "[map][vehicle]") {
    const auto start = map_place();
    auto& here = start.here;
    auto& stays = put_vehicle(map_local_to_abs(here, tripoint_bub_ms(60, 60, 0)), false);
    auto* const rolls = &put_vehicle(near_east_edge(60), false);
    roll_off_map(*rolls);
    const auto end = rolls->abs_ms_location();
    const auto& cache = here.get_cache_ref(0);
    REQUIRE(cache.vehicle_list.contains(rolls));
    here.dirty_vehicle_list.insert(rolls);

    unload(end, false);

    CHECK(cache.vehicle_list.contains(&stays));
    CHECK(here.veh_at(tripoint_bub_ms(60, 60, 0)));
    CHECK_FALSE(here.dirty_vehicle_list.contains(rolls));
    CHECK(std::ranges::none_of(cache.veh_cached_parts | std::views::values, [&](const auto& part) {
        return part.first == rolls;
    }));
    REQUIRE_FALSE(cache.vehicle_list.contains(rolls));
    here.vehmove();
    CHECK(here.get_vehicles().size() == 1);
}

/// The rope of a ladder is found by its tile, also when another vehicle holds that tile.
TEST_CASE("the map forgets the rope of a vehicle that left the memory", "[map][vehicle]") {
    const auto start = map_place();
    auto& here = start.here;
    auto* const hangs = &put_vehicle(near_east_edge(60), false);
    REQUIRE(hangs->install_part({0, 0, 0}, vpart_id("ladder_3"), true) >= 0);
    auto* const covers = &put_vehicle(near_east_edge(62), false);
    roll_off_map(*hangs);
    roll_off_map(*covers, -2);
    const auto end = hangs->abs_ms_location();
    // The parts can stand beside the point of the vehicle.
    const auto top = abs_to_map_local(here, hangs->abs_part_location(0));
    const auto& tiles = here.get_cache_ref(0).veh_cached_parts;
    REQUIRE(tiles.contains(top));
    REQUIRE(tiles.at(top).first == covers);
    REQUIRE(here.has_rope_at(top));
    REQUIRE(here.has_rope_at(top + tripoint_below));

    unload(end, false);

    CHECK_FALSE(here.has_rope_at(top));
    CHECK_FALSE(here.has_rope_at(top + tripoint_below));
}

/// The game keeps the vehicle under remote control for the rest of the turn.
TEST_CASE("the player loses a remote vehicle that left the memory", "[map][vehicle]") {
    const auto start = map_place();
    auto& you = get_avatar();
    auto remote = item::spawn(itype_id("remotevehcontrol"));
    remote->activate();
    you.i_add(std::move(remote));
    auto* const rolls = &put_vehicle(near_east_edge(60), false);
    // Without it the move off the map already ends the control.
    REQUIRE(rolls->install_part({0, 0, 0}, vpart_id("robot_controls"), true) >= 0);
    g->setremoteveh(rolls);
    REQUIRE(g->remoteveh() == rolls);
    roll_off_map(*rolls);
    REQUIRE(g->remoteveh() == rolls);

    unload(rolls->abs_ms_location(), false);

    CHECK(g->remoteveh() == nullptr);
    CHECK(you.get_value("remote_controlling_vehicle").empty());
}
