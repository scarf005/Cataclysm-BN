#include "armor_layers.h"
#include "avatar.h"
#include "bionics.h"
#include "bionics_ui.h"
#include "catch/catch.hpp"
#include "character_display.h"
#include "client_screen_support.h"
#include "engine_client/engine_client_component.h"
#include "examine_item_menu.h"
#include "faction.h"
#include "game.h"
#include "game/perk.h"
#include "item.h"
#include "map_helpers.h"
#include "mutation.h"
#include "mutation_ui.h"
#include "player_helpers.h"
#include "state_helpers.h"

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
auto tab_ids(const ec::screen_view& screen, const std::string& id) -> std::vector<std::string> {
    return body_of<ec::tabs_body>(screen, id).tabs | std::views::transform(&ec::tab_entry::id)
         | std::ranges::to<std::vector>();
}
auto selected_tab(const ec::screen_view& screen, const std::string& id) -> std::string {
    const auto& tabs = body_of<ec::tabs_body>(screen, id).tabs;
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
auto has(const std::vector<std::string>& ids, const std::string& id) -> bool {
    return std::ranges::contains(ids, id);
}
auto mode_of(const ec::screen_view& screen, const std::string& id) -> std::string {
    const auto& stats = body_of<ec::panel_body>(screen, id).stats;
    const auto found = std::ranges::find(stats, "mode", &ec::panel_stat::key);
    REQUIRE(found != stats.end());
    return found->value;
}
auto fresh_avatar() -> avatar& {
    clear_all_state();
    clear_map();
    auto& you = get_avatar();
    clear_character(you, false);
    return you;
}

} // namespace

/// The perk menu lists the perks of a category under a tab per category. A client moves the
/// cursor to a perk by its id, which shows its description as the native arrow keys do.
TEST_CASE(
    "the perk menu publishes its perks by category",
    "[character_screens][engine_client_component]") {
    auto& you = fresh_avatar();
    you.add_perk(perk_id("PROF_DICEMASTER"));
    const auto guard = screen_guard{};
    auto stage = 0;
    open_stack(
        [&] { draw_perk_menu(you); },
        [&](const snapshot_t&, const ec::screen_view& screen) {
            switch (stage++) {
                case 0:
                    CHECK(screen.kind == "perks");
                    // They only scrolled the drawn description.
                    CHECK_FALSE(offers(screen, "PAGE_UP"));
                    CHECK_FALSE(offers(screen, "PAGE_DOWN"));
                    CHECK(tab_ids(screen, "perks:tabs")
                          == std::vector<std::string>{"category:Profession"});
                    CHECK(selected_tab(screen, "perks:tabs") == "category:Profession");
                    CHECK(row_ids(screen, "perks:rows")
                          == std::vector<std::string>{"perk:PROF_DICEMASTER"});
                    CHECK(screen.focus_row == "perk:PROF_DICEMASTER");
                    CHECK_FALSE(text_of(screen, "perks:detail").empty());
                    return invoke_event(screen, "perks:perk", {.row = "perk:PROF_DICEMASTER"});
                case 1:
                    CHECK(screen.kind == "perks");
                    CHECK(screen.focus_row == "perk:PROF_DICEMASTER");
                    return run_action("QUIT");
                default:
                    FAIL("the perk menu outlived its quit");
                    return run_action("QUIT");
            }
        });
    CHECK(stage == 2);
}

