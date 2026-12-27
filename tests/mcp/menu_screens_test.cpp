#include "avatar.h"
#include "bionics.h"
#include "calendar.h"
#include "catacharset.h"
#include "catch/catch.hpp"
#include "client_screen_support.h"
#include "coordinates.h"
#include "debug_log_capture.h"
#include "engine_client/engine_client_component.h"
#include "filesystem.h"
#include "fork_cases.h"
#include "fresh_world.h"
#include "game.h"
#include "game/bodypart.h"
#include "game/map_constants.h"
#include "help.h"
#include "init.h"
#include "item.h"
#include "json.h"
#include "main_menu.h"
#include "map/map.h"
#include "map/mapbuffer.h"
#include "map/mapbuffer_registry.h"
#include "map/submap_load_manager.h"
#include "mod_manager.h"
#include "mutation.h"
#include "newcharacter.h"
#include "options_helpers.h"
#include "overmap/overmapbuffer.h"
#include "overmap/overmapbuffer_registry.h"
#include "player_helpers.h"
#include "pldata.h"
#include "skill.h"
#include "state_helpers.h"
#include "type_id.h"
#include "units/units_utility.h"
#include "utils/path_info.h"
#include "world.h"
#include "worldfactory.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <functional>
#include <future>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <ranges>
#include <string>
#include <thread>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace {
namespace ec = engine_client;
using namespace client_screen_test;

/// Parts of `main_menu` that are private; the explicit instantiations reach them without changing
/// the game's headers.
struct menu_strings {
    using type = auto (main_menu::*)() -> void;
    friend auto menu_member(menu_strings) -> type;
};
struct menu_world_tab {
    using type = auto (main_menu::*)(const std::string&) -> void;
    friend auto menu_member(menu_world_tab) -> type;
};
struct menu_load {
    using type = bool (main_menu::*)(const std::string&);
    friend auto menu_member(menu_load) -> type;
};
struct menu_start_game {
    using type = bool (game::*)();
    friend auto menu_member(menu_start_game) -> type;
};
struct menu_row {
    using type = int main_menu::*;
    friend auto menu_member(menu_row) -> type;
};
template <typename Tag, typename Tag::type Member> struct open_menu_member {
    friend auto menu_member(Tag /*tag*/) -> typename Tag::type { return Member; }
};
template struct open_menu_member<menu_strings, &main_menu::init_strings>;
template struct open_menu_member<menu_world_tab, &main_menu::world_tab>;
template struct open_menu_member<menu_row, &main_menu::sel2>;
template struct open_menu_member<menu_start_game, &game::start_game>;
template struct open_menu_member<menu_load, &main_menu::load_character_tab>;

/// The row a client sends to answer "yes" to a yes/no question.
constexpr auto yes_row = "option:0";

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
auto offers(const ec::screen_view& screen, const std::string& id) -> bool {
    return std::ranges::contains(screen.affordances, id, &ec::affordance::id);
}
auto has(const std::vector<std::string>& ids, const std::string& id) -> bool {
    return std::ranges::contains(ids, id);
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
auto stat_value(const ec::screen_view& screen, const std::string& panel, const std::string& key)
    -> std::string {
    const auto& stats = body_of<ec::panel_body>(screen, panel).stats;
    const auto found = std::ranges::find(stats, key, &ec::panel_stat::key);
    INFO(key);
    REQUIRE(found != stats.end());
    return found->value;
}
auto has_stat(const ec::screen_view& screen, const std::string& panel, const std::string& key)
    -> bool {
    return std::ranges::
        contains(body_of<ec::panel_body>(screen, panel).stats, key, &ec::panel_stat::key);
}
/// The rows of `list` a client can pick, without the category headings.
auto entry_ids(const ec::screen_view& screen, const std::string& list) -> std::vector<std::string> {
    return body_of<ec::list_body>(screen, list).rows
         | std::views::filter([](const ec::row& entry) { return !entry.header; })
         | std::views::transform(&ec::row::id) | std::ranges::to<std::vector>();
}
/// The open screens, bottom first, as a client reads them now.
auto stack_now() -> std::vector<ec::screen_view> {
    const auto state = ec::capture_boundary(
        {.epoch = "epoch:test",
         .ready = {.phase = "waiting_for_input",
                   .accepts_interaction_commands = true,
                   .accepts_registered_actions = true}});
    REQUIRE(state.has_value());
    REQUIRE(state->stack != nullptr);
    return *state->stack;
}
/// Answers the question whether to leave world generation with "yes".
auto abort_worldgen(const snapshot_t& snapshot) -> input_event {
    REQUIRE(snapshot.context == "YESNO");
    return choose(snapshot, yes_row);
}

} // namespace

/// The editor must show a missing mod, let it be selected and preserve its place on save.
TEST_CASE("editing_world_mods_preserves_missing_entries", "[menu_screens][missing_mod]") {
    const auto guard = screen_guard{};
    auto factory = worldfactory{};
    auto info = WORLDINFO("missing_mod_editor");
    REQUIRE_FALSE(dir_exist(info.folder_path()));
    const auto cleanup = on_out_of_scope([&] { CHECK(remove_tree(info.folder_path())); });
    const auto original =
        std::vector<mod_id>{mod_id("bn"), mod_id("not_installed_for_test"), mod_id("test_data")};
    info.active_mod_order = original;
    REQUIRE(info.save());
    const auto options = info.folder_path() + "/" + PATH_INFO::worldoptions();
    const auto before = read_entire_file(options);
    enum class edit { keep, move, remove, cancel };
    const auto action = GENERATE(edit::keep, edit::move, edit::remove, edit::cancel);
    auto step = 0;
    open_stack([&] { factory.edit_active_world_mods(&info); },
               [&](const snapshot_t& snapshot, const ec::screen_view& screen) {
                   if (snapshot.context == "YESNO") {
                       return choose(snapshot, action == edit::cancel ? "option:1" : yes_row);
                   }
                   const auto id = std::string{"mod:not_installed_for_test"};
                   if (step++ == 0) {
                       const auto& missing = row_of(screen, "mods:active", id);
                       REQUIRE(missing.parent_id);
                       CHECK(missing.parent_id->starts_with("category:missing"));
                       return invoke_event(screen, "mods:pick_active", {.row = id});
                   }
                   if (step == 2) {
                       CHECK(screen.focus_row == id);
                       if (action == edit::move) {
                           return invoke_event(screen, "mods:lower", {.row = id});
                       }
                       if (action != edit::keep) { return run_action("CONFIRM"); }
                   }
                   return run_action("QUIT");
               });
    auto expected = original;
    if (action == edit::remove) { expected.erase(expected.begin() + 1); }
    if (action == edit::move) { std::swap(expected[1], expected[2]); }
    CHECK(info.active_mod_order == expected);
    info.active_mod_order.clear();
    factory.get_mod_manager().load_mods_list(&info);
    CHECK(info.active_mod_order == expected);
    CHECK(read_entire_file(options) == before);
}

