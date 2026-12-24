#include "avatar.h"
#include "catch/catch.hpp"
#include "client_screen_support.h"
#include "construction.h"
#include "crafting_gui.h"
#include "engine_client/engine_client_component.h"
#include "item.h"
#include "map/mapdata.h"
#include "options_helpers.h"
#include "player_helpers.h"
#include "recipe.h"
#include "state_helpers.h"
#include "uistate.h"

#include <algorithm>
#include <optional>
#include <ranges>
#include <string>
#include <variant>
#include <vector>

namespace enchanter {
/// The enchantment selector of an enchanter's examine action; its header does not declare it.
auto enchantment_selector_menu(std::vector<enchant_info> options, Character& user, item& itm)
    -> int;
} // namespace enchanter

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
auto has_part(const ec::screen_view& screen, const std::string& id) -> bool {
    return screen.root && ec::find_component(*screen.root, id) != nullptr;
}
template <typename Body>
auto body_of(const ec::screen_view& screen, const std::string& id) -> const Body& {
    const auto& component = part(screen, id);
    REQUIRE(std::holds_alternative<Body>(component.body));
    return std::get<Body>(component.body);
}
auto rows_of(const ec::screen_view& screen, const std::string& id) -> const std::vector<ec::row>& {
    return body_of<ec::list_body>(screen, id).rows;
}
auto row_ids(const ec::screen_view& screen, const std::string& id) -> std::vector<std::string> {
    return rows_of(screen, id) | std::views::transform(&ec::row::id)
         | std::ranges::to<std::vector>();
}
auto row_named(const ec::screen_view& screen, const std::string& list, const std::string& id)
    -> const ec::row& {
    const auto& rows = rows_of(screen, list);
    const auto found = std::ranges::find(rows, id, &ec::row::id);
    INFO(id);
    REQUIRE(found != rows.end());
    return *found;
}
auto tabs_of(const ec::screen_view& screen, const std::string& id)
    -> const std::vector<ec::tab_entry>& {
    return body_of<ec::tabs_body>(screen, id).tabs;
}
auto selected_tab(const ec::screen_view& screen, const std::string& id) -> std::string {
    const auto& tabs = tabs_of(screen, id);
    const auto found = std::ranges::find(tabs, true, &ec::tab_entry::selected);
    REQUIRE(found != tabs.end());
    return found->id;
}
auto text_of(const ec::screen_view& screen, const std::string& id) -> std::string {
    return body_of<ec::text_body>(screen, id).markup;
}
auto offers(const ec::screen_view& screen, const std::string& id) -> bool {
    return std::ranges::contains(screen.affordances, id, &ec::affordance::id);
}
auto has_stat(const ec::screen_view& screen, const std::string& panel, const std::string& key)
    -> bool {
    return std::ranges::
        contains(body_of<ec::panel_body>(screen, panel).stats, key, &ec::panel_stat::key);
}
/// The screen reads its model only: a small and a large terminal publish the same screen.
auto check_same_at_both_sizes() -> void {
    const auto [narrow, wide] = at_both_sizes();
    CHECK(narrow == wide);
}

} // namespace