/// The bionics menu shows its power as panel stats over an active and a passive tab. Like the
/// native list, two instances of a multi-install bionic share one row whose description counts
/// them, and a client that activates a row powers the bionic as the native Enter does. The
/// avatar has time to act, or the menu closes after the activation as the native one does.
TEST_CASE(
    "the bionics menu publishes its bionics and activates one a client picks",
    "[character_screens][engine_client_component]") {
    auto& you = fresh_avatar();
    you.add_bionic(bionic_id("test_bio_storage"));
    you.add_bionic(bionic_id("test_bio_storage"));
    you.add_bionic(bionic_id("bio_flashlight"));
    you.set_power_level(you.get_max_power_level());
    you.set_moves(100);
    const auto guard = screen_guard{};
    auto stage = 0;
    open_stack(
        [&] { show_bionics_ui(you); },
        [&](const snapshot_t&, const ec::screen_view& screen) {
            switch (stage++) {
                case 0: {
                    CHECK(screen.kind == "bionics");
                    const auto& stats = body_of<ec::panel_body>(screen, "bionics").stats;
                    CHECK(std::ranges::contains(stats, "power", &ec::panel_stat::key));
                    CHECK(tab_ids(screen, "bionics:tabs")
                          == std::vector<std::string>{"active", "passive"});
                    CHECK(selected_tab(screen, "bionics:tabs") == "active");
                    CHECK(has(row_ids(screen, "bionics:rows"), "bionic:bio_flashlight"));
                    return invoke_event(screen, "bionics:tab", {.row = "passive"});
                }
                case 1: {
                    CHECK(selected_tab(screen, "bionics:tabs") == "passive");
                    CHECK(row_ids(screen, "bionics:rows")
                          == std::vector<std::string>{"bionic:test_bio_storage"});
                    CHECK(
                        text_of(screen, "bionics:detail").find("2 instances") != std::string::npos);
                    return invoke_event(screen, "bionics:tab", {.row = "active"});
                }
                case 2:
                    return run_action("REASSIGN");
                case 3:
                    CHECK(mode_of(screen, "bionics").find("SPACE") != std::string::npos);
                    return run_action("REASSIGN");
                case 4:
                    CHECK(mode_of(screen, "bionics").find("SPACE") == std::string::npos);
                    REQUIRE(offers(screen, "bn:activate:bionics:pick"));
                    return invoke_event(
                        screen, "bn:activate:bionics:pick", {.row = "bionic:bio_flashlight"});
                case 5:
                    CHECK(screen.kind == "bionics");
                    CHECK(you.has_active_bionic(bionic_id("bio_flashlight")));
                    return run_action("QUIT");
                default:
                    FAIL("the bionics menu outlived its quit");
                    return run_action("QUIT");
            }
        });
    CHECK(stage == 6);
}

/// The mutations menu lists passive and active traits under two tabs. A client shows the active
/// tab, reads a trait's description by its row, and activates its row: the trait starts powered,
/// so the native Enter turns it off and closes the menu.
TEST_CASE(
    "the mutations menu publishes its traits and activates one a client picks",
    "[character_screens][engine_client_component]") {
    auto& you = fresh_avatar();
    const auto active = trait_id("test_preview_active_trait");
    you.set_mutation(trait_id("test_preview_trait"));
    you.set_mutation(active);
    REQUIRE(you.has_active_mutation(active));
    const auto guard = screen_guard{};
    auto stage = 0;
    open_stack(
        [&] { show_mutations_ui(you); },
        [&](const snapshot_t&, const ec::screen_view& screen) {
            switch (stage++) {
                case 0:
                    CHECK(screen.kind == "mutations");
                    CHECK(tab_ids(screen, "mutations:tabs")
                          == std::vector<std::string>{"passive", "active"});
                    return invoke_event(screen, "mutations:tab", {.row = "active"});
                case 1:
                    CHECK(selected_tab(screen, "mutations:tabs") == "active");
                    CHECK(row_ids(screen, "mutations:rows")
                          == std::vector<std::string>{"trait:" + active.str()});
                    CHECK(text_of(screen, "mutations:detail").find(active->name())
                          != std::string::npos);
                    return run_action("TOGGLE_EXAMINE");
                case 2:
                    CHECK(mode_of(screen, "mutations") == "Examining");
                    return run_action("TOGGLE_EXAMINE");
                case 3:
                    CHECK(mode_of(screen, "mutations") == "Activating");
                    REQUIRE(offers(screen, "bn:activate:mutations:pick"));
                    return invoke_event(
                        screen, "bn:activate:mutations:pick", {.row = "trait:" + active.str()});
                default:
                    FAIL("the mutations menu stayed open after the activation");
                    return run_action("QUIT");
            }
        });
    CHECK(stage == 4);
    CHECK_FALSE(you.has_active_mutation(active));
}