/// The first tab of world generation lists the mods a world can add beside its load order,
/// inside the three tabs of world generation. A client moves the cursor into either list by its
/// row, filters the mods by text as the native filter prompt does, and toggles the obsolete mods,
/// which shows the test data mod. Quitting asks to abort, and "yes" leaves without a world.
TEST_CASE(
    "the mod manager publishes both mod lists and follows a client",
    "[menu_screens][engine_client_component]") {
    const auto guard = screen_guard{};
    auto factory = worldfactory{};
    auto* made = static_cast<WORLDINFO*>(nullptr);
    auto stage = 0;
    auto obsolete_off = std::string{};
    auto active_row = std::string{};
    // A filter no mod name contains.
    const auto no_match = std::string{"zzzz no such mod"};
    open_stack(
        [&] { made = factory.make_new_world(); },
        [&](const snapshot_t& snapshot, const ec::screen_view& screen) {
            switch (stage++) {
                case 0: {
                    CHECK(screen.kind == "mod_manager");
                    CHECK(screen.role == "screen");
                    CHECK(
                        tab_ids(screen, "worldgen:tabs")
                        == std::vector<
                            std::string>{"worldgen:mods", "worldgen:options", "worldgen:confirm"});
                    CHECK(selected_tab(screen, "worldgen:tabs") == "worldgen:mods");
                    CHECK(selected_tab(screen, "mods:tabs") == "tab:tab_default");
                    CHECK(offers(screen, "mods:filter"));
                    CHECK(offers(screen, "mods:pick_available"));
                    const auto active = entry_ids(screen, "mods:active");
                    REQUIRE_FALSE(active.empty());
                    CHECK(std::ranges::all_of(active, [](const std::string& id) {
                        return id.starts_with("mod:");
                    }));
                    active_row = active.front();
                    // Each active mod says which ways it can move in the load order.
                    const auto& columns = row_of(screen, "mods:active", active_row).columns;
                    CHECK(std::ranges::contains(
                        columns, "shift", &game_client::interaction_column::key));
                    obsolete_off = stat_value(screen, "mods", "show_obsolete");
                    return invoke_event(screen, "mods:pick_active", {.row = active_row});
                }
                case 1:
                    CHECK(screen.focus_component == "mods:active");
                    CHECK(screen.focus_row == active_row);
                    CHECK_FALSE(has(entry_ids(screen, "mods:available"), "mod:test_data"));
                    return run_action("TOGGLE_SHOW_OBSOLETE");
                case 2: {
                    CHECK(stat_value(screen, "mods", "show_obsolete") != obsolete_off);
                    const auto available = entry_ids(screen, "mods:available");
                    CHECK(has(available, "mod:test_data"));
                    // A heading names the category of the mods under it.
                    const auto& rows = body_of<ec::list_body>(screen, "mods:available").rows;
                    REQUIRE_FALSE(rows.empty());
                    CHECK(rows.front().header);
                    CHECK(rows.front().id.starts_with("category:"));
                    const auto& parent =
                        row_of(screen, "mods:available", "mod:test_data").parent_id;
                    REQUIRE(parent);
                    CHECK(parent->starts_with("category:"));
                    return invoke_event(
                        screen, "mods:pick_available", {.row = std::string{"mod:test_data"}});
                }
                case 3:
                    CHECK(screen.focus_component == "mods:available");
                    CHECK(screen.focus_row == "mod:test_data");
                    return invoke_event(screen, "mods:filter", {.text = no_match});
                case 4:
                    CHECK(body_of<ec::list_body>(screen, "mods:available").filter == no_match);
                    CHECK(entry_ids(screen, "mods:available").empty());
                    return run_action("QUIT");
                case 5:
                    return abort_worldgen(snapshot);
                default:
                    FAIL("world generation outlived its abort");
                    return run_action("QUIT");
            }
        });
    CHECK(stage == 6);
    CHECK(made == nullptr);
}

/// The mods of a world list under their category heading beside the info of the mod under the
/// cursor. A client moves the cursor to a mod by its row and closes the list by activating the row,
/// as the native Enter does.
TEST_CASE(
    "the active world mods publish their list and close on a picked row",
    "[menu_screens][engine_client_component]") {
    const auto guard = screen_guard{};
    auto factory = worldfactory{};
    const auto mods = std::vector<mod_id>{mod_id("test_data")};
    auto stage = 0;
    open_stack(
        [&] { factory.show_active_world_mods(mods); },
        [&](const snapshot_t&, const ec::screen_view& screen) {
            switch (stage++) {
                case 0: {
                    CHECK(screen.kind == "world_mods");
                    const auto& rows = body_of<ec::list_body>(screen, "world_mods:list").rows;
                    REQUIRE(rows.size() == 2);
                    CHECK(rows[0].header);
                    CHECK(rows[0].id.starts_with("category:"));
                    CHECK(rows[1].id == "mod:test_data");
                    CHECK(rows[1].parent_id == rows[0].id);
                    CHECK(screen.focus_row == "mod:test_data");
                    CHECK_FALSE(body_of<ec::text_body>(screen, "world_mods:info").markup.empty());
                    REQUIRE(offers(screen, "bn:activate:world_mods:pick"));
                    return invoke_event(
                        screen, "bn:activate:world_mods:pick", {.row = "mod:test_data"});
                }
                default:
                    FAIL("the world mods outlived the activated row");
                    return run_action("QUIT");
            }
        });
    CHECK(stage == 1);
}

