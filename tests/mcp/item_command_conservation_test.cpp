#include "avatar.h"
#include "avatar_action.h"
#include "calendar.h"
#include "cata_utility.h"
#include "catch/catch.hpp"
#include "client_screen_support.h"
#include "engine_client/engine_client_contract.h"
#include "engine_client/engine_client_world.h"
#include "engine_client/item_actions.h"
#include "item.h"
#include "item_conservation.h"
#include "map/map.h"
#include "map_helpers.h"
#include "player_helpers.h"
#include "state_helpers.h"
#include "vehicle/vehicle.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <iostream>
#include <ranges>
#include <string>
#include <string_view>

namespace {

constexpr auto standing = tripoint_bub_ms{60, 60, 0};

/// An empty square and a character with nothing, wearing a backpack.
auto reset() -> avatar& {
    auto& here = get_map();
    auto& you = get_avatar();
    for (const auto& at : here.points_in_radius(standing, 2)) {
        if (const auto veh = here.veh_at(at)) { here.destroy_vehicle(&veh->vehicle()); }
        here.i_clear(at);
    }
    you.cancel_activity();
    you.inv_clear();
    you.worn.clear();
    if (you.is_armed()) { you.remove_primary_weapon(); }
    you.set_part_hp_cur(bodypart_id("arm_l"), you.get_part_hp_max(bodypart_id("arm_l")));
    you.setpos(map_local_to_abs(here, standing));
    you.set_moves(1000);
    you.worn.push_back(item::spawn("test_backpack"));
    return you;
}

auto ground(detached_ptr<item>&& thing) -> void { get_map().add_item(standing, std::move(thing)); }
auto charged(const std::string& id, const int charges) -> detached_ptr<item> {
    return item::spawn(id, calendar::turn, charges);
}
auto bucket_of_water(const int charges = 4) -> detached_ptr<item> {
    auto bucket = item::spawn("test_bucket");
    bucket->put_in(charged("water_clean", charges));
    return bucket;
}
auto grenades(avatar& you, const int idle, const int live) -> void {
    for (const auto _ : std::views::iota(0, idle + live)) { you.i_add(item::spawn("grenade")); }
    auto& stack = *you.inv_const_slice().back();
    for (auto* thing : stack | std::views::take(live)) { thing->convert(itype_id("grenade_act")); }
}
auto wield(avatar& you, detached_ptr<item>&& thing) -> void {
    you.wield(std::move(thing));
    you.set_moves(1000);
}
auto fill(avatar& you) -> void {
    while (you.volume_capacity() - you.volume_carried()
           >= item::spawn_temporary("test_pipe")->volume()) {
        you.i_add(item::spawn("test_pipe"));
    }
}

auto item_states() -> std::vector<item_conservation::state> {
    return {
        {"a charges stack wielded, carried elsewhere and on the ground",
         [] {
             auto& you = reset();
             wield(you, charged("test_platinum_bit", 30));
             ground(charged("test_platinum_bit", 20));
         }},
        {"a stack whose first item is active, equal items on the ground",
         [] {
             auto& you = reset();
             grenades(you, 2, 1);
             ground(item::spawn("grenade"));
         }},
        {"filled buckets in hand and on the ground",
         [] {
             auto& you = reset();
             wield(you, bucket_of_water());
             // Not the amount in hand, so that swapping the two shows.
             ground(bucket_of_water(2));
             ground(item::spawn("test_pipe"));
         }},
        {"a filled bucket in the inventory",
         [] {
             auto& you = reset();
             you.i_add(bucket_of_water());
         }},
        {"a holster with a gun, carried",
         [] {
             auto& you = reset();
             auto vest = item::spawn("test_multi_holster");
             vest->put_in(item::spawn("glock_19"));
             you.i_add(std::move(vest));
             wield(you, item::spawn("test_pipe"));
         }},
        {"a full inventory",
         [] {
             auto& you = reset();
             fill(you);
             wield(you, item::spawn("test_lucern_hammer"));
             ground(charged("test_platinum_bit", 20000));
             ground(item::spawn("test_longshirt"));
         }},
        {"items that stay on and stay in hand",
         [] {
             auto& you = reset();
             you.worn.push_back(item::spawn("test_no_takeoff"));
             wield(you, item::spawn("test_no_unwield"));
             ground(item::spawn("hammer"));
         }},
        {"one usable arm",
         [] {
             auto& you = reset();
             wield(you, item::spawn("test_pipe"));
             you.set_part_hp_cur(bodypart_id("arm_l"), 0);
             ground(item::spawn("test_lucern_hammer"));
         }},
        {"a cart on the square",
         [] {
             auto& you = reset();
             REQUIRE(get_map().add_vehicle(vproto_id("shopping_cart"), standing, 0_degrees, 0, 0));
             you.i_add(item::spawn("test_longshirt"));
             wield(you, item::spawn("test_pipe"));
         }},
    };
}

/// Every verb each row offers, for one item, two and the whole row.
auto item_commands() -> item_conservation::family {
    return {.name = "item command", .offered = [] {
                auto result = std::vector<item_conservation::command>{};
                auto stacks = engine_client::world::item_stacks(get_map(), get_avatar());
                std::ranges::copy(stacks.ground, std::back_inserter(stacks.inventory));
                for (const auto& stack : stacks.inventory) {
                    const auto& row = stack.row;
                    for (const auto& name : row.actions) {
                        const auto verb = *engine_client::item_verb_named(name);
                        auto counts = std::set<std::uint64_t>{1};
                        if (verb == engine_client::item_verb::pickup
                            || verb == engine_client::item_verb::drop) {
                            const auto all = row.count.value_or(1);
                            counts.insert({std::min<std::uint64_t>(2, all), all});
                        }
                        for (const auto count : counts) {
                            auto movable = std::set<std::string>{};
                            for (const auto* thing : stack.items) {
                                movable.merge(item_conservation::types_of(*thing));
                            }
                            const auto& you = get_avatar();
                            // A new weapon puts the old one away, and what does not fit may be
                            // wielded when it is picked up.
                            if ((verb == engine_client::item_verb::wield
                                 || verb == engine_client::item_verb::pickup)
                                && you.is_armed()) {
                                movable.merge(item_conservation::types_of(you.primary_weapon()));
                            }
                            // What no longer fits falls out when storage comes off.
                            if (row.slot == "worn" && stack.items.front()->get_storage() > 0_ml) {
                                for (const auto* carried : you.inv_const_slice()) {
                                    for (const auto* thing : *carried) {
                                        movable.merge(item_conservation::types_of(*thing));
                                    }
                                }
                            }
                            const auto operation = engine_client::
                                item_operation{.verb = verb, .item_id = row.id, .count = count};
                            result.push_back(
                                {.label = name + " " + std::to_string(count) + " of "
                                        + row.slot.value_or("ground") + " " + row.name,
                                 .movable = std::move(movable),
                                 .run = [operation] {
                                     engine_client::run_item_operation(operation);
                                 }});
                        }
                    }
                }
                return result;
            }};
}

/// Every carried or lying item's types: loading, unloading and throwing also move what they fill or
/// empty, and what falls when it no longer fits.
auto all_types() -> std::set<std::string> {
    auto result = std::set<std::string>{};
    auto stacks = engine_client::world::item_stacks(get_map(), get_avatar());
    std::ranges::copy(stacks.ground, std::back_inserter(stacks.inventory));
    for (const auto& stack : stacks.inventory) {
        for (const auto* thing : stack.items) { result.merge(item_conservation::types_of(*thing)); }
    }
    return result;
}

/// The entries of each row's menu that move or mark items. Eating, using, salvaging and taking
/// apart change amounts by design.
auto item_menu_commands() -> item_conservation::family {
    static constexpr auto kept = std::array<
        std::string_view,
        7>{"RELOAD", "PART_RELOAD", "UNLOAD", "THROW", "FAVORITE_ADD", "CHANGE_SIDE", "MEND"};
    return {.name = "item menu", .offered = [] {
                auto result = std::vector<item_conservation::command>{};
                auto stacks = engine_client::world::item_stacks(get_map(), get_avatar());
                std::ranges::copy(stacks.ground, std::back_inserter(stacks.inventory));
                for (const auto& stack : stacks.inventory) {
                    // The menu for a liquid offers to drink it first.
                    if (stack.items.front()->contents_made_of(LIQUID)) { continue; }
                    for (const auto& action : engine_client::item_actions(stack)) {
                        if (action.reason || !std::ranges::contains(kept, action.id)) { continue; }
                        const auto operation = engine_client::item_operation{
                            .verb = engine_client::item_verb::act,
                            .item_id = stack.row.id,
                            .action_id = action.id};
                        result.push_back(
                            {.label = action.id + " of " + stack.row.slot.value_or("ground") + " "
                                    + stack.row.name,
                             .movable = all_types(),
                             // The native actions take the item in hand before they ask.
                             .costs_when_refused = true,
                             .run = [operation] { engine_client::run_item_operation(operation); }});
                    }
                }
                return result;
            }};
}

auto item_menu_states() -> std::vector<item_conservation::state> {
    auto result = item_states();
    result.push_back(
        {"a loaded gun in hand, more shells carried and on the ground", [] {
             auto& you = reset();
             auto gun = item::spawn("test_shotgun");
             gun->ammo_set(itype_id("test_birdshot"), 3);
             wield(you, std::move(gun));
             you.i_add(charged("test_birdshot", 20));
             ground(charged("test_buckshot", 20));
         }});
    result.push_back(
        {"a full inventory and a loaded gun on the ground", [] {
             auto& you = reset();
             fill(you);
             auto gun = item::spawn("test_shotgun");
             gun->ammo_set(itype_id("test_birdshot"), 3);
             ground(std::move(gun));
             ground(charged("test_birdshot", 5));
         }});
    return result;
}

} // namespace