/// The crafting screen used to publish only its drawn terminal. This opens the real screen and
/// checks that its categories and the subcategories of the shown one are tabs a client shows,
/// with empty subcategories disabled as the native keys skip them; that a client's filter shows
/// the results under one tab, where a recipe without its components says why; that the facts of
/// the recipe under the cursor follow a client's select; and that Enter on a batch row a client
/// runs crafts that batch, as the native CONFIRM does.
TEST_CASE(
    "the crafting screen publishes its categories and recipes and crafts the batch a client "
    "runs",
    "[crafting_screens][engine_client_component]") {
    clear_all_state();
    const auto ui_state = restore_on_out_of_scope<uistatedata>(uistate);
    uistate = uistatedata{};
    // The sandwich is listed by itself, not under the nested category the avatar autolearns.
    const auto flat = override_option("ENABLE_NESTED_CATEGORIES", "false");
    auto& you = get_avatar();
    clear_character(you, false);
    const auto& sandwich = recipe_id("test_sandwich").obj();
    const auto& soldering = recipe_id("test_soldering_iron_autolearn").obj();
    you.learn_recipe(&sandwich);
    you.learn_recipe(&soldering);
    // Enough for a batch of two sandwiches.
    for (auto i = 0; i < 4; ++i) { you.i_add(item::spawn("test_bread_light")); }
    for (auto i = 0; i < 2; ++i) { you.i_add(item::spawn("test_spread")); }
    you.invalidate_crafting_inventory();
    const auto sandwich_row = std::string{"recipe:test_sandwich"};
    const auto soldering_row = std::string{"recipe:test_soldering_iron_autolearn"};
    const auto guard = screen_guard{};
    auto batch_size = 0;
    auto chosen = static_cast<const recipe*>(nullptr);
    auto stage = 0;
    open_stack(
        [&] { chosen = select_crafting_recipe(batch_size, you); },
        [&](const snapshot_t&, const ec::screen_view& screen) {
            switch (stage++) {
                case 0:
                    CHECK(screen.kind == "crafting");
                    CHECK(screen.role == "screen");
                    CHECK(selected_tab(screen, "crafting:tabs")
                          == tabs_of(screen, "crafting:tabs").front().id);
                    CHECK(offers(screen, "crafting:filter"));
                    // The registered actions of the screen are offered beside its own.
                    CHECK(offers(screen, "CYCLE_BATCH"));
                    CHECK(offers(screen, "TOGGLE_FAVORITE"));
                    return invoke_event(
                        screen, "crafting:tab", {.row = "category:" + sandwich.category});
                case 1: {
                    CHECK(selected_tab(screen, "crafting:tabs") == "category:" + sandwich.category);
                    const auto& subtabs = tabs_of(screen, "crafting:subtabs");
                    CHECK(selected_tab(screen, "crafting:subtabs") == subtabs.front().id);
                    const auto own = std::ranges::
                        find(subtabs, "subcategory:" + sandwich.subcategory, &ec::tab_entry::id);
                    REQUIRE(own != subtabs.end());
                    CHECK(own->enabled);
                    CHECK(std::ranges::contains(row_ids(screen, "crafting:recipes"), sandwich_row));
                    return invoke_event(
                        screen, "crafting:subtab", {.row = "subcategory:" + sandwich.subcategory});
                }
                case 2:
                    CHECK(selected_tab(screen, "crafting:subtabs")
                          == "subcategory:" + sandwich.subcategory);
                    CHECK(std::ranges::contains(row_ids(screen, "crafting:recipes"), sandwich_row));
                    CHECK_FALSE(
                        std::ranges::contains(row_ids(screen, "crafting:recipes"), soldering_row));
                    return invoke_event(screen, "crafting:select", {.row = sandwich_row});
                case 3: {
                    CHECK(screen.focus_row == sandwich_row);
                    const auto& entry = row_named(screen, "crafting:recipes", sandwich_row);
                    CHECK(entry.label == "TEST sandwich");
                    CHECK(entry.enabled);
                    CHECK(text_of(screen, "crafting:info").find("Primary skill")
                          != std::string::npos);
                    CHECK(part(screen, "crafting:result").label == "TEST sandwich");
                    CHECK(has_stat(screen, "crafting:panel", "craftable"));
                    check_same_at_both_sizes();
                    return invoke_event(screen, "crafting:filter", {.text = "TEST soldering"});
                }
                case 4: {
                    // A filter shows its results under one tab, without the subcategories.
                    CHECK(selected_tab(screen, "crafting:tabs") == "searched");
                    CHECK_FALSE(has_part(screen, "crafting:subtabs"));
                    CHECK_FALSE(offers(screen, "crafting:tab"));
                    CHECK(body_of<ec::list_body>(screen, "crafting:recipes").filter
                          == "TEST soldering");
                    const auto& entry = row_named(screen, "crafting:recipes", soldering_row);
                    CHECK_FALSE(entry.enabled);
                    CHECK(entry.denial == "You lack the tools or components for this.");
                    return invoke_event(screen, "crafting:filter", {.text = ""});
                }
                case 5:
                    CHECK(selected_tab(screen, "crafting:tabs") == "category:" + sandwich.category);
                    CHECK(std::ranges::contains(row_ids(screen, "crafting:recipes"), sandwich_row));
                    return invoke_event(screen, "crafting:select", {.row = sandwich_row});
                case 6:
                    CHECK(screen.focus_row == sandwich_row);
                    return run_action("CYCLE_BATCH");
                case 7: {
                    // The batch rows are the batch sizes of the recipe under the cursor.
                    CHECK(selected_tab(screen, "crafting:tabs") == "batch");
                    const auto ids = row_ids(screen, "crafting:recipes");
                    REQUIRE(ids.size() == 50);
                    CHECK(ids.front() == "batch:1");
                    CHECK(row_named(screen, "crafting:recipes", "batch:2").label
                          == "2x TEST sandwich");
                    REQUIRE(offers(screen, "bn:activate:crafting:select"));
                    return invoke_event(screen, "bn:activate:crafting:select", {.row = "batch:2"});
                }
                default:
                    FAIL_CHECK("the screen reads input after it closed");
                    return run_action("QUIT");
            }
        });
    CHECK(stage == 8);
    CHECK(chosen == &sandwich);
    CHECK(batch_size == 2);
}

