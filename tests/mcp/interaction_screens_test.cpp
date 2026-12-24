#include "avatar.h"
#include "catalua.h"
#include "catch/catch.hpp"
#include "client_screen_support.h"
#include "dialogue.h"
#include "dialogue_win.h"
#include "engine_client/engine_client_component.h"
#include "engine_client/item_facts.h"
#include "faction.h"
#include "game.h"
#include "item.h"
#include "map/map.h"
#include "map_helpers.h"
#include "npc.h"
#include "npctrade.h"
#include "pickup.h"
#include "player_activity.h"
#include "player_helpers.h"
#include "state_helpers.h"
#include "trade_win.h"

#include <algorithm>
#include <ranges>
#include <string>
#include <variant>
#include <vector>

namespace {
namespace ec = engine_client;
using namespace client_screen_test;

auto part(const ec::screen_view& screen, const std::string& id) -> const ec::component& {
    REQUIRE(screen.root);
    const auto* const found = ec::find_component(*screen.root, id);
    INFO(id);
    REQUIRE(found != nullptr);
    return *found;
}
template <typename Body>
auto body_of(const ec::screen_view& screen, const std::string& id) -> const Body& {
    const auto& component = part(screen, id);
    REQUIRE(std::holds_alternative<Body>(component.body));
    return std::get<Body>(component.body);
}
auto row_ids(const ec::screen_view& screen, const std::string& id) -> std::vector<std::string> {
    return body_of<ec::list_body>(screen, id).rows | std::views::transform(&ec::row::id)
         | std::ranges::to<std::vector>();
}
auto row_of(const ec::screen_view& screen, const std::string& list, const std::string& id)
    -> const ec::row& {
    const auto& rows = body_of<ec::list_body>(screen, list).rows;
    const auto found = std::ranges::find(rows, id, &ec::row::id);
    INFO(id);
    REQUIRE(found != rows.end());
    return *found;
}
auto text_of(const ec::screen_view& screen, const std::string& id) -> std::string {
    return body_of<ec::text_body>(screen, id).markup;
}
auto offers(const ec::screen_view& screen, const std::string& id) -> bool {
    return std::ranges::contains(screen.affordances, id, &ec::affordance::id);
}
auto has(const std::vector<std::string>& ids, const std::string& id) -> bool {
    return std::ranges::contains(ids, id);
}
auto fresh_avatar() -> avatar& {
    clear_all_state();
    clear_map();
    auto& you = get_avatar();
    clear_character(you, false);
    return you;
}
/// A test talker five squares east of the avatar.
auto talker_beside(avatar& you) -> npc& {
    g->faction_manager_ptr->create_if_needed();
    const auto id = get_map().place_npc(
        you.bub_pos() + point(5, 0), string_id<npc_template>("test_talker"), true);
    g->load_npcs();
    auto* const found = g->find_npc(id);
    REQUIRE(found != nullptr);
    return *found;
}

} // namespace

/// The vending machine lists the items it sells beside the info of the one under the cursor,
/// and the money left as a stat. A client moves the cursor to an item by its row and buys it by
/// activating the row, as the native Enter does: the item moves to the avatar and its row goes.
TEST_CASE(
    "the vending machine publishes its items and sells one a client picks",
    "[interaction_screens][engine_client_component]") {
    auto& you = fresh_avatar();
    // The machine drops a bought item at the avatar's feet when it does not fit their storage.
    REQUIRE_FALSE(you.wear_item(item::spawn("test_backpack"), false));
    auto& card = you.i_add(item::spawn("cash_card"));
    // Enough for both items, so the purchase opens no "can't afford" popup.
    card.charges = 100000;
    const auto spot = you.bub_pos() + point_east;
    get_map().add_item_or_charges(spot, item::spawn("test_longshirt"));
    get_map().add_item_or_charges(spot, item::spawn("test_pants_fur"));
    const auto guard = screen_guard{};
    auto stage = 0;
    open_stack(
        [&] { cata::run_lua_examine("vending", you, spot); },
        [&](const snapshot_t&, const ec::screen_view& screen) {
            switch (stage++) {
                case 0: {
                    CHECK(screen.kind == "vending");
                    const auto ids = row_ids(screen, "vending:items");
                    CHECK(has(ids, "item:test_longshirt"));
                    CHECK(has(ids, "item:test_pants_fur"));
                    CHECK(std::ranges::contains(
                        body_of<ec::panel_body>(screen, "vending").stats, "money",
                        &ec::panel_stat::key));
                    CHECK_FALSE(text_of(screen, "vending:text").empty());
                    return invoke_event(screen, "vending:pick", {.row = "item:test_pants_fur"});
                }
                case 1:
                    CHECK(screen.focus_row == "item:test_pants_fur");
                    REQUIRE(offers(screen, "bn:activate:vending:pick"));
                    return invoke_event(
                        screen, "bn:activate:vending:pick", {.row = "item:test_pants_fur"});
                case 2:
                    CHECK(row_ids(screen, "vending:items")
                          == std::vector<std::string>{"item:test_longshirt"});
                    return run_action("QUIT");
                default:
                    FAIL("the vending machine outlived its quit");
                    return run_action("QUIT");
            }
        });
    CHECK(stage == 3);
    CHECK(you.has_amount(itype_id("test_pants_fur"), 1));
}