TEST_CASE(
    "item commands neither create, lose nor misplace items",
    "[client][interaction][mcp][engine_client_contract][conservation]") {
    // Cleared before and after the screen is on: clearing a character may ask questions.
    const auto cleared = [] {
        clear_all_state();
        clear_character(get_avatar(), false);
    };
    cleared();
    const auto cleanup = on_out_of_scope(cleared);
    const auto screen = client_screen_test::screen_guard{};

    const auto started = std::chrono::steady_clock::now();
    const auto seen = item_conservation::explore(item_states(), item_commands());
    const auto seconds =
        std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - started)
            .count();
    std::cout << "conservation: " << seen.runs << " branches, " << seen.behind_runs
              << " with a client behind, " << seen.cut << " cut, " << seconds << " s" << std::endl;

    auto failures = std::string{};
    for (const auto& failure : seen.failures) { failures += failure + "\n"; }
    CAPTURE(seen.runs, seen.cut);
    INFO(failures);
    CHECK(seen.failures.empty());
}

/// Loading, unloading and throwing hand items to native code that asks questions on the way, and a
/// client can answer or leave at any of them. The test takes every short branch and counts all
/// items before and after.
TEST_CASE(
    "the actions of an item's menu neither create nor lose items",
    "[client][interaction][mcp][engine_client_contract][conservation]") {
    // Cleared before and after the screen is on: clearing a character may ask questions.
    const auto cleared = [] {
        clear_all_state();
        clear_character(get_avatar(), false);
    };
    cleared();
    const auto cleanup = on_out_of_scope(cleared);
    const auto screen = client_screen_test::screen_guard{};

    const auto started = std::chrono::steady_clock::now();
    const auto seen = item_conservation::
        explore(item_menu_states(), item_menu_commands(), {.depth = 2, .runs = 60});
    const auto seconds =
        std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - started)
            .count();
    std::cout << "menu conservation: " << seen.runs << " branches, " << seen.behind_runs
              << " with a client behind, " << seen.cut << " cut, " << seconds << " s" << std::endl;

    auto failures = std::string{};
    for (const auto& failure : seen.failures) { failures += failure + "\n"; }
    CAPTURE(seen.runs, seen.cut);
    INFO(failures);
    CHECK(seen.failures.empty());
}