/// A nested category is a row that unfolds its recipes, and the native pane beside it shows its
/// facts instead of a recipe's. The native name filter never lists nested categories, so this opens
/// the real screen on the tab and subtab of a learned nested category and checks that its row shows
/// those facts, and that Enter on it a client runs unfolds it, as the native CONFIRM does, with its
/// recipe as the row under it.
TEST_CASE(
    "the crafting screen publishes the recipes of a nested category under its row",
    "[crafting_screens][engine_client_component]") {
    clear_all_state();
    const auto ui_state = restore_on_out_of_scope<uistatedata>(uistate);
    uistate = uistatedata{};
    const auto nested = override_option("ENABLE_NESTED_CATEGORIES", "true");
    auto& you = get_avatar();
    clear_character(you, false);
    const auto& category = recipe_id("test_nested_sandwiches").obj();
    you.learn_recipe(&recipe_id("test_sandwich").obj());
    you.learn_recipe(&category);
    const auto category_row = std::string{"recipe:test_nested_sandwiches"};
    const auto sandwich_row = std::string{"recipe:test_sandwich"};
    const auto guard = screen_guard{};
    auto stage = 0;
    open_stack(
        [&] {
            auto batch_size = 0;
            CHECK(select_crafting_recipe(batch_size, you) == nullptr);
        },
        [&](const snapshot_t&, const ec::screen_view& screen) {
            switch (stage++) {
                case 0:
                    return invoke_event(
                        screen, "crafting:tab", {.row = "category:" + category.category});
                case 1:
                    return invoke_event(
                        screen, "crafting:subtab", {.row = "subcategory:" + category.subcategory});
                case 2:
                    CHECK(selected_tab(screen, "crafting:subtabs")
                          == "subcategory:" + category.subcategory);
                    REQUIRE(
                        std::ranges::contains(row_ids(screen, "crafting:recipes"), category_row));
                    // The sandwich is inside the folded category, not beside it.
                    CHECK_FALSE(
                        std::ranges::contains(row_ids(screen, "crafting:recipes"), sandwich_row));
                    return invoke_event(screen, "crafting:select", {.row = category_row});
                case 3: {
                    CHECK(screen.focus_row == category_row);
                    CHECK(row_named(screen, "crafting:recipes", category_row).enabled);
                    const auto facts = text_of(screen, "crafting:info");
                    CHECK(facts.starts_with("TEST sandwiches"));
                    CHECK(facts.find("\nTEST sandwiches.\n") != std::string::npos);
                    CHECK_FALSE(has_part(screen, "crafting:result"));
                    return invoke_event(
                        screen, "bn:activate:crafting:select", {.row = category_row});
                }
                case 4: {
                    const auto ids = row_ids(screen, "crafting:recipes");
                    const auto folded = std::ranges::find(ids, category_row);
                    REQUIRE(folded != ids.end());
                    REQUIRE(std::next(folded) != ids.end());
                    CHECK(*std::next(folded) == sandwich_row);
                    CHECK(row_named(screen, "crafting:recipes", sandwich_row).parent_id
                          == std::optional{category_row});
                    CHECK(screen.focus_row == category_row);
                    return run_action("QUIT");
                }
                default:
                    FAIL_CHECK("the screen reads input after it closed");
                    return run_action("QUIT");
            }
        });
    CHECK(stage == 5);
}

