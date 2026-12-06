// Local reproduction for PR 11171 review findings. Not for upstream.
#include "catch/catch.hpp"
#include "debug.h"
#include "event/achievement.h"
#include "flag.h"
#include "game.h"
#include "init.h"
#include "json.h"
#include "loading_ui.h"
#include "map/map.h"
#include "map_helpers.h"
#include "martialarts.h"
#include "mutation.h"
#include "utils/generic_factory.h"
#include "vehicle/veh_type.h"
#include "vehicle/vehicle.h"
#include "worldfactory.h"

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

} // namespace

/// Each mutation category lists a trait once; finalize must not append the same trait repeatedly.
TEST_CASE("pr11171_mutation_category_has_no_duplicates", "[pr11171]") {
    REQUIRE_FALSE(mutations_category.empty());
    for (const auto& [cat, list] : mutations_category) {
        const auto unique = std::set<trait_id>(list.begin(), list.end());
        INFO(cat.str() << ": " << list.size() << " entries, " << unique.size() << " unique");
        CHECK(list.size() == unique.size());
    }
}

/// A technique that requires a missing buff must be reported by its own check().
TEST_CASE("pr11171_technique_check_reports_its_own_missing_buff", "[pr11171]") {
    auto tec = ma_technique();
    tec.id = matec_id("pr11171_tec");
    tec.reqs.req_buffs.insert(mabuff_id("pr11171_missing_buff_tec"));
    const auto msg = capture_debugmsg_during([&]() { tec.check(); });
    CHECK(count_of(msg, "pr11171_missing_buff_tec") == 1);
}

/// One buff with one missing required buff must produce one error in the buff consistency pass.
TEST_CASE("pr11171_buff_check_reports_one_bad_buff_once", "[pr11171]") {
    auto is = std::istringstream(
        R"({"type":"martial_art_buff","id":"pr11171_buff","name":"x",)"
        R"("description":"x","req_buffs":["pr11171_missing_buff_buff"]})");
    auto jsin = JsonIn(is);
    auto jo = jsin.get_object();
    jo.allow_omitted_members();
    auto loaded = false;
    for (const auto& [type, load] : generic_factory_base::get_all_loaders()) {
        if (type == "martial_art_buff") {
            load(jo, "dda");
            loaded = true;
        }
    }
    REQUIRE(loaded);
    auto msg = std::string();
    for (const auto& [name, check] : generic_factory_base::get_all_checkers()) {
        if (name == "Martial Art buffs") { msg = capture_debugmsg_during(check); }
    }
    INFO("messages naming the missing buff: " << count_of(msg, "pr11171_missing_buff_buff"));
    CHECK(count_of(msg, "pr11171_missing_buff_buff") == 1);
}

/// A spawned car copies engine caches from its blueprint; they must match a fresh enable_refresh().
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

/// Unloading data must empty generic factories, and loading the world again must finalize cleanly.
TEST_CASE("pr11171_unload_then_reload", "[.][pr11171_reload]") {
    const auto flags_before = json_flag::get_all().size();
    DynamicDataLoader::get_instance().unload_data();
    INFO("json_flag count before unload: "
         << flags_before << ", after: " << json_flag::get_all().size());
    CHECK(json_flag::get_all().empty());

    auto ui = loading_ui(false);
    const auto msg = capture_debugmsg_during([&]() {
        init::load_world_modfiles(ui, g->get_active_world(), SAVE_ARTIFACTS);
    });
    INFO("'multiple times' debugmsg count on reload: " << count_of(msg, "multiple times"));
    INFO("reload debugmsg head: " << msg.substr(0, 600));
    CHECK(count_of(msg, "multiple times") == 0);
    CHECK(json_flag::get_all().size() == flags_before);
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