/// The pickup menu lists the stacks on the square with their marks, the weight and volume
/// after the pickup as stats, and the info of the stack under the cursor. A client marks a
/// stack by its row as its hotkey does, marks a count of another as typing the count first
/// does, and confirms: the avatar starts to pick up both.
TEST_CASE(
    "the pickup menu publishes its stacks and marks the ones a client picks",
    "[interaction_screens][engine_client_component]") {
    auto& you = fresh_avatar();
    auto& here = get_map();
    here.add_item_or_charges(you.bub_pos(), item::spawn("test_longshirt"));
    here.add_item_or_charges(you.bub_pos(), item::spawn("test_pants_fur"));
    here.add_item_or_charges(you.bub_pos(), item::spawn("test_pants_fur"));
    const auto guard = screen_guard{};
    auto stage = 0;
    open_stack(
        [&] { pickup::pick_up(you.bub_pos(), 0); },
        [&](const snapshot_t&, const ec::screen_view& screen) {
            switch (stage++) {
                case 0: {
                    CHECK(screen.kind == "pickup");
                    const auto ids = row_ids(screen, "pickup:items");
                    CHECK(has(ids, "item:test_longshirt"));
                    const auto& pants = row_of(screen, "pickup:items", "item:test_pants_fur");
                    CHECK(pants.max == 2U);
                    // The facts are of both pants.
                    REQUIRE(pants.item);
                    CHECK(pants.item->count == 2);
                    CHECK(pants.item->slot == "ground");
                    CHECK_FALSE(
                        row_of(screen, "pickup:items", "item:test_longshirt")
                            .toggled.value_or(true));
                    const auto& stats = body_of<ec::panel_body>(screen, "pickup").stats;
                    CHECK(std::ranges::contains(stats, "weight", &ec::panel_stat::key));
                    CHECK(std::ranges::contains(stats, "volume", &ec::panel_stat::key));
                    return invoke_event(screen, "pickup:mark", {.row = "item:test_longshirt"});
                }
                case 1:
                    CHECK(row_of(screen, "pickup:items", "item:test_longshirt").toggled == true);
                    CHECK(screen.focus_row == "item:test_longshirt");
                    return invoke_event(
                        screen, "pickup:count", {.row = "item:test_pants_fur", .count = 1});
                case 2: {
                    const auto& pants = row_of(screen, "pickup:items", "item:test_pants_fur");
                    CHECK(pants.toggled == true);
                    CHECK(pants.selected_count == 1U);
                    CHECK(screen.focus_row == "item:test_pants_fur");
                    return run_action("CONFIRM");
                }
                default:
                    FAIL("the pickup menu outlived its confirm");
                    return run_action("QUIT");
            }
        });
    CHECK(stage == 3);
    REQUIRE(you.activity);
    CHECK(you.activity->id() == activity_id("ACT_PICKUP"));
    you.cancel_activity();
}

