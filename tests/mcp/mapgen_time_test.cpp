#include "avatar.h"
#include "catch/catch.hpp"
#include "engine_client/calculation.h"
#include "map/map.h"
#include "map/mapbuffer.h"
#include "map/submap.h"
#include "mapgen/mapgen_server.h"
#include "overmap/overmapbuffer.h"
#include "overmap/overmapbuffer_registry.h"
#include "state_helpers.h"
#include "type_id.h"
#include "world.h"
#include "worldfactory.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <iterator>
#include <map>
#include <nlohmann/json.hpp>
#include <numeric>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

/// Compare the time that the C++ generator and exp-server need for the same squares, in turns, so
/// that the load of the machine is the same for both. Run it by hand with the overmap terrains:
/// MAPGEN_TIME="field road_ns" exp-server --calculate-for cata_test-mcp "[mapgen_time]"
TEST_CASE("the time to make a map in C++ and by exp-server", "[.][mapgen_time]") {
    using clock = std::chrono::steady_clock;
    REQUIRE(calculation::configured_server().port != 0);
    const auto* const names = std::getenv("MAPGEN_TIME");
    REQUIRE(names != nullptr);
    auto words = std::istringstream(names);
    const auto terrains = std::vector<std::string>(std::istream_iterator<std::string>(words), {});
    clear_all_state();
    const auto restore_mapgen = restore_on_out_of_scope(disable_mapgen);
    disable_mapgen = false;
    const auto findings =
        mapgen_server::start_check(world_generator->active_world->info->active_mod_order).get();
    REQUIRE(findings.is_object());
    const auto before = mapgen_server::use(nullptr);
    const auto cleanup = on_out_of_scope([&] { mapgen_server::use(before); });

    auto& buffer = MAPBUFFER;
    auto& overmaps = get_overmapbuffer(buffer.get_dimension_id());
    const auto start =
        project_to<coords::omt>(get_avatar().abs_pos()) + tripoint_rel_omt(20, 40, 0);
    // By the terrain and whether the map has vehicles, then by who made it.
    auto times = std::map<std::pair<std::string, bool>, std::array<std::vector<double>, 2>>{};
    for (const auto turn : {0, 1, 2, 3}) {
        const auto side = turn % 2;
        mapgen_server::use(side == 0 ? nlohmann::json{} : findings);
        for (const auto& terrain : terrains) {
            // The first one of each terrain only warms up.
            for (auto i = -1; i < 60; ++i) {
                const auto at = std::max(i, 0);
                const auto omt = start + tripoint_rel_omt(at % 12 * 2, at / 12 * 2, 0);
                const auto old_terrain = overmaps.ter(omt);
                overmaps.ter_set(omt, oter_id(terrain));
                const auto begin = clock::now();
                const auto is_made = buffer.generate_omt(omt, {}).is_generated();
                const auto time = std::chrono::duration<double, std::milli>(clock::now() - begin);
                CHECK(is_made);
                auto has_vehicles = false;
                for (const auto& corner : {point_zero, point_east, point_south, point_south_east}) {
                    const auto* const sm = buffer.lookup_submap_in_memory(
                        project_to<coords::sm>(omt) + corner);
                    has_vehicles |= sm != nullptr && !sm->vehicles.empty();
                }
                if (i >= 0) { times[{terrain, has_vehicles}][side].push_back(time.count()); }
                buffer.unload_omt(omt, false);
                overmaps.ter_set(omt, old_terrain);
            }
        }
    }
    std::printf("%-20s %-9s %28s %28s\n", "terrain", "vehicles", "C++ n median mean p90 ms",
                "exp n median mean p90 ms");
    for (auto& [kind, sides] : times) {
        std::printf("%-20s %-9s", kind.first.c_str(), kind.second ? "yes" : "no");
        for (auto& all : sides) {
            std::ranges::sort(all);
            const auto count = all.size();
            const auto at = [&](const double part) {
                return count == 0 ? 0.0 : all[static_cast<size_t>(part * (count - 1))];
            };
            const auto sum = std::accumulate(all.begin(), all.end(), 0.0);
            std::printf(" %6zu %6.2f %6.2f %6.2f", count, at(0.5),
                        count == 0 ? 0.0 : sum / static_cast<double>(count), at(0.9));
        }
        std::printf("\n");
    }
    std::fflush(stdout);
}
