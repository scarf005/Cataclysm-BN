#include "avatar.h"
#include "cata_utility.h"
#include "catch/catch.hpp"
#include "coordinates.h"
#include "map/map.h"
#include "map/mapbuffer.h"
#include "map/submap.h"
#include "overmap/discovery.h"
#include "overmap/overmap.h"
#include "overmap/overmapbuffer.h"
#include "overmap/overmapbuffer_registry.h"
#include "state_helpers.h"
#include "type_id.h"
#include "units.h"
#include "vehicle/vehicle.h"

#include <algorithm>
#include <ranges>

namespace {

/// Sees a rock square for the first time, over and over. One in 55 turns into a vein at this depth.
auto becomes_vein(const tripoint_abs_omt& place) -> bool {
    return std::ranges::any_of(std::views::iota(0, 1500), [&](int) {
        ACTIVE_OVERMAP_BUFFER.set_seen(place, false);
        return is_ot_match("omt_ore_vein", ACTIVE_OVERMAP_BUFFER.ter(place), ot_match_type::prefix);
    });
}

} // namespace

/// In the dark the player sees a rock square only on entering it. One in a few dozen was then made
/// anew with a vein, and a vehicle that had been driven in was gone.
TEST_CASE("a vehicle keeps its rock square from turning into a vein", "[overmap][vehicle]") {
    clear_all_state();
    auto& here = get_map();
    const auto place = project_to<coords::omt>(map_local_to_abs(here, tripoint_bub_ms(60, 60, -2)));
    const auto before = ACTIVE_OVERMAP_BUFFER.ter(place);
    const auto was_seen = ACTIVE_OVERMAP_BUFFER.seen(place);
    const auto cleanup = on_out_of_scope([&] {
        ACTIVE_OVERMAP_BUFFER.delete_note(place);
        // Seeing rock could make another vein.
        ACTIVE_OVERMAP_BUFFER.ter_set(place, oter_id("field"));
        ACTIVE_OVERMAP_BUFFER.set_seen(place, was_seen);
        ACTIVE_OVERMAP_BUFFER.ter_set(place, before);
        clear_all_state();
    });
    ACTIVE_OVERMAP_BUFFER.ter_set(place, oter_id("empty_rock"));

    // The second one stands outside and has only its front on the square.
    const auto x = GENERATE(5, -1);
    CAPTURE(x);
    const auto stands_at =
        abs_to_map_local(here, project_to<coords::ms>(place) + tripoint_rel_ms(x, 5, 0));
    const auto front = stands_at + tripoint_rel_ms(1, 0, 0);
    for (const auto& tile : {stands_at, front}) { here.ter_set(tile, ter_id("t_rock_floor")); }
    auto* const veh = here.add_vehicle(vproto_id("none"), stands_at, 0_degrees, 0, 0);
    REQUIRE(veh != nullptr);
    for (const auto part : {0, 1}) {
        REQUIRE(veh->install_part({part, 0, 0}, vpart_id("frame_vertical"), true) >= 0);
    }
    here.add_vehicle_to_cache(veh);
    MAPBUFFER.refresh_vehicle_footprint(veh);
    REQUIRE(here.veh_at(front));

    CHECK_FALSE(becomes_vein(place));

    const auto* const square = MAPBUFFER.lookup_submap_in_memory(
        project_to<coords::sm>(map_local_to_abs(here, stands_at)));
    REQUIRE(square != nullptr);
    REQUIRE(square->vehicles.size() == 1);
    CHECK(square->vehicles.front().get() == veh);
    CHECK(here.ter(front) == ter_id("t_rock_floor"));
    CHECK_FALSE(ACTIVE_OVERMAP_BUFFER.has_note(place));

    here.destroy_vehicle(veh);
    CHECK(becomes_vein(place));
}

/// Defense mode, the tutorial and the debug menu lay out a whole overmap at once, which made no ore
/// before the server kept what is seen. Marks unseen rock many times, both ways, and it must stay
/// rock.
TEST_CASE("marking rock without a look makes no ore", "[overmap]") {
    clear_all_state();
    auto& overmaps = ACTIVE_OVERMAP_BUFFER;
    const auto place = get_avatar().abs_omt_pos() + tripoint_rel_omt(30, 0, -2);
    const auto before = overmaps.ter(place);
    const auto was_seen = overmaps.seen(place);
    const auto mark = [&](const bool seen) {
        auto found = overmap_notes::discovery(overmaps);
        found.mark(place, seen);
        found.commit();
    };
    const auto cleanup = on_out_of_scope([&] {
        mark(was_seen);
        overmaps.ter_set(place, before);
    });
    mark(false);
    overmaps.ter_set(place, oter_id("empty_rock"));

    for (auto i = 0; i < 1500; ++i) { mark(false); }
    mark(true);

    CHECK(overmaps.seen(place));
    CHECK(overmaps.ter(place) == oter_id("empty_rock"));
}
