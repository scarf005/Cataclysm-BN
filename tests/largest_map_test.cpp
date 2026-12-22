#include "avatar.h"
#include "calendar.h"
#include "cata_utility.h"
#include "catch/catch.hpp"
#include "coordinates.h"
#include "game.h"
#include "game/map_constants.h"
#include "map/field_type.h"
#include "map/lightmap.h"
#include "map/map.h"
#include "map/mapbuffer.h"
#include "map/submap_load_manager.h"
#include "map_helpers.h"
#include "options_helpers.h"
#include "state_helpers.h"
#include "type_id.h"
#include "units_angle.h"
#include "vehicle/vehicle.h"
#include "vehicle/vpart_position.h"
#include "vehicle/vpart_range.h"
#include "world.h"

#include <ranges>
#include <string>

namespace {

/// Plays on the largest map a player can choose, on clear ground, with the avatar in the middle.
/// The other cases run on the map of the default size.
class largest_bubble {
public:
    largest_bubble() {
        // Clear all the ground while sight is still short: that costs far less.
        auto& here = get_map();
        here.resize(MAPSIZE);
        here.load(old_origin_, false);
        clear_all_state();
        const auto cleared = here.get_abs_sub();
        const auto middle =
            map_local_to_abs(here, tripoint_bub_ms(HALF_MAPSIZE_X + 6, HALF_MAPSIZE_Y + 6, 0));
        get_avatar().setpos(middle);
        g->resize_reality_bubble_to(REALITY_BUBBLE_SIZE_MAX);
        REQUIRE(get_avatar().abs_pos() == middle);
        REQUIRE(here.get_abs_sub() == cleared);
        REQUIRE(get_map().getmapsize() == MAPSIZE);
        REQUIRE(g_mapsize == MAPSIZE);
    }
    largest_bubble(const largest_bubble&) = delete;
    auto operator=(const largest_bubble&) -> largest_bubble& = delete;
    ~largest_bubble() {
        get_avatar().setpos(old_position_);
        g->resize_reality_bubble_to(old_size_);
        get_map().load(old_origin_, false);
        clear_all_state();
    }

private:
    int old_size_ = g_reality_bubble_size;
    tripoint_abs_ms old_position_ = get_avatar().abs_pos();
    point_abs_sm old_origin_ = get_map().get_abs_sub();
    override_option option_{"REALITY_BUBBLE_SIZE", std::to_string(REALITY_BUBBLE_SIZE_MAX)};
};

const auto last_tile = tripoint_bub_ms(MAPSIZE_X - 1, MAPSIZE_Y - 1, 0);

auto rebuild() -> void {
    auto& here = get_map();
    g->reset_light_level();
    here.invalidate_map_cache(0);
    here.build_map_cache(0);
    here.update_visibility_cache(0);
}

} // namespace

/// Checks that the largest map follows the avatar by one submap: what stood in the last corner
/// keeps its place in the world, and the new last corner is loaded and simulated.
TEST_CASE("the largest map follows the avatar", "[map][largest_map]") {
    const auto bubble = largest_bubble{};
    auto& here = get_map();
    here.furn_set(last_tile, furn_id("f_chair"));
    const auto chair = map_local_to_abs(here, last_tile);
    const auto origin = here.get_abs_sub();

    get_avatar().setpos(get_avatar().bub_pos() + point(SEEX, SEEY));
    g->update_map(get_avatar());

    REQUIRE(here.get_abs_sub() == origin + point(1, 1));
    CHECK(abs_to_map_local(here, chair) == last_tile + point(-SEEX, -SEEY));
    CHECK(here.furn(abs_to_map_local(here, chair)) == furn_id("f_chair"));
    CHECK(here.get_submap_at(last_tile) != nullptr);
    CHECK(submap_loader.is_simulated(
        here.get_bound_dimension(), project_to<coords::sm>(map_local_to_abs(here, last_tile))));
}

