#include "activity_actor_definitions.h"
#include "avatar.h"
#include "calendar.h"
#include "cata_utility.h"
#include "catch/catch.hpp"
#include "client_screen_support.h"
#include "clzones.h"
#include "construction.h"
#include "construction_partial.h"
#include "craft/construction_group.h"
#include "iexamine.h"
#include "inventory.h"
#include "item.h"
#include "json.h"
#include "map/map.h"
#include "map/mapdata.h"
#include "map_helpers.h"
#include "player_activity.h"
#include "player_helpers.h"
#include "requirements.h"
#include "state_helpers.h"
#include "trap.h"
#include "uistate.h"
#include "vehicle/veh_type.h"
#include "vehicle/vehicle.h"
#include "vehicle/vehicle_part.h"
#include "vehicle/vpart_position.h"

#include <memory>
#include <ranges>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace client_screen_test;

constexpr auto standing = tripoint_bub_ms{60, 60, 0};
constexpr auto site = standing + tripoint_rel_ms::east();
const auto plank_sign = construction_group_str_id("test_plank_sign");

auto reset() -> avatar& {
    clear_all_state();
    if (get_map().partial_con_at(site)) { get_map().partial_con_remove(site); }
    auto& you = get_avatar();
    clear_character(you, false);
    you.setpos(map_local_to_abs(get_map(), standing));
    you.worn.push_back(item::spawn("test_backpack"));
    set_time(calendar::turn_zero + 12_hours);
    get_map().build_map_cache(0, true);
    return you;
}

/// Puts unfinished work of `id` with one `material` in it on the site.
auto start_site(const std::string& id, const std::string& material, const int counter) -> void {
    auto work = std::make_unique<partial_con>(site, get_avatar().get_dimension());
    work->id = construction_str_id(id).id();
    work->counter = counter;
    work->components.push_back(item::spawn(material));
    get_map().trap_set(site, trap_str_id("tr_unfinished_construction").id());
    get_map().partial_con_set(site, std::move(work));
}

auto give_planks(avatar& you, const int amount) -> void {
    for (const auto _ : std::views::iota(0, amount)) { you.i_add(item::spawn("test_plank")); }
    you.invalidate_crafting_inventory();
}

} // namespace

/// Work that needs a skill goes on after a break without a check of it, so that a character who
/// lost the skill advances or even finishes it. The character here lacks the skill, and the work
/// must stay as it is, also when one turn is left. Taking the materials back needs no skill.
TEST_CASE("unfinished construction needs the skill to go on", "[construction]") {
    const auto cleanup = on_out_of_scope([] { reset(); });
    auto& you = reset();
    const auto counter = GENERATE(5'000'000, 9'999'999);
    CAPTURE(counter);
    start_site("test_skilled_sign", "test_plank", counter);
    REQUIRE_FALSE(you.meets_skill_requirements(construction_str_id("test_skilled_sign").obj()));

    SECTION("the activity") {
        you.assign_activity(std::make_unique<player_activity>(
            std::make_unique<construction_activity_actor>(bub_to_abs(site))));
        process_activity(you);
        REQUIRE(get_map().partial_con_at(site) != nullptr);
        CHECK(get_map().partial_con_at(site)->counter == counter);
    }
    SECTION("examining the site") {
        const auto resume = GENERATE(true, false);
        const auto screen = screen_guard{};
        auto questions = 0;
        open_stack([&] { iexamine::trap(you, site); },
                   [&](const snapshot_t&, const screen_view&) -> input_event {
                       return run_action(questions++ == 0 && !resume ? "NO" : "YES");
                   });
        CHECK(questions == (resume ? 1 : 2));
        CHECK_FALSE(you.activity);
        CHECK((get_map().partial_con_at(site) != nullptr) == resume);
    }
}

/// The first part of a vehicle came from the last thing that the avatar used up anywhere, not from
/// the frame in the site. Here that is a panel while the site holds a plank, which makes a frame.
TEST_CASE("a new vehicle gets the frame that was put into it", "[construction][vehicle]") {
    const auto cleanup = on_out_of_scope([] { reset(); });
    auto& you = reset();
    const auto last_used = restore_on_out_of_scope<itype_id>(you.lastconsumed);
    you.lastconsumed = itype_id("test_panel");
    start_site("test_vehicle_start", "test_plank", 0);

    const auto screen = screen_guard{};
    auto where = bub_to_abs(site);
    open_stack([&] { complete_construction(you, where); },
               [](const snapshot_t&, const screen_view&) { return run_action("TEXT.QUIT"); });
    const auto built = get_map().veh_at(site);
    REQUIRE(built);
    REQUIRE(built->vehicle().part_count() == 1);
    CHECK(built->vehicle().part(0).info().item == itype_id("test_plank"));
    CHECK(get_map().partial_con_at(site) == nullptr);
}
