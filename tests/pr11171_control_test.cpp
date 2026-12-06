// Control run on the PR 11171 merge base for the review repro. Not for upstream.
#include "catch/catch.hpp"
#include "event/achievement.h"
#include "map/map.h"
#include "map_helpers.h"
#include "mutation.h"
#include "vehicle/veh_type.h"
#include "vehicle/vehicle.h"

#include <set>

/// Each mutation category lists a trait once on the merge base.
TEST_CASE("pr11171_mutation_category_has_no_duplicates", "[pr11171]") {
    REQUIRE_FALSE(mutations_category.empty());
    for (const auto& [cat, list] : mutations_category) {
        const auto unique = std::set<trait_id>(list.begin(), list.end());
        INFO(cat.str() << ": " << list.size() << " entries, " << unique.size() << " unique");
        CHECK(list.size() == unique.size());
    }
}

/// A spawned car copies engine caches from its blueprint; they match a fresh enable_refresh() on
/// the merge base.
TEST_CASE("pr11171_spawned_car_engine_cache", "[pr11171]") {
    const auto blueprint_engines = vproto_id("car")->blueprint->engines.size();
    clear_map();
    auto* veh =
        get_map().add_vehicle(vproto_id("car"), tripoint_bub_ms(60, 60, 0), 0_degrees, 0, 0);
    REQUIRE(veh != nullptr);
    const auto spawned_engines = veh->engines.size();
    const auto spawned_wheels = veh->wheelcache.size();
    veh->suspend_refresh();
    veh->enable_refresh();
    INFO("blueprint engines " << blueprint_engines << ", spawned engines " << spawned_engines
                              << ", after refresh " << veh->engines.size());
    INFO("spawned wheels " << spawned_wheels << ", after refresh " << veh->wheelcache.size());
    CHECK(spawned_engines == veh->engines.size());
    CHECK(spawned_wheels == veh->wheelcache.size());
}

/// Achievement requirements must run finalize() so a requirement that can turn false is marked.
TEST_CASE("pr11171_achievement_requirements_are_finalized", "[pr11171]") {
    auto marked = 0;
    for (const auto& a : achievement::get_all()) {
        for (const auto& r : a.requirements()) {
            if (r.becomes_false) { ++marked; }
        }
    }
    INFO("requirements with becomes_false: " << marked);
    CHECK(marked > 0);
}