/// The last tab of world generation asks for the world name in a text prompt on top. The tab
/// itself stays under the prompt as a screen of its own, inside the tabs of world generation, so
/// that a client sees which tab the prompt belongs to and the name it edits.
TEST_CASE(
    "the world name tab publishes itself under its prompt",
    "[menu_screens][engine_client_component]") {
    const auto guard = screen_guard{};
    auto factory = worldfactory{};
    auto* made = static_cast<WORLDINFO*>(nullptr);
    auto stage = 0;
    open_stack(
        [&] { made = factory.make_new_world(); },
        [&](const snapshot_t& snapshot, const ec::screen_view& screen) {
            switch (stage++) {
                case 0:
                    CHECK(screen.kind == "mod_manager");
                    return run_action("NEXT_TAB");
                case 1:
                    REQUIRE(snapshot.context == "OPTIONS");
                    CHECK(selected_tab(screen, "worldgen:tabs") == "worldgen:options");
                    return run_action("NEXT_TAB");
                case 2: {
                    REQUIRE(snapshot.field);
                    const auto stack = stack_now();
                    REQUIRE(stack.size() >= 2);
                    const auto& tab = stack[stack.size() - 2];
                    CHECK(tab.kind == "worldgen_confirm");
                    CHECK(tab.role == "screen");
                    CHECK(selected_tab(tab, "worldgen:tabs") == "worldgen:confirm");
                    CHECK(stat_value(tab, "worldgen_confirm", "name") == snapshot.field->value);
                    CHECK(has_stat(tab, "worldgen_confirm", "save_format"));
                    CHECK(body_of<ec::text_body>(tab, "worldgen_confirm:text")
                              .markup.contains("V2 format shrinks save files"));
                    return cancel(snapshot);
                }
                case 3:
                    return abort_worldgen(snapshot);
                default:
                    FAIL("world generation outlived its abort");
                    return run_action("QUIT");
            }
        });
    CHECK(stage == 4);
    CHECK(made == nullptr);
}

/// Buy and undo choices on the same tabs a player uses. The test scenario shares a
/// trait with one job and forbids a different choice from the one the job forbids.
TEST_CASE(
    "changing character choices removes only their grants",
    "[menu_screens][new_character][creation_choices]") {
    auto& you = get_avatar();
    clear_avatar();
    const auto restore_avatar = on_out_of_scope([] { clear_avatar(); });
    const auto restore_scenario = restore_on_out_of_scope<const scenario*>(g->scen);
    const auto restore_name = restore_on_out_of_scope<std::string>(you.name);
    const auto restore_prof = restore_on_out_of_scope<profession_id>(you.prof);
    const auto restore_male = restore_on_out_of_scope<bool>(you.male);
    const auto pools = override_option("CHARACTER_POINT_POOLS", "any");
    const auto guard = screen_guard{};
    const auto perk = perk_id("test_choice_perk");
    const auto cooking = skill_id("cooking");
    auto stage = 0;
    auto points = std::string{};
    auto made = true;
    auto highlighted = false;
    open_stack(
        [&] { made = you.create(character_type::CUSTOM); },
        [&](const snapshot_t& snapshot, const ec::screen_view& screen) {
            if (snapshot.context == "YESNO") { return choose(snapshot, yes_row); }
            if (screen.kind != "new_character") {
                CAPTURE(stage, snapshot.context, snapshot.message);
                REQUIRE((stage == 9 || stage == 10));
                REQUIRE(snapshot.choices.size() == 1);
                REQUIRE(snapshot.choices.front().id == "acknowledge");
                return choose(snapshot, "acknowledge");
            }
            const auto tab = selected_tab(screen, "newchar:tabs");
            if (tab == "magic") { return run_action(stage < 16 ? "NEXT_TAB" : "PREV_TAB"); }
            const auto pick = [&](const std::string& kind, const std::string& id) {
                return invoke_event(
                    screen, "bn:activate:newchar:" + kind + "_pick", {.row = kind + ":" + id});
            };
            CAPTURE(tab, stage);
            switch (stage++) {
                case 0:
                    return run_action("NEXT_TAB");
                case 1:
                    return pick("scenario", "test_shared_trait");
                case 2:
                    REQUIRE(you.has_trait(trait_id("test_choice_shared")));
                    points = stat_value(screen, "newchar", "trait_points");
                    return run_action("NEXT_TAB");
                case 3: {
                    // The preview wears the kit of the job under the cursor, before it is taken.
                    const auto wears_hat = [&] {
                        const auto* preview = ec::find_component(*screen.root, "newchar:preview");
                        REQUIRE(preview != nullptr);
                        return std::ranges::any_of(
                            std::get<ec::grid_body>(preview->body).looks, [](const ec::look& look) {
                                return look.tile && look.tile->ends_with("worn_hat_hard");
                            });
                    };
                    if (!highlighted) {
                        CHECK_FALSE(wears_hat());
                        highlighted = true;
                        --stage;
                        return invoke_event(
                            screen, "newchar:profession_pick",
                            {.row = "profession:test_choice_dressed"});
                    }
                    CHECK(wears_hat());
                    CHECK(you.prof != profession_id("test_choice_dressed"));
                    return pick("profession", "test_choice_job_perk");
                }
                case 4:
                    REQUIRE(you.has_perk(perk));
                    return pick("profession", "test_shared_trait");
                case 5:
                    CHECK_FALSE(you.has_perk(perk));
                    CHECK(stat_value(screen, "newchar", "trait_points") == points);
                    return run_action("NEXT_TAB");
                case 6:
                    return run_action("NEXT_TAB");
                case 7: {
                    const auto* preview = ec::find_component(*screen.root, "newchar:preview");
                    REQUIRE(preview != nullptr);
                    const auto& grid = std::get<ec::grid_body>(preview->body);
                    REQUIRE(grid.cells.size() == 1);
                    REQUIRE_FALSE(grid.looks.empty());
                    CHECK(grid.looks.front().tile == (you.male ? "player_male" : "player_female"));
                    CHECK(grid.cells.front().looks.size() == grid.looks.size());
                    CHECK(row_of(screen, "newchar:traits", "trait:test_choice_first").description
                          == trait_id("test_choice_first")->desc());
                    return pick("trait", "test_choice_first");
                }
                case 8:
                    REQUIRE(you.has_trait(trait_id("test_choice_first")));
                    return pick("trait", "test_choice_scenario");
                case 9:
                    CHECK_FALSE(you.has_trait(trait_id("test_choice_scenario")));
                    return pick("trait", "test_choice_job");
                case 10:
                    CHECK_FALSE(you.has_trait(trait_id("test_choice_job")));
                    CHECK(you.has_trait(trait_id("test_choice_first")));
                    return run_action("NEXT_TAB");
                case 11:
                    REQUIRE(ec::find_component(*screen.root, "newchar:preview") != nullptr);
                    REQUIRE_FALSE(
                        bionic_id("test_choice_storage")->description.translated().empty());
                    CHECK(
                        row_of(screen, "newchar:bionics", "bionic:test_choice_storage").description
                        == bionic_id("test_choice_storage")->description.translated());
                    you.set_max_power_level(1_kJ);
                    return pick("bionic", "test_choice_storage");
                case 12:
                    REQUIRE(you.get_max_power_level() == 101_kJ);
                    return run_action("NEXT_TAB");
                case 13:
                    REQUIRE(you.get_skill_level_object(cooking).highestLevel() == 0);
                    return invoke_event(screen, "newchar:skill_raise", {.row = "skill:cooking"});
                case 14:
                    REQUIRE(you.get_skill_level(cooking, true) == 2);
                    return invoke_event(screen, "newchar:skill_lower", {.row = "skill:cooking"});
                case 15:
                    CHECK(you.get_skill_level(cooking, true) == 0);
                    CHECK(you.get_skill_level_object(cooking).highestLevel() == 0);
                    return run_action("PREV_TAB");
                case 16:
                case 17:
                case 18:
                case 19:
                    return run_action("PREV_TAB");
                case 20:
                    return pick("scenario", "evacuee");
                case 21:
                    CHECK_FALSE(you.has_bionic(bionic_id("test_choice_storage")));
                    CHECK(you.get_max_power_level() == 1_kJ);
                    return run_action("QUIT");
                default:
                    FAIL("character creation outlived its quit");
                    return run_action("QUIT");
            }
        });
    CHECK(stage == 22);
    CHECK_FALSE(made);
}