/// The construction menu used to publish only its drawn terminal. This opens the real menu as the
/// blueprint picker and checks that the categories are tabs a client shows, that a client's select
/// moves the cursor with the text of the group following it, that a client's filter shows its
/// results under one tab and is kept for the next opening, and that Enter on a group a client runs
/// picks it. It then opens the menu to build, where a group the player cannot build says why and
/// Enter on it opens the native refusal, whose close returns to the menu.
TEST_CASE(
    "the construction menu publishes its categories and groups and picks the one a client "
    "runs",
    "[crafting_screens][engine_client_component]") {
    clear_all_state();
    const auto ui_state = restore_on_out_of_scope<uistatedata>(uistate);
    uistate = uistatedata{};
    clear_character(get_avatar(), false);
    const auto guard = screen_guard{};
    auto picked_row = std::string{};
    auto picked_label = std::string{};
    auto picked = std::optional<construction_id>{};
    auto stage = 0;
    open_stack(
        [&] { picked = construction_menu(true); },
        [&](const snapshot_t&, const ec::screen_view& screen) {
            switch (stage++) {
                case 0: {
                    CHECK(screen.kind == "construction");
                    CHECK(screen.role == "screen");
                    const auto& tabs = tabs_of(screen, "construction:tabs");
                    REQUIRE(tabs.size() > 1);
                    CHECK(selected_tab(screen, "construction:tabs") == tabs.front().id);
                    CHECK(offers(screen, "TOGGLE_FAVORITE"));
                    return invoke_event(screen, "construction:tab", {.row = tabs[1].id});
                }
                case 1: {
                    CHECK(selected_tab(screen, "construction:tabs")
                          == tabs_of(screen, "construction:tabs")[1].id);
                    const auto& rows = rows_of(screen, "construction:rows");
                    REQUIRE(rows.size() > 1);
                    CHECK(screen.focus_row == rows.front().id);
                    // The blueprint picker takes a group the player cannot build yet.
                    CHECK(std::ranges::all_of(rows, &ec::row::enabled));
                    picked_row = rows[1].id;
                    picked_label = rows[1].label;
                    return invoke_event(screen, "construction:select", {.row = picked_row});
                }
                case 2:
                    CHECK(screen.focus_row == picked_row);
                    CHECK(text_of(screen, "construction:summary").starts_with(picked_label));
                    CHECK(has_part(screen, "construction:stage:1"));
                    check_same_at_both_sizes();
                    return invoke_event(screen, "construction:filter", {.text = picked_label});
                case 3:
                    CHECK(selected_tab(screen, "construction:tabs") == "searched");
                    CHECK_FALSE(offers(screen, "construction:tab"));
                    CHECK(
                        body_of<ec::list_body>(screen, "construction:rows").filter == picked_label);
                    CHECK(std::ranges::contains(row_ids(screen, "construction:rows"), picked_row));
                    CHECK(uistate.construction_filter == picked_label);
                    REQUIRE(offers(screen, "bn:activate:construction:select"));
                    return invoke_event(
                        screen, "bn:activate:construction:select", {.row = picked_row});
                default:
                    FAIL_CHECK("the menu reads input after it closed");
                    return run_action("QUIT");
            }
        });
    CHECK(stage == 4);
    REQUIRE(picked);
    CHECK("group:" + (*picked)->group.str() == picked_row);

    uistate = uistatedata{};
    auto refused_row = std::string{};
    auto built = std::optional<construction_id>{};
    stage = 0;
    open_stack(
        [&] { built = construction_menu(false); },
        [&](const snapshot_t& snapshot, const ec::screen_view& screen) {
            switch (stage++) {
                case 0: {
                    const auto& tabs = tabs_of(screen, "construction:tabs");
                    REQUIRE(tabs.size() > 1);
                    return invoke_event(screen, "construction:tab", {.row = tabs[1].id});
                }
                case 1: {
                    // A player without skills or items cannot build every group.
                    const auto& rows = rows_of(screen, "construction:rows");
                    const auto refused = std::ranges::find(rows, false, &ec::row::enabled);
                    REQUIRE(refused != rows.end());
                    CHECK(refused->denial == "You can't build that!");
                    refused_row = refused->id;
                    return invoke_event(
                        screen, "bn:activate:construction:select", {.row = refused_row});
                }
                case 2:
                    CHECK(screen.kind != "construction");
                    CHECK(snapshot.message.find("You can't build that!") != std::string::npos);
                    return cancel(snapshot);
                case 3:
                    CHECK(screen.kind == "construction");
                    CHECK(screen.focus_row == refused_row);
                    return run_action("QUIT");
                default:
                    FAIL_CHECK("the menu reads input after it closed");
                    return run_action("QUIT");
            }
        });
    CHECK(stage == 4);
    CHECK_FALSE(built);
}

