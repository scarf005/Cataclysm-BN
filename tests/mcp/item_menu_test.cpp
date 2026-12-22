#include "avatar.h"
#include "calendar.h"
#include "cata_utility.h"
#include "catch/catch.hpp"
#include "client_screen_support.h"
#include "engine_client/engine_client_contract.h"
#include "engine_client/engine_client_world.h"
#include "engine_client/item_actions.h"
#include "game_client/client_memory.h"
#include "input.h"
#include "item.h"
#include "map/map.h"
#include "map_helpers.h"
#include "player_activity.h"
#include "player_helpers.h"
#include "state_helpers.h"

#include <algorithm>
#include <chrono>
#include <iostream>
#include <optional>
#include <ranges>
#include <string>
#include <vector>

namespace ec = engine_client;

namespace {

constexpr auto standing = tripoint_bub_ms{60, 60, 0};

/// An avatar with a backpack and nothing else, whose dialogs each get the next of `keys` and then
/// Escape.
class carrying {
public:
    explicit carrying(std::vector<int> keys = {}): keys_(std::move(keys)) {
        clear_all_state();
        build_test_map(ter_id("t_floor"));
        auto& you = get_avatar();
        clear_character(you, false);
        you.setpos(map_local_to_abs(get_map(), standing));
        you.worn.push_back(item::spawn("test_backpack"));
        you.set_moves(1000);
        screen_.emplace();
        game_client::memory::set_input_provider([this](const int /*timeout*/) {
            const auto key = reads_ < keys_.size() ? keys_[reads_] : KEY_ESCAPE;
            ++reads_;
            return input_event(key, input_event_t::keyboard);
        });
    }
    carrying(const carrying&) = delete;
    auto operator=(const carrying&) -> carrying& = delete;
    ~carrying() {
        game_client::memory::set_input_provider({});
        // Clearing the state asks questions while a screen is up.
        screen_.reset();
        clear_all_state();
    }

    /// How often a dialog asked for a key.
    auto reads() const -> std::size_t { return reads_; }

private:
    std::vector<int> keys_;
    std::size_t reads_ = 0;
    std::optional<client_screen_test::screen_guard> screen_;
};

/// The row of the items of type `id`, carried or underfoot.
auto row_of(const std::string& id) -> ec::world::item_stack {
    auto stacks = ec::world::item_stacks(get_map(), get_avatar());
    std::ranges::copy(stacks.ground, std::back_inserter(stacks.inventory));
    const auto found = std::ranges::find(stacks.inventory, id, [](const auto& stack) {
        return stack.row.appearance.id.value_or("");
    });
    REQUIRE(found != stacks.inventory.end());
    return *found;
}

auto ids_of(const std::vector<ec::item_action>& actions) -> std::vector<std::string> {
    return actions | std::views::transform(&ec::item_action::id)
         | std::ranges::to<std::vector<std::string>>();
}

auto action_of(const std::string& type, const std::string& id) -> std::optional<ec::item_action> {
    const auto actions = ec::item_actions(row_of(type));
    const auto found = std::ranges::find(actions, id, &ec::item_action::id);
    return found == actions.end() ? std::nullopt : std::optional{*found};
}

auto act(const std::string& type, const std::string& id) -> bool {
    return ec::run_item_operation(
        {.verb = ec::item_verb::act, .item_id = row_of(type).row.id, .action_id = id});
}

/// Lets the activity the avatar has started come to its end.
auto finish_activity() -> void {
    auto& you = get_avatar();
    for (auto turn = 0; you.activity && *you.activity && turn < 200; ++turn) {
        you.set_moves(100);
        while (you.moves > 0 && you.activity && *you.activity) { you.activity->do_turn(you); }
    }
}

} // namespace

/// The menu names a use as the item does, because "Turn on" tells more than "Activate". The test
/// turns a carried lamp on and off again through the names and ids the menu gives.
TEST_CASE("an item's menu turns a lamp on and off", "[client][mcp][engine_client_contract]") {
    const auto game = carrying{};
    get_avatar().i_add(item::spawn("test_lamp"));

    const auto on = action_of("test_lamp", "ACTIVATE");
    REQUIRE(on);
    CHECK(on->label == "Turn on");
    CHECK(on->keys == std::vector<std::string>{"a"});
    CHECK_FALSE(on->reason);
    CHECK(ec::item_actions(row_of("test_lamp")).front().id == "ACTIVATE");
    REQUIRE(act("test_lamp", "ACTIVATE"));

    const auto off = action_of("test_lamp_on", "ACTIVATE");
    REQUIRE(off);
    CHECK(off->label == "Turn off");
    REQUIRE(act("test_lamp_on", "ACTIVATE"));
    row_of("test_lamp");
    CHECK(game.reads() == 0);
}

