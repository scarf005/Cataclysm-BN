#include "../src/utils/save_profile.h"
#include "avatar.h"
#include "cata_utility.h"
#include "catch/catch.hpp"
#include "game.h"
#include "map/map.h"
#include "map/mapbuffer.h"
#include "map/mapbuffer_registry.h"
#include "options.h"
#include "state_helpers.h"

#include <cstdio>
#include <cstdlib>
#include <string>

namespace {

auto env_int(const char* name, int fallback) -> int {
    const auto* value = std::getenv(name);
    return value ? std::stoi(value) : fallback;
}

auto ms(int64_t ns) -> double { return static_cast<double>(ns) / 1e6; }

constexpr const char* kind_names[] = {"overmap", "overmap_view", "submap", "map_memory", "other"};

/// Prints one PROFILE line for the save that just ran.
auto print_profile(int side, int round, int64_t total_ns) -> void {
    std::printf("PROFILE side=%d overmaps=%d round=%d total_ms=%.2f loaded_submaps=%zu", side,
                side * side, round, ms(total_ns), MAPBUFFER.loaded_submap_count());
    const auto phase_count =
        std::min(save_profile::phase_count.load(), static_cast<int>(save_profile::phases.size()));
    for (auto i = 0; i < phase_count; ++i) {
        std::printf(" phase.%s_ms=%.2f", save_profile::phases[i].name,
                    ms(save_profile::phases[i].ns));
    }
    for (auto k = 0; k < static_cast<int>(save_profile::kind::count); ++k) {
        const auto& c = save_profile::kinds[k];
        std::printf(
            " %s.writes=%lld %s.serialize_ms=%.2f %s.compress_ms=%.2f %s.raw=%lld %s.stored=%lld",
            kind_names[k], static_cast<long long>(c.writes.load()), kind_names[k],
            ms(c.serialize_ns), kind_names[k], ms(c.compress_ns), kind_names[k],
            static_cast<long long>(c.raw_bytes.load()), kind_names[k],
            static_cast<long long>(c.stored_bytes.load()));
    }
    std::printf(
        " map_db.lock_wait_ms=%.2f map_db.insert_ms=%.2f map_db.commit_ms=%.2f"
        " player_db.insert_ms=%.2f player_db.commit_ms=%.2f\n",
        ms(save_profile::map_db.lock_wait_ns), ms(save_profile::map_db.insert_ns),
        ms(save_profile::map_db.commit_ns), ms(save_profile::player_db.insert_ns),
        ms(save_profile::player_db.commit_ns));
    std::fflush(stdout);
}

} // namespace

/// Explore a square of side x side overmaps for each side from 1 to SAVE_PROFILE_MAX_SIDE
/// (default 4). After each square, save once to write the submaps that were unloaded while
/// exploring. Then time SAVE_PROFILE_ROUNDS (default 3) more saves. At 4 points per overmap, the
/// avatar generates the map at the production reality bubble size and memorizes the terrain
/// within 30 tiles. Each timed save prints one PROFILE line. Benchmark only.
TEST_CASE("save profile", "[.][benchmark][save]") {
    const auto max_side = env_int("SAVE_PROFILE_MAX_SIDE", 4);
    const auto rounds = env_int("SAVE_PROFILE_ROUNDS", 3);
    clear_all_state();
    const auto start_omt = project_to<coords::omt>(get_avatar().abs_pos());
    const auto restore_mapgen = restore_on_out_of_scope<bool>(disable_mapgen);
    const auto cleanup = on_out_of_scope([start_omt] {
        g->resize_reality_bubble_to(get_option<int>("REALITY_BUBBLE_SIZE"));
        g->place_player_overmap(start_omt);
        clear_all_state();
    });
    disable_mapgen = false;
    get_options().cache_to_globals();
    g->resize_reality_bubble_to(get_option<int>("REALITY_BUBBLE_SIZE"));

    auto& you = get_avatar();
    for (auto side = 1; side <= max_side; ++side) {
        for (auto ox = 0; ox < side; ++ox) {
            for (auto oy = 0; oy < side; ++oy) {
                if (ox < side - 1 && oy < side - 1) { continue; }
                for (const auto& [i, j] : {std::pair{0, 0}, {0, 1}, {1, 0}, {1, 1}}) {
                    const auto omt =
                        tripoint_abs_omt(ox * 180 + 45 + 90 * i, oy * 180 + 45 + 90 * j, 0);
                    g->place_player_overmap(omt);
                    const auto center = you.abs_pos();
                    you.prepare_map_memory_region(
                        center + tripoint(-30, -30, 0), center + tripoint(30, 30, 0));
                    for (auto dx = -30; dx <= 30; ++dx) {
                        for (auto dy = -30; dy <= 30; ++dy) {
                            you.memorize_terrain_tile(center + tripoint(dx, dy, 0), "t_dirt", 0, 0);
                        }
                    }
                }
            }
        }
        save_profile::reset();
        const auto flush_start = save_profile::now_ns();
        REQUIRE(g->save(false));
        print_profile(side, 0, save_profile::now_ns() - flush_start);
        for (auto round = 1; round <= rounds; ++round) {
            save_profile::reset();
            const auto start = save_profile::now_ns();
            REQUIRE(g->save(false));
            print_profile(side, round, save_profile::now_ns() - start);
        }
    }
}
