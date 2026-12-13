#include "../src/map/map.h"
#include "cached_options.h"
#include "calendar.h"
#include "cata_utility.h"
#include "catch/catch.hpp"
#include "coordinates.h"
#include "game.h"
#include "map_helpers.h"
#include "monster.h"
#include "state_helpers.h"
#include "type_id.h"
#include "units.h"

#include <vector>

namespace {

const auto player_pos = tripoint_bub_ms(60, 60, 0);
const auto glow_pos = tripoint_bub_ms(64, 60, 0);
const auto moved_glow_pos = tripoint_bub_ms(60, 64, 0);

/// Puts a roof near the player at noon and a glowing monster on the player's level, and builds
/// the caches until a build changes no lightmap.
auto settle_map() -> monster& {
    clear_all_state();
    auto& here = get_map();
    g->place_player(player_pos);
    calendar::turn = calendar::turn_zero + 12_hours;
    g->reset_light_level();
    here.ter_set(tripoint_bub_ms(60, 63, 1), ter_id("t_floor"));
    here.build_map_cache(player_pos.z());
    auto& glowing = spawn_test_monster("mon_test_glowing", glow_pos);
    here.build_map_cache(player_pos.z());
    here.build_map_cache(player_pos.z());
    return glowing;
}

/// Moves the glowing monster, so that the next build rebuilds only the player's level, builds the
/// caches and returns the lightmap of that level.
auto lightmap_after_moving(monster& glowing) -> std::vector<float> {
    auto& here = get_map();
    glowing.setpos(moved_glow_pos);
    here.build_map_cache(player_pos.z());
    return here.access_cache(player_pos.z()).lm;
}

/// The lightmap of the player's level after a complete recalculation.
auto full_lightmap() -> std::vector<float> {
    auto& here = get_map();
    here.invalidate_lightmap_caches();
    here.build_map_cache(player_pos.z());
    return here.access_cache(player_pos.z()).lm;
}

} // namespace

/// Checks that a light source that moves on an otherwise unchanged level gives the lightmap of a
/// complete recalculation, while the build reuses the sunlight of that level. The test settles
/// the map, moves the glowing monster and compares the lightmap with a complete recalculation.
TEST_CASE("moved_light_source_matches_full_lightmap", "[lightmap][sunlight]") {
    const auto restore_colored_lighting = restore_on_out_of_scope(colored_lighting);
    const auto restore_angled_sunlight = restore_on_out_of_scope(angled_sunlight_shadows);
    colored_lighting = false;
    angled_sunlight_shadows = true;
    auto& glowing = settle_map();

    const auto built = lightmap_after_moving(glowing);

    CHECK(built == full_lightmap());
    clear_creatures();
}

/// Checks that a change of the sunlight inputs builds the sunlight again, also when the moved
/// light source rebuilds only the player's level. The test settles the map, puts a roof above
/// the player, parks a roofed car, or moves the sun, moves the glowing monster and compares the
/// lightmap with a complete recalculation.
TEST_CASE("changed_sunlight_input_matches_full_lightmap", "[lightmap][sunlight]") {
    const auto restore_colored_lighting = restore_on_out_of_scope(colored_lighting);
    const auto restore_angled_sunlight = restore_on_out_of_scope(angled_sunlight_shadows);
    colored_lighting = false;
    angled_sunlight_shadows = true;
    auto& glowing = settle_map();
    auto& here = get_map();

    SECTION("a roof appears above the player") {
        here.ter_set(tripoint_bub_ms(60, 61, 1), ter_id("t_floor"));
    }
    SECTION("a roofed car parks next to the player") {
        REQUIRE(here.add_vehicle(vproto_id("car"), tripoint_bub_ms(52, 58, 0), 0_degrees, 0, 0));
    }
    SECTION("the sun moves for a minute") { calendar::turn += 1_minutes; }
    const auto built = lightmap_after_moving(glowing);

    CHECK(built == full_lightmap());
    clear_creatures();
    clear_vehicles();
}