/// Character creation shows its tabs, with the shown one selected, and the points left as stats.
/// On the first tab a client moves to a point pool by its row and takes it by activating the
/// row, as the native Enter does; the next tab then lists the scenarios. Quitting asks to return to
/// the main menu, and "yes" leaves without a character.
TEST_CASE(
    "character creation publishes its tabs and takes the pool a client picks",
    "[menu_screens][engine_client_component]") {
    auto& you = get_avatar();
    clear_avatar();
    const auto restore_avatar = on_out_of_scope([] { clear_avatar(); });
    const auto restore_scenario = restore_on_out_of_scope<const scenario*>(g->scen);
    const auto restore_profession = restore_on_out_of_scope<profession_id>(you.prof);
    const auto restore_male = restore_on_out_of_scope<bool>(you.male);
    const auto pools = override_option("CHARACTER_POINT_POOLS", "any");
    const auto guard = screen_guard{};
    auto made = true;
    auto stage = 0;
    open_stack(
        [&] { made = you.create(character_type::CUSTOM); },
        [&](const snapshot_t& snapshot, const ec::screen_view& screen) {
            switch (stage++) {
                case 0: {
                    CHECK(screen.kind == "new_character");
                    CHECK(screen.role == "screen");
                    const auto tabs = tab_ids(screen, "newchar:tabs");
                    REQUIRE_FALSE(tabs.empty());
                    CHECK(tabs.front() == "points");
                    CHECK(tabs.back() == "overview");
                    CHECK(selected_tab(screen, "newchar:tabs") == "points");
                    CHECK(row_ids(screen, "newchar:pools")
                          == std::vector<
                              std::string>{"pool:multi_pool", "pool:one_pool", "pool:freeform"});
                    CHECK(row_of(screen, "newchar:pools", "pool:multi_pool").toggled
                          == std::optional{true});
                    CHECK(row_of(screen, "newchar:pools", "pool:one_pool").toggled
                          == std::optional{false});
                    CHECK(has_stat(screen, "newchar", "stat_points"));
                    return invoke_event(
                        screen, "newchar:pool", {.row = std::string{"pool:one_pool"}});
                }
                case 1:
                    CHECK(screen.focus_row == "pool:one_pool");
                    REQUIRE(offers(screen, "bn:activate:newchar:pool"));
                    return invoke_event(
                        screen, "bn:activate:newchar:pool", {.row = std::string{"pool:one_pool"}});
                case 2:
                    CHECK(row_of(screen, "newchar:pools", "pool:one_pool").toggled
                          == std::optional{true});
                    CHECK(row_of(screen, "newchar:pools", "pool:multi_pool").toggled
                          == std::optional{false});
                    CHECK_FALSE(has_stat(screen, "newchar", "stat_points"));
                    CHECK(has_stat(screen, "newchar", "points_left"));
                    return run_action("NEXT_TAB");
                case 3: {
                    CHECK(screen.kind == "new_character");
                    CHECK(selected_tab(screen, "newchar:tabs") == "scenario");
                    const auto scenarios = row_ids(screen, "newchar:scenarios");
                    REQUIRE_FALSE(scenarios.empty());
                    CHECK(std::ranges::all_of(scenarios, [](const std::string& id) {
                        return id.starts_with("scenario:");
                    }));
                    CHECK(has(scenarios, screen.focus_row));
                    CHECK(offers(screen, "newchar:scenario_filter"));
                    // What the drawn tab listed beside the scenarios.
                    const auto& info = body_of<ec::text_body>(screen, "newchar:scenario:info");
                    for (const auto* const heading :
                         {"Professions:", "Scenario Location:", "Scenario Vehicle:",
                          "Scenario Flags:"}) {
                        CHECK(info.markup.contains(heading));
                    }
                    return run_action("NEXT_TAB");
                }
                case 4: {
                    CHECK(selected_tab(screen, "newchar:tabs") == "profession");
                    CHECK(body_of<ec::text_body>(screen, "newchar:profession:info")
                              .markup.contains("Items:"));
                    CHECK_FALSE(has_stat(screen, "newchar", "net_cost"));
                    CHECK(has_stat(screen, "newchar", "gender"));
                    // A sentence, as the drawn tab had: a gender beside a job's name said nothing.
                    const auto& stats = body_of<ec::panel_body>(screen, "newchar").stats;
                    const auto other_gender =
                        std::ranges::find(stats, "other_gender_name", &ec::panel_stat::key);
                    REQUIRE(other_gender != stats.end());
                    CHECK(other_gender->label.contains("to switch to "));
                    CHECK(other_gender->value.empty());
                    const auto points_of = [&](const std::string& id) {
                        return row_of(screen, "newchar:professions", id).columns.front().value;
                    };
                    const auto taken = points_of(screen.focus_row);
                    const auto rows = row_ids(screen, "newchar:professions");
                    const auto other = std::ranges::find_if(rows, [&](const std::string& id) {
                        return points_of(id) != taken;
                    });
                    REQUIRE(other != rows.end());
                    return invoke_event(screen, "newchar:profession_pick", {.row = *other});
                }
                case 5:
                    CHECK(has_stat(screen, "newchar", "net_cost"));
                    return run_action("NEXT_TAB");
                case 6: {
                    if (selected_tab(screen, "newchar:tabs") != "overview") {
                        --stage;
                        return run_action("NEXT_TAB");
                    }
                    const auto& summary = body_of<ec::text_body>(screen, "newchar:summary");
                    for (const auto* const heading :
                         {"Height:", "Stats:", "Traits: ", "Bionics: ", "Spells: ", "Skills:",
                          "Vehicle: ", "Companions: ", "Cash: ", "Pets: ", "Addictions: ",
                          "Items:"}) {
                        CHECK(summary.markup.contains(heading));
                    }
                    return run_action("QUIT");
                }
                case 7:
                    REQUIRE(snapshot.context == "YESNO");
                    return choose(snapshot, yes_row);
                default:
                    FAIL("character creation outlived its quit");
                    return run_action("QUIT");
            }
        });
    CHECK(stage == 8);
    CHECK_FALSE(made);
}