/// The drawn menu's key hint said whether constructions that cannot be built are listed.
TEST_CASE(
    "the construction menu says when it hides the constructions that cannot be built",
    "[crafting_screens][engine_client_component]") {
    clear_all_state();
    const auto ui_state = restore_on_out_of_scope<uistatedata>(uistate);
    uistate = uistatedata{};
    clear_character(get_avatar(), false);
    const auto guard = screen_guard{};
    auto stage = 0;
    auto hidden = false;
    open_stack([&] { construction_menu(false); },
               [&](const snapshot_t&, const ec::screen_view& screen) {
                   switch (stage++) {
                       case 0:
                           hidden = has_stat(screen, "construction:panel", "unavailable");
                           return run_action("TOGGLE_UNAVAILABLE_CONSTRUCTIONS");
                       case 1:
                           CHECK(has_stat(screen, "construction:panel", "unavailable") != hidden);
                           return run_action("TOGGLE_UNAVAILABLE_CONSTRUCTIONS");
                       default:
                           return run_action("QUIT");
                   }
               });
    CHECK(stage == 3);
}

/// The enchantment selector used to publish only its drawn terminal. This opens the real selector
/// over the options of an enchanter in the loaded data, one of them made free, and checks that an
/// option the player lacks the items for says why, that the facts of the option under the cursor
/// follow a client's select, that Enter on a refused option opens the native refusal, whose close
/// returns to the selector, and that Enter on the free option picks it.
TEST_CASE(
    "the enchantment selector publishes its options and picks the one a client runs",
    "[crafting_screens][engine_client_component]") {
    clear_all_state();
    auto& you = get_avatar();
    clear_character(you, false);
    const auto& furniture = furn_t::get_all();
    const auto enchanter = std::ranges::find_if(furniture, [](const furn_t& entry) {
        return !entry.enchanter.empty();
    });
    REQUIRE(enchanter != furniture.end());
    auto refused = enchanter->enchanter.front();
    auto costless = refused;
    costless.id = "test_free_enchantment";
    costless.name = "TEST free enchantment";
    costless.requirements.clear();
    costless.count_var = "test_free_enchantment_count";
    costless.max_count = 1;
    const auto refused_row = "enchant:" + refused.id;
    const auto free_row = std::string{"enchant:test_free_enchantment"};
    auto target = item::spawn("test_rock");
    const auto guard = screen_guard{};
    auto index = -2;
    auto stage = 0;
    open_stack(
        [&] { index = enchanter::enchantment_selector_menu({refused, costless}, you, *target); },
        [&](const snapshot_t& snapshot, const ec::screen_view& screen) {
            switch (stage++) {
                case 0: {
                    CHECK(screen.kind == "enchanter");
                    CHECK(screen.role == "screen");
                    CHECK(row_ids(screen, "enchanter:options")
                          == std::vector<std::string>{refused_row, free_row});
                    CHECK(screen.focus_row == refused_row);
                    const auto& lacking = row_named(screen, "enchanter:options", refused_row);
                    CHECK_FALSE(lacking.enabled);
                    CHECK(
                        lacking.denial == "You have insufficient items to make this enchantment.");
                    CHECK(row_named(screen, "enchanter:options", free_row).enabled);
                    CHECK(text_of(screen, "enchanter:info").find("Time to complete")
                          != std::string::npos);
                    check_same_at_both_sizes();
                    return invoke_event(screen, "enchanter:select", {.row = free_row});
                }
                case 1:
                    CHECK(screen.focus_row == free_row);
                    CHECK(text_of(screen, "enchanter:info").find("Applications Left: 1")
                          != std::string::npos);
                    REQUIRE(offers(screen, "bn:activate:enchanter:select"));
                    return invoke_event(
                        screen, "bn:activate:enchanter:select", {.row = refused_row});
                case 2:
                    CHECK(screen.kind != "enchanter");
                    CHECK(snapshot.message.find("insufficient items") != std::string::npos);
                    return cancel(snapshot);
                case 3:
                    CHECK(screen.kind == "enchanter");
                    CHECK(screen.focus_row == refused_row);
                    return invoke_event(screen, "bn:activate:enchanter:select", {.row = free_row});
                default:
                    FAIL_CHECK("the selector reads input after it closed");
                    return run_action("QUIT");
            }
        });
    CHECK(stage == 4);
    CHECK(index == 1);
}