/// The dialogue shows what the talker said over the responses, each named by the topic it
/// leads to. A client says a response by its row, which ends the talk on its topic, or does
/// what a key beside the responses does, such as looking at the talker.
TEST_CASE(
    "the dialogue publishes its responses and says the one a client picks",
    "[interaction_screens][engine_client_component]") {
    auto& you = fresh_avatar();
    auto& talker = talker_beside(you);
    const auto guard = screen_guard{};
    const auto talk = [&](const std::string& affordance, const std::optional<std::string>& row) {
        auto d = dialogue{};
        d.alpha = &you;
        d.beta = &talker;
        d.add_topic("TALK_TEST_START");
        auto d_win = dialogue_window{};
        auto stage = 0;
        auto next = talk_topic("TALK_NONE");
        open_stack([&] { next = d.opt(d_win, talker.name, d.topic_stack.back()); },
                   [&](const snapshot_t&, const ec::screen_view& screen) {
                       ++stage;
                       CHECK(screen.kind == "dialogue");
                       CHECK(row_ids(screen, "talk:responses")
                             == std::vector<std::string>{"response:TALK_DONE"});
                       CHECK(text_of(screen, "talk:line").find("This is a test conversation")
                             != std::string::npos);
                       CHECK(offers(screen, "talk:look"));
                       REQUIRE(stage == 1);
                       return invoke_event(screen, affordance, {.row = row});
                   });
        CHECK(stage == 1);
        return next.id;
    };
    CHECK(talk("talk:respond", "response:TALK_DONE") == "TALK_DONE");
    CHECK(talk("talk:look", std::nullopt) == "TALK_LOOK_AT");
}

/// The trade window lists both inventories as two panes under category headings, with how
/// much of each entry changes hands. A client marks an entry of the talker's pane by its row,
/// which trades all of it as the native RIGHT does, moves to the avatar's pane by picking an
/// entry there, and examines it, which opens the item's info as its own screen.
TEST_CASE(
    "the trade window publishes both panes and marks the entry a client picks",
    "[interaction_screens][engine_client_component]") {
    auto& you = fresh_avatar();
    auto& talker = talker_beside(you);
    auto& their_item = talker.i_add(item::spawn("test_longshirt"));
    auto& your_item = you.i_add(item::spawn("test_pants_fur"));
    auto state = npc_trading::trade_state{};
    state.theirs.emplace_back(std::vector<item*>{&their_item}, 100.0f, 1);
    state.yours.emplace_back(std::vector<item*>{&your_item}, 100.0f, 1);
    const auto guard = screen_guard{};
    auto stage = 0;
    auto traded = true;
    open_stack(
        [&] { traded = trading_window(state).perform_trade(talker, std::string{}); },
        [&](const snapshot_t&, const ec::screen_view& screen) {
            switch (stage++) {
                case 0:
                    CHECK(screen.kind == "trade");
                    CHECK(screen.focus_component == "trade:their_items");
                    CHECK(has(row_ids(screen, "trade:their_items"), "item:test_longshirt"));
                    CHECK(has(row_ids(screen, "trade:your_items"), "item:test_pants_fur"));
                    REQUIRE(row_of(screen, "trade:their_items", "item:test_longshirt").item);
                    CHECK(*row_of(screen, "trade:their_items", "item:test_longshirt").item
                          == ec::facts_of(talker, {&their_item}));
                    // A heading stands for no item.
                    CHECK_FALSE(
                        body_of<ec::list_body>(screen, "trade:their_items").rows.front().item);
                    CHECK_FALSE(
                        row_of(screen, "trade:their_items", "item:test_longshirt")
                            .toggled.value_or(true));
                    return invoke_event(screen, "trade:their_mark", {.row = "item:test_longshirt"});
                case 1: {
                    const auto& shirt = row_of(screen, "trade:their_items", "item:test_longshirt");
                    CHECK(shirt.toggled == true);
                    CHECK(shirt.selected_count == 1U);
                    return invoke_event(screen, "trade:your_pick", {.row = "item:test_pants_fur"});
                }
                case 2:
                    CHECK(screen.focus_component == "trade:your_items");
                    CHECK(screen.focus_row == "item:test_pants_fur");
                    return run_action("EXAMINE");
                case 3:
                    CHECK(screen.kind == "trade_item_info");
                    CHECK_FALSE(text_of(screen, "trade_item_info:text").empty());
                    return run_action("QUIT");
                case 4:
                    CHECK(screen.kind == "trade");
                    return run_action("QUIT");
                default:
                    FAIL("the trade window outlived its quit");
                    return run_action("QUIT");
            }
        });
    CHECK(stage == 5);
    CHECK_FALSE(traded);
}