/// The menu loads the character for it, and then drops the maps. Workers still made squares at the
/// edge of them. The menu loads all game data anew, so this has a process of its own.
TEST_CASE("the menu makes a template of a saved character", "[menu_screens][save]") {
    CHECK(passes_in_own_process([] {
        const auto world = world_generator->active_world->info->world_name;
        disable_mapgen = false;
        // Before the name changes, because the avatar has no save id and its name stands for it.
        switch_character("Kestrel");
        get_avatar().name = "Kestrel";
        REQUIRE_FALSE(get_overmapbuffer(dimension_id()).seen(get_avatar().abs_omt_pos()));
        const auto land = see_own_land();
        REQUIRE(g->save(false));
        // Only what is in the save comes back.
        forget_overmaps();
        while_world_is_closed([] {});
        REQUIRE(get_overmapbuffer(dimension_id()).seen(land));
        // As the menu does when it opens.
        world_generator->set_active_world(nullptr);

        auto menu = main_menu{};
        (menu.*menu_member(menu_strings{}))();
        menu.*menu_member(menu_row{}) = 1;
        auto questions = 0;
        auto drained = false;
        const auto guard = screen_guard{};
        open_stack(
            [&] {
                (menu.*menu_member(menu_world_tab{}))(world);
                drained = submap_loader.is_fully_drained();
                submap_loader.drain_lazy_loads();
            },
            [&](const snapshot_t& snapshot, const ec::screen_view&) {
                // "Character to Template", then the only character.
                return choose(snapshot, ++questions == 1 ? "entry:3" : "entry:0");
            });

        CHECK(questions == 2);
        CHECK(file_exist(PATH_INFO::templatedir() + "Kestrel.template"));
        CHECK(drained);
    }));
}

/// What a test of the whole main menu gives back.
struct main_menu_worlds {
    // The main menu leaves a blank avatar.
    on_out_of_scope restore_avatar{[] {
        new_avatar();
        clear_avatar();
    }};
    screen_guard guard = screen_guard{};
    // The main menu rescans the worlds and deactivates the active one, so it gets its own factory.
    std::unique_ptr<worldfactory> factory = swapped_factory();
    on_out_of_scope restore{[this] {
        std::swap(world_generator, factory);
        if (world_generator->active_world) {
            get_options().set_world_options(&world_generator->active_world->info->WORLD_OPTIONS);
        }
    }};
    // Without a world the options of the data are 0, such as the most stamina. Only the data would
    // bring them back.
    restore_on_out_of_scope<options_manager::options_container> data_options{
        get_options().external_overrides};

    static auto swapped_factory() -> std::unique_ptr<worldfactory> {
        auto factory = std::make_unique<worldfactory>();
        std::swap(world_generator, factory);
        return factory;
    }
};

/// The main menu publishes its title art, color markup kept, as the banner over its tabs.
TEST_CASE(
    "the main menu publishes its title art as a banner",
    "[menu_screens][engine_client_component]") {
    const auto worlds = main_menu_worlds{};
    auto menu = main_menu{};
    auto stage = 0;
    open_stack(
        [&] { CHECK_FALSE(menu.opening_screen()); },
        [&](const snapshot_t& snapshot, const ec::screen_view& screen) {
            switch (stage++) {
                case 0: {
                    CHECK(screen.kind == "main_menu");
                    const auto& banner = body_of<ec::text_body>(screen, "main_menu:banner");
                    CHECK(banner.role == "banner");
                    CHECK(banner.markup.contains("<color_"));
                    CHECK(banner.markup.contains("____"));
                    CHECK(part(screen, "main_menu:body").children.front().id == "main_menu:banner");
                    return invoke_event(screen, "main_menu:tab", {.row = "load"});
                }
                case 1:
                    CHECK(body_of<ec::text_body>(screen, "main_menu:tip")
                              .markup.contains("Use links in MOTD to report them."));
                    return run_action("QUIT");
                case 2:
                    REQUIRE(snapshot.context == "YESNO");
                    return choose(snapshot, yes_row);
                default:
                    FAIL("the main menu outlived its quit");
                    return run_action("QUIT");
            }
        });
    CHECK(stage == 3);
}