/// The armor sorter lists the worn items under a tab per body part, with the protection, the
/// encumbrance and the coverage beside them. A client moves the cursor to an item by its row.
/// The avatar has time to act, or the sorter closes before its first read as the native one does.
TEST_CASE(
    "the armor sorter publishes the worn items", "[character_screens][engine_client_component]") {
    auto& you = fresh_avatar();
    REQUIRE_FALSE(you.wear_item(item::spawn("test_pants_fur"), false));
    REQUIRE_FALSE(you.wear_item(item::spawn("test_longshirt"), false));
    you.set_moves(100);
    const auto guard = screen_guard{};
    auto stage = 0;
    open_stack(
        [&] { show_armor_layers_ui(you); },
        [&](const snapshot_t&, const ec::screen_view& screen) {
            switch (stage++) {
                case 0: {
                    CHECK(screen.kind == "armor_layers");
                    // They only scrolled the drawn right list.
                    CHECK_FALSE(offers(screen, "PREV_TAB"));
                    CHECK_FALSE(offers(screen, "NEXT_TAB"));
                    CHECK(selected_tab(screen, "armor:tabs") == "part:all");
                    CHECK(body_of<ec::panel_body>(screen, "armor:protection").subtitle
                          == "(Innermost) → (Outermost)");
                    const auto worn = row_ids(screen, "armor:worn");
                    CHECK(has(worn, "worn:test_pants_fur"));
                    CHECK(has(worn, "worn:test_longshirt"));
                    const auto& shirt = body_of<ec::list_body>(screen, "armor:worn").rows.back();
                    REQUIRE(shirt.item);
                    CHECK(shirt.item->slot == "worn");
                    CHECK(std::ranges::contains(shirt.item->covers, "arm_l"));
                    CHECK_FALSE(row_ids(screen, "armor:encumbrance").empty());
                    return invoke_event(screen, "armor:pick", {.row = "worn:test_longshirt"});
                }
                case 1:
                    CHECK(screen.focus_row == "worn:test_longshirt");
                    CHECK(body_of<ec::panel_body>(screen, "armor:detail").title.find("shirt")
                          != std::string::npos);
                    return invoke_event(screen, "armor:part", {.row = "part:torso"});
                case 2:
                    CHECK(selected_tab(screen, "armor:tabs") == "part:torso");
                    CHECK(row_ids(screen, "armor:worn")
                          == std::vector<std::string>{"worn:test_longshirt"});
                    return run_action("QUIT");
                default:
                    FAIL("the armor sorter outlived its quit");
                    return run_action("QUIT");
            }
        });
    CHECK(stage == 3);
}

/// The character sheet shows its panes as tabs over the lines of the shown pane and the info of
/// the line under the cursor. A client moves to a stat by its row and shows another pane.
TEST_CASE(
    "the character sheet publishes its panes", "[character_screens][engine_client_component]") {
    auto& you = fresh_avatar();
    const auto guard = screen_guard{};
    auto stage = 0;
    open_stack(
        [&] { character_display::disp_info(you); },
        [&](const snapshot_t&, const ec::screen_view& screen) {
            switch (stage++) {
                case 0:
                    CHECK(screen.kind == "character");
                    CHECK(tab_ids(screen, "character:tabs")
                          == std::vector<std::string>{
                              "stats", "encumbrance", "skills", "traits", "bionics", "effects"});
                    CHECK(selected_tab(screen, "character:tabs") == "stats");
                    CHECK(
                        row_ids(screen, "character:rows")
                        == std::vector<std::string>{
                            "stat:strength", "stat:dexterity", "stat:intelligence",
                            "stat:perception", "stat:height", "stat:age"});
                    return invoke_event(screen, "character:pick", {.row = "stat:height"});
                case 1:
                    CHECK(screen.focus_row == "stat:height");
                    CHECK(text_of(screen, "character:info").find(you.height_string())
                          != std::string::npos);
                    return invoke_event(screen, "character:tab", {.row = "skills"});
                case 2:
                    CHECK(selected_tab(screen, "character:tabs") == "skills");
                    CHECK(
                        std::ranges::any_of(row_ids(screen, "character:rows"), [](const auto& id) {
                            return id.starts_with("skill:");
                        }));
                    return invoke_event(screen, "character:tab", {.row = "encumbrance"});
                case 3: {
                    const auto& rows = body_of<ec::list_body>(screen, "character:rows").rows;
                    REQUIRE_FALSE(rows.empty());
                    CHECK(rows.front().columns.size() == 3U);
                    CHECK_FALSE(text_of(screen, "character:info").empty());
                    const auto& stats = body_of<ec::panel_body>(screen, "character").stats;
                    CHECK(std::ranges::contains(stats, "move_cost", &ec::panel_stat::key));
                    CHECK(std::ranges::contains(stats, "speed", &ec::panel_stat::key));
                    CHECK_FALSE(std::ranges::contains(stats, "bionic_power", &ec::panel_stat::key));
                    return invoke_event(screen, "character:tab", {.row = "bionics"});
                }
                case 4:
                    CHECK(std::ranges::contains(
                        body_of<ec::panel_body>(screen, "character").stats, "bionic_power",
                        &ec::panel_stat::key));
                    return run_action("QUIT");
                default:
                    FAIL("the character sheet outlived its quit");
                    return run_action("QUIT");
            }
        });
    CHECK(stage == 5);
}