/// Checks light in the last corner of the largest map, and sight far beyond the default map.
TEST_CASE(
    "the largest map has light and sight up to its border", "[map][light][vision][largest_map]") {
    const auto bubble = largest_bubble{};
    auto& here = get_map();
    auto& you = get_avatar();
    const auto light_at = [&](const tripoint_bub_ms& p) {
        const auto& level = here.access_cache(p.z());
        return level.lm[level.idx(p.x(), p.y())];
    };

    calendar::turn = calendar::turn_zero;
    rebuild();
    const auto dark = light_at(last_tile);
    here.add_field(last_tile, field_type_id("fd_fire"), 3);
    rebuild();
    CHECK(light_at(last_tile) > dark + 1.0f);
    CHECK(light_at(last_tile + point(-2, 0)) > dark);

    calendar::turn = calendar::turn_zero + 12_hours;
    // Farther than sight reaches on the default map.
    const auto far = you.bub_pos() + point(90, 0);
    const auto beside = you.bub_pos() + point(90, 30);
    rebuild();
    CHECK(you.sees(far));
    CHECK(you.sees(beside));
    for (const auto y : std::views::iota(-3, 4)) {
        here.ter_set(you.bub_pos() + point(45, y), ter_id("t_wall"));
    }
    rebuild();
    CHECK_FALSE(you.sees(far));
    CHECK(you.sees(beside));
}

/// Checks that the map finds each part of a vehicle next to the border of the largest map, also
/// after a move of the vehicle and after the map moved away and back.
TEST_CASE("the largest map keeps a vehicle at its border", "[map][vehicle][largest_map]") {
    const auto bubble = largest_bubble{};
    auto& here = get_map();
    auto& you = get_avatar();
    auto* const car = here.add_vehicle(
        vproto_id("car"), tripoint_bub_ms(MAPSIZE_X - 12, you.bub_pos().y(), 0), 0_degrees, 0, 0);
    REQUIRE(car != nullptr);
    const auto check_parts = [&](vehicle& veh) {
        for (const auto& part : veh.get_all_parts()) {
            const auto p = part.pos();
            REQUIRE(here.inbounds(p));
            const auto found = here.veh_at(p);
            REQUIRE(found);
            CHECK(&found->vehicle() == &veh);
        }
    };
    check_parts(*car);

    car->precalc_mounts(1, 0_degrees, car->pivot_point());
    REQUIRE(here.displace_vehicle(*car, tripoint_rel_ms(3, 0, 0)));
    check_parts(*car);

    for (const auto step : {point(SEEX, 0), point(-SEEX, 0)}) {
        const auto origin = here.get_abs_sub();
        you.setpos(you.bub_pos() + step);
        g->update_map(you);
        REQUIRE(here.get_abs_sub() == origin + point(step.x / SEEX, 0));
        check_parts(*car);
    }
}

/// Checks that the last corner of the largest map comes back from the disk with the save.
TEST_CASE("the largest map comes back with a save", "[map][save][load][largest_map]") {
    const auto bubble = largest_bubble{};
    auto& here = get_map();
    here.furn_set(last_tile, furn_id("f_chair"));
    const auto chair = map_local_to_abs(here, last_tile);
    {
        // The switch also keeps the map out of a save.
        const auto restore_mapgen = restore_on_out_of_scope(disable_mapgen);
        disable_mapgen = false;
        REQUIRE(g->save(false));
    }
    // Only what lies outside the map can leave the memory.
    here.load(here.get_abs_sub() + point_rel_sm(MAPSIZE + 1, 0), false);
    MAPBUFFER.unload_omt(project_to<coords::omt>(chair), false);
    REQUIRE(MAPBUFFER.lookup_submap_in_memory(project_to<coords::sm>(chair)) == nullptr);

    REQUIRE(g->load(save_t::from_save_id(get_avatar().get_save_id())));

    REQUIRE(here.getmapsize() == MAPSIZE);
    REQUIRE(here.inbounds(chair));
    CHECK(here.furn(abs_to_map_local(here, chair)) == furn_id("f_chair"));
}