/// Wielding a holster asked whether to draw what it holds, and after No the same question came
/// again from a second place. One No must be enough to hold the holster itself.
TEST_CASE("wielding a loaded holster asks once whether to draw", "[holster][wield]") {
    const auto cleanup = on_out_of_scope([] { clear_all_state(); });
    clear_all_state();
    clear_character(get_avatar(), false);
    auto& you = reset();
    auto vest = item::spawn("test_multi_holster");
    vest->put_in(item::spawn("glock_19"));
    auto& carried = you.i_add(std::move(vest));

    const auto screen = client_screen_test::screen_guard{};
    auto questions = 0;
    client_screen_test::open_stack(
        [&] { avatar_action::wield(carried); },
        [&](const auto&, const auto&) {
            ++questions;
            return client_screen_test::run_action("NO");
        });
    CHECK(questions == 1);
    CHECK(you.primary_weapon().typeId() == itype_id("test_multi_holster"));
}

/// Taking clothes off used up moves before the question whether to drop them for lack of room. A
/// No must cost nothing, and a Yes must still take the time.
TEST_CASE("clothes that stay on after all cost no moves", "[wear]") {
    const auto cleanup = on_out_of_scope([] { clear_all_state(); });
    clear_all_state();
    clear_character(get_avatar(), false);
    auto& you = reset();
    you.worn.push_back(item::spawn("test_longshirt"));
    auto& shirt = *you.worn.back();
    fill(you);
    you.set_moves(1000);
    const auto drop = GENERATE(false, true);
    CAPTURE(drop);

    const auto screen = client_screen_test::screen_guard{};
    auto questions = 0;
    client_screen_test::open_stack(
        [&] { avatar_action::takeoff(you, shirt); },
        [&](const auto&, const auto&) {
            ++questions;
            return client_screen_test::run_action(drop ? "YES" : "NO");
        });
    CHECK(questions == 1);
    CHECK((you.get_moves() < 1000) == drop);
    if (drop) { process_activity(you); }
    CHECK(you.is_wearing(itype_id("test_longshirt")) != drop);
}
