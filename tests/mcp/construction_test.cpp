#include "activity_actor_definitions.h"
#include "avatar.h"
#include "calendar.h"
#include "cata_utility.h"
#include "catalua.h"
#include "catch/catch.hpp"
#include "client_screen_support.h"
#include "clzones.h"
#include "construction.h"
#include "construction_partial.h"
#include "craft/construction_group.h"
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

#include <algorithm>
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
        open_stack([&] { cata::run_lua_examine("trap", you, site); },
                   [&](const snapshot_t&, const screen_view&) -> input_event {
                       return run_action(questions++ == 0 && !resume ? "NO" : "YES");
                   });
        CHECK(questions == (resume ? 1 : 2));
        CHECK_FALSE(you.activity);
        CHECK((get_map().partial_con_at(site) != nullptr) == resume);
        const auto is_plank = [](const item* it) { return it->typeId() == itype_id("test_plank"); };
        CHECK(std::ranges::count_if(get_map().i_at(standing), is_plank) == (resume ? 0 : 1));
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

/// The sign needs a plank or a panel for its board and two planks for its posts. Each group was
/// checked alone, so that two planks were enough for a sign of three.
TEST_CASE("a construction needs the sum of the groups that share a material", "[construction]") {
    const auto cleanup = on_out_of_scope([] { reset(); });
    auto& you = reset();
    const auto& sign = construction_str_id("test_plank_sign").obj();
    give_planks(you, 2);
    CHECK_FALSE(player_can_build(you, you.crafting_inventory(), sign));
    give_planks(you, 1);
    CHECK(player_can_build(you, you.crafting_inventory(), sign));
}

/// The menu of materials did not close, so that one of them had to be chosen. Closing it must take
/// nothing and leave no site.
TEST_CASE("closing the menu of materials starts no construction", "[construction]") {
    const auto cleanup = on_out_of_scope([] { reset(); });
    const auto ui_state = restore_on_out_of_scope<uistatedata>(uistate);
    uistate = uistatedata{};
    auto& you = reset();
    give_planks(you, 3);
    you.i_add(item::spawn("test_panel"));
    you.invalidate_crafting_inventory();

    const auto screen = screen_guard{};
    auto reads = 0;
    open_stack(
        [] { construction_menu(false); },
        [&](const snapshot_t&, const screen_view& top) -> input_event {
            switch (reads++) {
                case 0:
                    return invoke_event(top, "construction:filter", {.text = plank_sign->name()});
                case 1:
                    return invoke_event(
                        top, "bn:activate:construction:select",
                        {.row = "group:" + plank_sign.str()});
                case 2:
                    return run_action("RIGHT");
                default:
                    return run_action("QUIT");
            }
        });
    CHECK(reads == 4);
    CHECK(you.amount_of(itype_id("test_plank")) == 3);
    CHECK(you.amount_of(itype_id("test_panel")) == 1);
    CHECK(get_map().partial_con_at(site) == nullptr);
    CHECK(get_map().tr_at(site).is_null());
    CHECK_FALSE(you.activity);
}

/// A blueprint zone builds from planks that lie too far away to use. With three of them they must
/// be brought and become a sign, and with two the work must not start.
TEST_CASE("a blueprint fetches the sum of the groups that share a material", "[construction]") {
    const auto planks = GENERATE(2, 3);
    CAPTURE(planks);
    const auto cleanup = on_out_of_scope([] {
        zone_manager::reset_manager();
        reset();
    });
    auto& you = reset();
    zone_manager::reset_manager();
    auto& here = get_map();
    const auto store = standing + tripoint_rel_ms(-12, 0, 0);
    for (const auto _ : std::views::iota(0, planks)) {
        here.add_item(store, item::spawn("test_plank"));
    }
    auto& zones = zone_manager::get_manager();
    const auto add_zone =
        [&](const zone_type_id& type, const tripoint_bub_ms& at,
            const shared_ptr_fast<zone_options>& options) {
            const auto where = bub_to_abs(at);
            zones.add(type.str(), type, your_fac, false, true, where, where, options);
        };
    const auto blueprint = zone_type_id("CONSTRUCTION_BLUEPRINT");
    auto options = zone_options::create(blueprint);
    auto text = std::istringstream{
        R"({"mark":"f_sign","group":"test_plank_sign","index":"test_plank_sign"})"};
    auto json = JsonIn{text};
    options->deserialize(json.get_object());
    add_zone(blueprint, site, options);
    add_zone(zone_type_id("LOOT_WOOD"), store, nullptr);
    zones.cache_data();

    you.assign_activity(activity_id("ACT_MULTIPLE_CONSTRUCTION"));
    for (auto turn = 0; turn < 5000 && you.activity; ++turn) {
        you.set_moves(100);
        you.activity->do_turn(you);
        // The walk to the next place is an own route, not part of the activity.
        if (you.has_destination()) {
            you.setpos(bub_to_abs(you.get_auto_move_route().back()));
            you.start_destination_activity();
        }
        if (!you.activity) { you.resume_backlog_activity(); }
    }
    CHECK_FALSE(you.activity);
    CHECK((here.furn(site) == furn_str_id("f_sign").id()) == (planks == 3));
    CHECK(here.partial_con_at(site) == nullptr);
}

/// Materials are chosen among the combinations of all groups, of which only the first hundred are
/// made. No construction in the data may need more.
TEST_CASE("every construction has few combinations of materials", "[construction]") {
    for (const auto& id : constructions::get_all_sorted()) {
        const auto options = deduped_requirement_data(*id->requirements, recipe_id());
        CAPTURE(id.id().str());
        CHECK_FALSE(options.is_too_complex());
    }
}
