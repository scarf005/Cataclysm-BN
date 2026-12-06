// Control run on the PR 11171 merge base for the review repro. Not for upstream.
#include "catch/catch.hpp"
#include "construction.h"
#include "debug.h"
#include "event/achievement.h"
#include "game/disease.h"
#include "json.h"
#include "map/map.h"
#include "map_helpers.h"
#include "martialarts.h"
#include "mutation.h"
#include "scent_map.h"
#include "vehicle/veh_type.h"
#include "vehicle/vehicle.h"

#include <set>
#include <sstream>

namespace {

auto count_of(const std::string& hay, const std::string& needle) -> size_t {
    auto n = size_t{0};
    for (size_t pos = hay.find(needle); pos != std::string::npos; pos = hay.find(needle, pos + 1)) {
        ++n;
    }
    return n;
}

/// Parses one JSON object and passes it to `load`.
template <typename F> void load_json(const std::string& json, F load) {
    auto is = std::istringstream(json);
    auto jsin = JsonIn(is);
    auto jo = jsin.get_object();
    jo.allow_omitted_members();
    load(jo);
}

} // namespace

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

/// A technique that requires a missing buff is reported once by check_martialarts() on the merge
/// base.
TEST_CASE("pr11171_technique_check_reports_its_own_missing_buff", "[pr11171]") {
    load_json(R"({"type":"technique","id":"test_pr11171_tec","name":"x",)"
              R"("req_buffs":["test_pr11171_missing_buff_tec"]})",
              [](const JsonObject& jo) { load_technique(jo, "dda"); });
    const auto msg = capture_debugmsg_during([]() { check_martialarts(); });
    CHECK(count_of(msg, "test_pr11171_missing_buff_tec") == 1);
}

/// A disease with an unknown symptom effect is reported on the merge base.
TEST_CASE("pr11171_disease_check_reports_bad_symptoms", "[pr11171]") {
    load_json(R"({"type":"disease_type","id":"test_pr11171_disease",)"
              R"("symptoms":"test_pr11171_missing_effect","affected_bodyparts":[]})",
              [](const JsonObject& jo) { disease_type::load_disease_type(jo, "dda"); });
    const auto msg = capture_debugmsg_during([]() { disease_type::check_disease_consistency(); });
    CHECK(count_of(msg, "test_pr11171_missing_effect") == 1);
}

/// A scent type with an unknown species is reported on the merge base.
TEST_CASE("pr11171_scent_check_reports_bad_species", "[pr11171]") {
    load_json(R"({"type":"scent_type","id":"test_pr11171_scent",)"
              R"("receptive_species":["test_pr11171_missing_species"]})",
              [](const JsonObject& jo) { scent_type::load_scent_type(jo, "dda"); });
    const auto msg = capture_debugmsg_during([]() { scent_type::check_scent_consistency(); });
    CHECK(count_of(msg, "test_pr11171_missing_species") == 1);
}

/// A construction whose `using` requirement is blacklisted is not listed on the merge base.
TEST_CASE("pr11171_construction_using_blacklisted_requirement_is_hidden", "[pr11171]") {
    const auto con = construction_str_id("test_pr11171_con");
    REQUIRE(con.is_valid());
    REQUIRE(con->is_blacklisted());
    const auto& sorted = constructions::get_all_sorted();
    const auto listed = std::ranges::count_if(sorted, [&](const construction_id& id) {
        return id.is_valid() && id->id == con;
    });
    INFO("test_pr11171_con entries in get_all_sorted(): " << listed);
    CHECK(listed == 0);
}