/// The crafting screen shows an example of the result, whose random text then counted as read. The
/// printed paper has such texts, and only looking at its recipe must leave the known ones as they
/// are.
TEST_CASE("a recipe preview reads no snippet", "[crafting_screens][snippet]") {
    clear_all_state();
    const auto ui_state = restore_on_out_of_scope<uistatedata>(uistate);
    uistate = uistatedata{};
    const auto flat = override_option("ENABLE_NESTED_CATEGORIES", "false");
    auto& you = get_avatar();
    clear_character(you, false);
    const auto& paper = recipe_id("test_scannable_snippet").obj();
    you.learn_recipe(&paper);
    const auto known = you.get_snippets();
    const auto paper_row = std::string{"recipe:test_scannable_snippet"};
    const auto guard = screen_guard{};
    auto stage = 0;
    open_stack(
        [&] {
            auto batch_size = 0;
            CHECK(select_crafting_recipe(batch_size, you) == nullptr);
        },
        [&](const snapshot_t&, const ec::screen_view& screen) {
            switch (stage++) {
                case 0:
                    return invoke_event(screen, "crafting:filter", {.text = paper.result_name()});
                case 1:
                    return invoke_event(screen, "crafting:select", {.row = paper_row});
                default:
                    CHECK(screen.focus_row == paper_row);
                    CHECK(has_part(screen, "crafting:result"));
                    return run_action("QUIT");
            }
        });
    CHECK(stage >= 3);
    CHECK(you.get_snippets() == known);
}