/// The item examine menu lists the actions it offers beside the item's info. Each row names the
/// registered action it runs, and a client moves the cursor to one by its row. The menu opens at
/// the right of an inventory, as game_menus::inv::common does: on the left of x 0 its window
/// would be off the screen.
TEST_CASE(
    "the item examine menu publishes its actions", "[character_screens][engine_client_component]") {
    auto& you = fresh_avatar();
    auto& shirt = you.i_add(item::spawn("test_longshirt"));
    const auto guard = screen_guard{};
    auto stage = 0;
    auto ran = true;
    open_stack(
        [&] {
            ran = examine_item_menu::run(
                shirt, [] { return 0; }, [] { return 50; }, examine_item_menu::menu_pos_t::right);
        },
        [&](const snapshot_t&, const ec::screen_view& screen) {
            switch (stage++) {
                case 0: {
                    CHECK(screen.kind == "examine_item");
                    const auto ids = row_ids(screen, "examine_item:actions");
                    CHECK(has(ids, "WEAR"));
                    CHECK(has(ids, "THROW"));
                    CHECK_FALSE(text_of(screen, "examine_item:text").empty());
                    return invoke_event(screen, "examine_item:action", {.row = "THROW"});
                }
                case 1:
                    CHECK(screen.focus_row == "THROW");
                    return run_action("QUIT");
                default:
                    FAIL("the item examine menu outlived its quit");
                    return run_action("QUIT");
            }
        });
    CHECK(stage == 2);
    CHECK_FALSE(ran);
}

/// The faction screen shows its four lists as tabs. With no follower near, a client cannot take
/// over one, and showing another tab swaps the list as the native tab keys do.
TEST_CASE("the faction screen publishes its tabs", "[character_screens][engine_client_component]") {
    fresh_avatar().set_knows_creature_type(mtype_id("mon_zombie"));
    const auto guard = screen_guard{};
    auto stage = 0;
    open_stack(
        [] { g->faction_manager_ptr->display(); },
        [&](const snapshot_t&, const ec::screen_view& screen) {
            switch (stage++) {
                case 0:
                    CHECK(screen.kind == "factions");
                    CHECK(
                        tab_ids(screen, "factions:tabs")
                        == std::vector<std::string>{"followers", "factions", "lore", "creatures"});
                    CHECK(selected_tab(screen, "factions:tabs") == "followers");
                    CHECK(row_ids(screen, "factions:rows").empty());
                    CHECK(std::ranges::contains(screen.denials, "SWAPTONPC", &ec::denial::id));
                    return invoke_event(screen, "factions:tab", {.row = "creatures"});
                case 1:
                    CHECK(selected_tab(screen, "factions:tabs") == "creatures");
                    CHECK(has(row_ids(screen, "factions:rows"), "monster:mon_zombie"));
                    CHECK(
                        text_of(screen, "factions:detail").find("Difficulty") != std::string::npos);
                    CHECK(text_of(screen, "factions:detail").find("Senses") != std::string::npos);
                    return run_action("QUIT");
                default:
                    FAIL("the faction screen outlived its quit");
                    return run_action("QUIT");
            }
        });
    CHECK(stage == 2);
}