namespace {

auto marker_place() -> tripoint_bub_ms { return get_avatar().bub_pos() + tripoint_rel_ms(3, 0, 0); }

/// Whether the saved square at `at` of the open world has the furniture of the first world.
auto saved_square_has_marker(const dimension_id& dimension, const tripoint_abs_omt& at) -> bool {
    auto text = std::string{};
    g->get_active_world()->read_map_omt(dimension.str(), at, [&](JsonIn& in) {
        text = in.substr(0);
    });
    return text.contains("test_fluid_tank");
}

auto save_of(const std::string& character) -> std::string {
    return base64_encode(character) + SAVE_EXTENSION;
}

auto read_save(const std::string& character) -> std::string {
    auto text = std::string{};
    REQUIRE(g->get_active_world()->read_from_file(save_of(character), [&](std::istream& in) {
        text.assign(std::istreambuf_iterator<char>(in), {});
    }));
    return text;
}

auto write_save(const std::string& character, const std::string& text) -> void {
    g->get_active_world()->allow_saves();
    REQUIRE(g->get_active_world()->write_to_file(
        save_of(character), [&](std::ostream& out) { out << text; }, "save of the test"));
}

/// The same save, but its load fails when the maps are already there.
auto broken_after_its_maps(std::string text) -> std::string {
    const auto key = std::string{"\"stair_monsters\":"};
    const auto at = text.find(key);
    REQUIRE(at != std::string::npos);
    return text.replace(at, key.size(), key + "5,\"was_stair_monsters\":");
}

enum class menu_action : int { template_of, failed_load };

/// Chooses "Character to Template" or "Load" in the menu, then `character`.
auto use_menu(menu_action action, const WORLDINFO& world, const std::string& character) -> void {
    const auto found = std::ranges::find_if(world.world_saves, [&](const save_t& save) {
        return save.decoded_name() == character;
    });
    REQUIRE(found != world.world_saves.end());
    const auto row =
        "entry:" + std::to_string(std::ranges::distance(world.world_saves.begin(), found));
    auto menu = main_menu{};
    (menu.*menu_member(menu_strings{}))();
    menu.*menu_member(menu_row{}) = 1;
    const auto guard = screen_guard{};
    const auto templating = action == menu_action::template_of;
    auto questions = 0;
    auto loaded = false;
    const auto message = capture_debugmsg_during([&] {
        open_stack(
            [&] {
                if (templating) {
                    (menu.*menu_member(menu_world_tab{}))(world.world_name);
                } else {
                    loaded = (menu.*menu_member(menu_load{}))(world.world_name);
                }
            },
            [&](const snapshot_t& snapshot, const ec::screen_view&) {
                return choose(snapshot, templating && ++questions == 1 ? "entry:3" : row);
            });
    });
    REQUIRE_FALSE(loaded);
    REQUIRE(message.contains("Bad save") != templating);
}

auto& menu_lazy_jobs(submap_load_manager& loader);
template <auto Member> struct open_menu_lazy_jobs {
    friend auto& menu_lazy_jobs(submap_load_manager& loader) { return loader.*Member; }
};
template struct open_menu_lazy_jobs<&submap_load_manager::lazy_omt_futures_>;

/// A job for `jobs` that runs for a while and then says whether the game data was still there.
template <typename Key, typename Result>
auto slow_job(const std::map<Key, std::future<Result>>& /*jobs*/, std::atomic<bool>& saw_data)
    -> std::future<Result> {
    return std::async(std::launch::async, [&saw_data] {
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
        saw_data = DynamicDataLoader::get_instance().is_data_finalized();
        return Result{};
    });
}

/// As the player leaves a game for the menu.
auto save_and_quit() -> void {
    g->uquit = QUIT_SAVED;
    g->cleanup_at_end();
    world_generator->set_active_world(nullptr);
}

/// A world with characters in the main world and outside it, marked there, and a second world.
/// The player has left the first one for the menu.
struct two_left_worlds {
    two_left_worlds();

    WORLDINFO* first;
    format_world* second;
    tripoint_abs_omt home;
    tripoint_abs_omt far;
    dimension_id other = dimension_id("other_marked");