/// Many lights, the flashlight among them, have no name for their use but the general "Transform",
/// which tells a player nothing.
TEST_CASE("an item's menu names an unnamed switch", "[client][mcp][engine_client_contract]") {
    const auto game = carrying{};
    get_avatar().i_add(item::spawn("test_unnamed_lamp"));

    REQUIRE(action_of("test_unnamed_lamp", "ACTIVATE"));
    CHECK(action_of("test_unnamed_lamp", "ACTIVATE")->label == "Turn on");
}

/// The native use list takes an item from the ground in hand first; so does the menu.
TEST_CASE("an item's menu uses an item on the ground", "[client][mcp][engine_client_contract]") {
    const auto game = carrying{};
    get_map().add_item(standing, item::spawn("test_lamp"));
    REQUIRE_FALSE(row_of("test_lamp").row.slot);

    REQUIRE(act("test_lamp", "ACTIVATE"));

    CHECK(row_of("test_lamp_on").row.slot);
    CHECK(get_map().i_at(standing).empty());
}

/// What cannot be done now stays in the menu with the reason the native action gives, and cannot be
/// run. The test looks for ammunition with a gun before and after the avatar has some, then loads
/// and unloads the gun.
TEST_CASE(
    "an item's menu says why a gun cannot be reloaded, and reloads it",
    "[client][mcp][engine_client_contract]") {
    const auto game = carrying{{'\n', '\n'}};
    auto& you = get_avatar();
    you.wield(item::spawn("test_shotgun"));

    const auto without = action_of("test_shotgun", "RELOAD");
    REQUIRE(without);
    REQUIRE(without->reason);
    CHECK(without->reason->starts_with("You don't have any"));
    CHECK(ids_of(ec::item_actions(row_of("test_shotgun"))).front() == "RELOAD");
    CHECK_FALSE(action_of("test_shotgun", "PART_RELOAD"));
    CHECK_FALSE(action_of("test_shotgun", "UNLOAD"));
    CHECK_FALSE(act("test_shotgun", "RELOAD"));

    you.i_add(item::spawn("test_birdshot", calendar::turn, 20));
    REQUIRE(action_of("test_shotgun", "RELOAD"));
    CHECK_FALSE(action_of("test_shotgun", "RELOAD")->reason);
    REQUIRE(act("test_shotgun", "RELOAD"));
    finish_activity();
    CHECK(you.primary_weapon().ammo_remaining() > 0);

    REQUIRE(act("test_shotgun", "UNLOAD"));
    CHECK(you.primary_weapon().ammo_remaining() == 0);
    CHECK(you.charges_of(itype_id("test_birdshot")) == 20);
}

/// A menu is read from the top, so the main use leads, giving an item away ends it, and what an
/// item is never good for is not in it.
TEST_CASE("an item's menu is in order", "[client][mcp][engine_client_contract]") {
    const auto game = carrying{};
    auto& you = get_avatar();
    you.i_add(item::spawn("test_pipe"));
    you.i_add(item::spawn("test_longshirt"));
    you.i_add(item::spawn("test_rag"));

    const auto pipe = ids_of(ec::item_actions(row_of("test_pipe")));
    CHECK(pipe.front() == "wield");
    CHECK(pipe.back() == "drop");
    for (const auto& never : {"ACTIVATE", "EAT", "READ", "wear", "RELOAD", "UNLOAD", "MEND"}) {
        CAPTURE(never);
        CHECK_FALSE(std::ranges::contains(pipe, never));
    }
    for (const auto& always : {"EXAMINE", "FAVORITE_ADD", "THROW"}) {
        CAPTURE(always);
        CHECK(std::ranges::contains(pipe, always));
    }
    CHECK(ids_of(ec::item_actions(row_of("test_longshirt"))).front() == "wear");
    CHECK(ids_of(ec::item_actions(row_of("test_backpack"))).front() == "take_off");
    CHECK(ids_of(ec::item_actions(row_of("test_rag"))).front() == "ACTIVATE");

    // Every entry of a kind stands with the others of it.
    auto groups = std::vector<std::string>{};
    for (const auto& action : ec::item_actions(row_of("test_longshirt"))) {
        if (groups.empty() || groups.back() != action.group) { groups.push_back(action.group); }
    }
    auto distinct = groups;
    std::ranges::sort(distinct);
    CHECK(std::ranges::adjacent_find(distinct) == distinct.end());
}