    /// Whether the squares of the first world are in the save of the active one.
    auto check_markers(bool are_there, const char* after) const -> void;
    /// Opens the second world from the menu and saves it. With `job`, a map job of the last world
    /// still runs when the menu does that, which takes a way that leaves the game data loaded.
    auto save_second(const char* after, bool job = false) -> void;
    /// Breaks the save of `character` and returns what it was.
    auto break_save(const std::string& character) -> std::string;
    auto mend_save(const std::string& character, const std::string& good) -> void;
};

two_left_worlds::two_left_worlds() {
    first = world_generator->active_world->info;
    // Never destroyed: the process ends with it open.
    second = new format_world(save_format::V2_COMPRESSED_SQLITE3);
    // Opening a world resets it, and without it a save writes no square.
    disable_mapgen = false;
    // Its own thing at the place where the first world gets the marker.
    get_map().furn_set(marker_place(), furn_str_id("f_chair"));
    get_avatar().name = "Bree";
    get_avatar().set_save_id("Bree");
    see_own_land();
    REQUIRE(g->save(false));
    format_world::open(*first);
    disable_mapgen = false;
    MAPBUFFER_REGISTRY.for_each([](const dimension_id&, mapbuffer& buffer) { buffer.clear(); });
    g->release_active_load_regions();
    g->m = map(g_mapsize);
    g->load_map(point_abs_sm(g->m.get_abs_sub().x(), g->m.get_abs_sub().y()));

    get_map().furn_set(marker_place(), furn_str_id("test_fluid_tank"));
    home = project_to<coords::omt>(map_local_to_abs(get_map(), marker_place()));
    get_avatar().name = "Robin";
    get_avatar().set_save_id("Robin");
    see_own_land();
    REQUIRE(g->save(false));
    // Kestrel makes the journey, because the land seen on arrival belongs to who travels.
    switch_character("Kestrel");
    get_avatar().name = "Kestrel";
    REQUIRE(g->travel_to_dimension(
        other, world_type_id("default"), std::nullopt, player_reality_bubble_origin()));
    get_map().furn_set(marker_place(), furn_str_id("test_fluid_tank"));
    far = project_to<coords::omt>(map_local_to_abs(get_map(), marker_place()));
    REQUIRE(g->save(false));
    REQUIRE(saved_square_has_marker(dimension_id(), home));
    REQUIRE(saved_square_has_marker(other, far));
    save_and_quit();
}

auto two_left_worlds::save_second(const char* after, bool job) -> void {
    world_generator->set_active_world(&second->info);
    // It has a square of its own there, which a foreign one would replace.
    auto own = std::string{};
    g->get_active_world()->read_map_omt("", home, [&](JsonIn& in) { own = in.substr(0); });
    REQUIRE(own.contains("f_chair"));
    REQUIRE_FALSE(own.contains("test_fluid_tank"));
    auto saw_data = std::atomic<bool>{false};
    if (job) {
        REQUIRE(DynamicDataLoader::get_instance().is_data_finalized());
        auto& jobs = menu_lazy_jobs(submap_loader);
        jobs.emplace(typename std::remove_reference_t<decltype(jobs)>::key_type{},
                     slow_job(jobs, saw_data));
    }
    g->setup();
    // Also without a wait in setup(), the job must not outlive `saw_data`.
    submap_loader.drain_lazy_loads();
    // setup() waits for map jobs before the data goes.
    if (job) { CHECK(saw_data); }
    REQUIRE(g->load(save_t::from_save_id("Bree")));
    REQUIRE(g->save(false));
    check_markers(false, after);
    save_and_quit();
}

auto two_left_worlds::check_markers(bool are_there, const char* after) const -> void {
    CAPTURE(after);
    CHECK(saved_square_has_marker(dimension_id(), home) == are_there);
    CHECK(saved_square_has_marker(other, far) == are_there);
}

auto two_left_worlds::break_save(const std::string& character) -> std::string {
    world_generator->set_active_world(first);
    auto good = read_save(character);
    write_save(character, broken_after_its_maps(good));
    world_generator->set_active_world(nullptr);
    return good;
}

auto two_left_worlds::mend_save(const std::string& character, const std::string& good) -> void {
    world_generator->set_active_world(first);
    write_save(character, good);
}

/// Saving and quitting, and "Character to Template", each followed by a save elsewhere.
auto leave_by_template() -> void {
    auto worlds = two_left_worlds();
    worlds.save_second("save and quit");

    use_menu(menu_action::template_of, *worlds.first, "Kestrel");
    worlds.save_second("Character to Template", true);

    use_menu(menu_action::template_of, *worlds.first, "Kestrel");
    world_generator->set_active_world(&worlds.second->info);
    g->setup();
    get_avatar() = avatar();
    REQUIRE(get_avatar().create(character_type::NOW));
    get_avatar().set_save_id("Newt");
    REQUIRE(((*g).*menu_member(menu_start_game{}))());
    REQUIRE(g->save(false));
    // The new character knows nothing of the world that was left.
    CHECK_FALSE(read_save("Newt").contains("other_marked"));
}

/// Loads that fail, of a character of the main world and of one outside it.
auto leave_by_failed_loads() -> void {
    auto worlds = two_left_worlds();
    auto good = worlds.break_save("Robin");
    use_menu(menu_action::failed_load, *worlds.first, "Robin");
    worlds.save_second("a failed load in the main world");
    worlds.mend_save("Robin", good);
    world_generator->set_active_world(nullptr);

    good = worlds.break_save("Kestrel");
    use_menu(menu_action::failed_load, *worlds.first, "Kestrel");
    worlds.save_second("a failed load in another dimension");

    use_menu(menu_action::failed_load, *worlds.first, "Kestrel");
    worlds.mend_save("Kestrel", good);
    g->setup();
    REQUIRE(g->load(save_t::from_save_id("Kestrel")));
    REQUIRE(g->save(false));
    worlds.check_markers(true, "a failed load, in its own world");
}

/// Finish the preset from its overview, optionally checking it before and after a new description.
auto finish_preset(
    const std::string& name, const std::function<void(const char*)>& check_transfer = {}) -> void {
    const auto guard = screen_guard{};
    auto made = false;
    auto visits = 0;
    open_stack([&] { made = get_avatar().create(character_type::TEMPLATE, name); },
               [&](const snapshot_t& snapshot, const ec::screen_view& screen) {
                   if (snapshot.context == "YESNO") { return choose(snapshot, yes_row); }
                   REQUIRE(selected_tab(screen, "newchar:tabs") == "overview");
                   ++visits;
                   if (check_transfer) {
                       check_transfer(visits == 1 ? "template load" : "new description");
                       if (visits == 1) { return run_action("RANDOMIZE_CHAR_DESCRIPTION"); }
                       CHECK(get_avatar().name != name);
                   }
                   return run_action("NEXT_TAB");
               });
    REQUIRE(made);
    REQUIRE(visits == (check_transfer ? 2 : 1));
}

/// A regular preset starts a fresh survivor. Give the template a wound and no gear, then check
/// that finishing the overview restores full health and supplies the profession's starting items.
TEST_CASE(
    "a regular preset resets wounds and supplies profession gear",
    "[menu_screens][new_character][transfer_template]") {
    const auto preset = [] {
        const auto world = format_world(save_format::V2_COMPRESSED_SQLITE3);
        auto& you = get_avatar();
        const auto left = bodypart_str_id("arm_l");
        you.name = "Preset140";
        you.set_part_hp_cur(left, 46);
        you.get_part(left).set_damage_bandaged(38);
        you.save_template("Preset140", points_left{});
        you = avatar{};
        finish_preset("Preset140");
        CHECK(you.get_part_hp_cur(left) == 84);
        CHECK(you.get_part_hp_max(left) == 84);
        CHECK(you.get_part(left).get_damage_bandaged() == 0);
        CHECK(you.is_wearing(itype_id("jeans")));
        CHECK(player_has_item_of_type("pockknife"));
    };
    CHECK(passes_in_own_process(preset));
}

/// Export a saved survivor through the world menu. The hand and wounds belong to the saved body,
/// so check them on both overview visits, after starting in another world and after reloading.
TEST_CASE(
    "a transfer keeps the wielded knife and treated wounds",
    "[menu_screens][new_character][transfer_template][save]") {
    const auto transfer = [] {
        auto destination = format_world(save_format::V2_COMPRESSED_SQLITE3);
        format_world::open(*destination.before);
        disable_mapgen = false;
        auto& you = get_avatar();
        const auto name = std::string{"Transfer140"};
        switch_character(name);
        you.name = name;
        const auto left = bodypart_str_id("arm_l");
        const auto right = bodypart_str_id("arm_r");
        you.recalc_hp();
        you.set_part_hp_cur(left, 46);
        you.set_part_hp_cur(right, 57);
        you.get_part(left).set_damage_bandaged(38);
        you.get_part(right).set_damage_disinfected(27);
        you.add_effect(efftype_id("bandaged"), 6_hours, left);
        you.add_effect(efftype_id("disinfected"), 6_hours, right);
        you.add_effect(efftype_id("bite"), 5_turns, left);
        REQUIRE_FALSE(you.wield(item::spawn("pockknife")));
        REQUIRE_FALSE(you.wear_item(item::spawn("backpack"), false));
        you.i_add(item::spawn("rock"));
        const auto check_survivor = [&](const char* stage) {
            INFO(stage);
            CHECK(you.primary_weapon().typeId() == itype_id("pockknife"));
            CHECK(you.is_wearing(itype_id("backpack")));
            CHECK(player_has_item_of_type("rock"));
            CHECK(you.get_part_hp_cur(left) == 46);
            CHECK(you.get_part_hp_max(left) == 84);
            CHECK(you.get_part_hp_cur(right) == 57);
            CHECK(you.get_part_hp_max(right) == 84);
            CHECK(you.get_part(left).get_damage_bandaged() == 38);
            CHECK(you.get_part(right).get_damage_disinfected() == 27);
            CHECK(you.has_effect(efftype_id("bandaged"), left));
            CHECK(you.has_effect(efftype_id("disinfected"), right));
            CHECK(you.has_effect(efftype_id("bite"), left));
        };
        check_survivor("original");
        see_own_land();
        REQUIRE(g->save(false));
        save_and_quit();
        use_menu(menu_action::template_of, *destination.before, name);
        world_generator->set_active_world(&destination.info);
        g->setup(false);
        finish_preset(name, check_survivor);
        REQUIRE(((*g).*menu_member(menu_start_game{}))());
        check_survivor("start game");
        REQUIRE(g->save(false));
        const auto saved = save_t::from_save_id(you.get_save_id());
        g->setup(false);
        REQUIRE(g->load(saved));
        check_survivor("reload");
    };
    CHECK(passes_in_own_process(transfer));
}

} // namespace