/// The native lists refuse to drop or throw what stays in hand and say why.
TEST_CASE(
    "an item's menu says why an item stays in hand", "[client][mcp][engine_client_contract]") {
    const auto game = carrying{};
    auto& you = get_avatar();
    you.wield(item::spawn("test_no_unwield"));
    you.i_add(item::spawn("test_pipe"));

    for (const auto& id : {"unwield", "THROW", "drop"}) {
        CAPTURE(id);
        const auto action = action_of("test_no_unwield", id);
        REQUIRE(action);
        CHECK(action->reason);
    }
    REQUIRE(action_of("test_pipe", "wield"));
    CHECK(action_of("test_pipe", "wield")->reason);
}

/// Items that differ in the favorite mark make two rows, so marking one of three would split the
/// row the player pointed at.
TEST_CASE("an item's menu marks its whole row", "[client][mcp][engine_client_contract]") {
    const auto game = carrying{};
    for (const auto _ : std::views::iota(0, 3)) { get_avatar().i_add(item::spawn("test_pipe")); }

    REQUIRE(act("test_pipe", "FAVORITE_ADD"));

    const auto row = row_of("test_pipe");
    CHECK(row.items.size() == 3);
    CHECK(std::ranges::all_of(row.items, &item::is_favorite));
    CHECK(action_of("test_pipe", "FAVORITE_REMOVE"));
    CHECK_FALSE(action_of("test_pipe", "FAVORITE_ADD"));
}

/// Eating takes one portion and asks nothing about good food.
TEST_CASE("an item's menu eats food", "[client][mcp][engine_client_contract]") {
    const auto game = carrying{};
    auto& you = get_avatar();
    // One who is full is asked.
    you.set_stored_kcal(1000);
    you.i_add(item::spawn("test_auto_consume_food_later", calendar::turn, 2));
    const auto before = you.charges_of(itype_id("test_auto_consume_food_later"));

    CHECK(ids_of(ec::item_actions(row_of("test_auto_consume_food_later"))).front() == "EAT");
    REQUIRE(act("test_auto_consume_food_later", "EAT"));
    finish_activity();

    CHECK(you.charges_of(itype_id("test_auto_consume_food_later")) == before - 1);
}

/// A verb of a row has an operation of its own, and its entry is listed only so that the menu is
/// complete.
TEST_CASE("an item's menu runs no verb of a row", "[client][mcp][engine_client_contract]") {
    const auto game = carrying{};
    get_avatar().i_add(item::spawn("test_pipe"));

    REQUIRE(action_of("test_pipe", "drop"));
    CHECK_FALSE(act("test_pipe", "drop"));
    CHECK_FALSE(act("test_pipe", "OPEN_ITEM_IN_HHG"));
    CHECK_FALSE(act("test_pipe", ""));
}

/// The rows go out with every state, the menu only when it is asked for. The numbers say what each
/// costs with 200 stacks.
TEST_CASE("the cost of item rows and menus", "[.][benchmark][mcp]") {
    const auto game = carrying{};
    auto& you = get_avatar();
    you.set_mutation(trait_id("DEBUG_STORAGE"));
    for (const auto at : std::views::iota(0, 200)) {
        auto pipe = item::spawn(at % 2 == 0 ? "test_pipe" : "test_lamp");
        pipe->set_var("row", at);
        you.i_add(std::move(pipe));
    }
    const auto measured = [](const char* what, const auto& run) {
        const auto start = std::chrono::steady_clock::now();
        for (const auto _ : std::views::iota(0, 50)) { run(); }
        const auto spent = std::chrono::steady_clock::now() - start;
        std::cout << what << ": " << std::chrono::duration<double, std::micro>(spent).count() / 50
                  << " us" << std::endl;
    };
    const auto stacks = ec::world::item_stacks(get_map(), you);
    std::cout << stacks.inventory.size() << " rows" << std::endl;
    measured("all rows", [&] { ec::world::item_stacks(get_map(), you); });
    measured("one menu", [&] { ec::item_actions(stacks.inventory.back()); });
}