/// The menu loads all game data anew and the fault is state that stays in the process, so each
/// kind of way has a process of its own.
TEST_CASE("a template leaves nothing of its world behind", "[menu_screens][save]") {
    CHECK(passes_in_own_process(leave_by_template));
}

TEST_CASE("a failed load leaves nothing of its world behind", "[menu_screens][save]") {
    CHECK(passes_in_own_process(leave_by_failed_loads));
}

/// A tab and a row name one hotkey each, so the menu reads every other key as typed, as BN does.
TEST_CASE("the main menu takes both cases of a hotkey", "[menu_screens][engine_client_component]") {
    const auto worlds = main_menu_worlds{};
    auto menu = main_menu{};
    auto stage = 0;
    const auto steps = std::array<std::pair<std::string, std::string>, 9>{{
        {"w", "world"},
        {"c", "credits"},
        {"m", "motd"},
        {"n", "new_game"},
        {"A", "load"},
        {"W", "world"},
        {"t", "settings"},
        {"T", "settings"},
        // The hotkey of Distractions, which the client names by its capital.
        {"d", ""},
    }};
    open_stack([&] { CHECK_FALSE(menu.opening_screen()); },
               [&](const snapshot_t& snapshot, const ec::screen_view& screen) {
                   const auto at = static_cast<size_t>(stage++);
                   if (at > 0 && at < steps.size()) {
                       CAPTURE(steps[at - 1].first);
                       CHECK(selected_tab(screen, "main_menu:tabs") == steps[at - 1].second);
                   }
                   if (at < steps.size()) {
                       return invoke_event(screen, "bn:key", {.text = steps[at].first});
                   }
                   if (at == steps.size()) {
                       CHECK(screen.kind == "distraction_manager");
                       return run_action("QUIT");
                   }
                   if (snapshot.context == "YESNO") { return choose(snapshot, yes_row); }
                   return invoke_event(screen, "bn:key", {.text = "q"});
               });
    CHECK(stage == static_cast<int>(steps.size()) + 3);
}

/// A client sends the small e as the choice of the Help tab, after which E and ? find it chosen.
TEST_CASE(
    "the help tab opens the help as its hotkey does", "[menu_screens][engine_client_component]") {
    const auto worlds = main_menu_worlds{};
    get_help().load();
    auto menu = main_menu{};
    auto stage = 0;
    open_stack([&] { CHECK_FALSE(menu.opening_screen()); },
               [&](const snapshot_t& snapshot, const ec::screen_view& screen) {
                   switch (stage++) {
                       case 0:
                           return invoke_event(screen, "main_menu:tab", {.row = "help"});
                       case 1:
                           CHECK(screen.kind == "help");
                           return run_action("QUIT");
                       case 2:
                           CHECK(screen.kind == "main_menu");
                           return invoke_event(screen, "bn:key", {.text = "q"});
                       default:
                           REQUIRE(snapshot.context == "YESNO");
                           return choose(snapshot, yes_row);
                   }
               });
    CHECK(stage == 4);
}
