#include "auto_note.h"
#include "auto_pickup.h"
#include "avatar.h"
#include "catch/catch.hpp"
#include "client_screen_support.h"
#include "color.h"
#include "distraction_manager.h"
#include "engine_client/engine_client_component.h"
#include "game.h"
#include "json.h"
#include "mapgen/map_extras.h"
#include "options.h"
#include "player_helpers.h"
#include "safemode_ui.h"
#include "state_helpers.h"
#include "utils/generic_factory.h"

#include <algorithm>
#include <functional>
#include <optional>
#include <ranges>
#include <sstream>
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
auto column_value(const ec::row& entry, const std::string& key) -> std::string {
    const auto found = std::ranges::find(entry.columns, key, &game_client::interaction_column::key);
    INFO(key);
    REQUIRE(found != entry.columns.end());
    return found->value;
}
auto field_value(const ec::screen_view& screen, const std::string& form, const std::string& id)
    -> std::optional<std::string> {
    const auto& fields = body_of<ec::form_body>(screen, form).fields;
    const auto found = std::ranges::find(fields, id, &ec::form_field::id);
    return found == fields.end() ? std::nullopt : std::optional{found->value};
}
auto selected_tab(const ec::screen_view& screen, const std::string& id) -> std::string {
    const auto& tabs = body_of<ec::tabs_body>(screen, id).tabs;
    const auto found = std::ranges::find(tabs, true, &ec::tab_entry::selected);
    REQUIRE(found != tabs.end());
    return found->id;
}
auto offers(const ec::screen_view& screen, const std::string& id) -> bool {
    return std::ranges::contains(screen.affordances, id, &ec::affordance::id);
}

auto has_canvas(const ec::component& part) -> bool {
    return ec::component_kind(part) == "canvas" || std::ranges::any_of(part.children, has_canvas);
}

} // namespace

/// The auto pickup editor used to publish only its drawn terminal. This opens the real editor
/// over two pages of rules and checks that the pages are tabs over the rules of the shown one,
/// that a client's select moves the cursor with the editor following it, that the editor sets the
/// include or exclude and the text of that rule, that Enter on a rule opens the native prompt
/// whose cancel leaves the rule as it was, and that saving on quit writes the edits back to the
/// rules the editor was opened on.
TEST_CASE(
    "the auto pickup editor publishes its pages and rules and edits the one a client selects",
    "[rule_editor_screens][engine_client_component]") {
    clear_all_state();
    auto global = auto_pickup::rule_list{};
    global.emplace_back("apple", true, false);
    global.emplace_back("*rock*", false, true);
    auto character = auto_pickup::rule_list{};
    auto ui = auto_pickup::user_interface{};
    ui.title = " AUTO PICKUP MANAGER ";
    ui.tabs.emplace_back("[<Global>]", global);
    ui.tabs.emplace_back("[<Character>]", character);
    ui.is_autopickup = true;
    const auto guard = screen_guard{};
    auto stage = 0;
    open_stack(
        [&] { ui.show(); },
        [&](const snapshot_t& snapshot, const ec::screen_view& screen) {
            switch (stage++) {
                case 0: {
                    CHECK(screen.kind == "auto_pickup");
                    CHECK(screen.role == "screen");
                    CHECK(screen.title == "AUTO PICKUP MANAGER");
                    CHECK(std::ranges::contains(
                        body_of<ec::panel_body>(screen, "auto_pickup:panel").stats, "column",
                        &ec::panel_stat::key));
                    CHECK(selected_tab(screen, "auto_pickup:tabs") == "tab:0");
                    CHECK(body_of<ec::tabs_body>(screen, "auto_pickup:tabs").tabs[1].label
                          == "[Character]");
                    CHECK(row_ids(screen, "auto_pickup:rules")
                          == std::vector<std::string>{"rule:1", "rule:2"});
                    CHECK(screen.focus_row == "rule:1");
                    // An inactive rule is told by its switch, and drawn gray as natively.
                    const auto& off = row_named(screen, "auto_pickup:rules", "rule:2");
                    CHECK(off.toggled == std::optional{false});
                    CHECK(column_value(off, "type") == "Exclude");
                    CHECK(std::ranges::contains(
                        body_of<ec::panel_body>(screen, "auto_pickup:panel").stats, "enabled",
                        &ec::panel_stat::key));
                    // The registered actions of the editor are offered beside its own.
                    CHECK(offers(screen, "ADD_RULE"));
                    CHECK(offers(screen, "SWITCH_AUTO_PICKUP_OPTION"));
                    return invoke_event(screen, "auto_pickup:select", {.row = "rule:2"});
                }
                case 1:
                    CHECK(screen.focus_row == "rule:2");
                    CHECK(field_value(screen, "auto_pickup:editor", "rule") == "*rock*");
                    CHECK(field_value(screen, "auto_pickup:editor", "type") == "exclude");
                    CHECK(field_value(screen, "auto_pickup:editor", "active") == "false");
                    return invoke_event(
                        screen, "auto_pickup:set", {.row = "active", .text = "true"});
                case 2:
                    CHECK(row_named(screen, "auto_pickup:rules", "rule:2").toggled
                          == std::optional{true});
                    CHECK(field_value(screen, "auto_pickup:editor", "active") == "true");
                    return invoke_event(
                        screen, "auto_pickup:set", {.row = "type", .text = "include"});
                case 3:
                    CHECK(column_value(row_named(screen, "auto_pickup:rules", "rule:2"), "type")
                          == "Include");
                    return invoke_event(
                        screen, "auto_pickup:set", {.row = "rule", .text = "test_rock"});
                case 4:
                    CHECK(row_named(screen, "auto_pickup:rules", "rule:2").label == "test_rock");
                    REQUIRE(offers(screen, "bn:activate:auto_pickup:select"));
                    return invoke_event(screen, "bn:activate:auto_pickup:select", {.row = "rule:1"});
                case 5:
                    // Enter on the rule column opens the native prompt for its text.
                    CHECK(screen.kind != "auto_pickup");
                    CHECK(snapshot.message.contains("* is used as a Wildcard."));
                    return cancel(snapshot);
                case 6:
                    CHECK(screen.kind == "auto_pickup");
                    CHECK(screen.focus_row == "rule:1");
                    CHECK(row_named(screen, "auto_pickup:rules", "rule:1").label == "apple");
                    return invoke_event(screen, "auto_pickup:tab", {.row = "tab:1"});
                case 7:
                    CHECK(selected_tab(screen, "auto_pickup:tabs") == "tab:1");
                    CHECK(row_ids(screen, "auto_pickup:rules").empty());
                    // A page without rules has no rule to edit.
                    CHECK_FALSE(has_part(screen, "auto_pickup:editor"));
                    return run_action("QUIT");
                case 8:
                    // The edits are kept.
                    return invoke_event(screen, "YES");
                default:
                    FAIL_CHECK("the editor reads input after it closed");
                    return run_action("QUIT");
            }
        });
    CHECK(stage == 9);
    REQUIRE(global.size() == 2);
    CHECK(global[0].sRule == "apple");
    CHECK(global[1].sRule == "test_rock");
    CHECK_FALSE(global[1].bExclude);
    CHECK(global[1].bActive);
}

/// The safe mode manager used to publish only its drawn terminal. This opens the real manager on
/// no rules and checks that it says how to start, that the native default ruleset shows as rules,
/// that the editor sets each column of the rule under the cursor and offers a distance only where
/// the rule uses one, that the character page refuses edits until a character is loaded, and that
/// declining to save on quit puts the old rules back.
TEST_CASE(
    "the safe mode manager publishes its rules and edits the columns a client sets",
    "[rule_editor_screens][engine_client_component]") {
    // The test unloads the character by its name; the name comes back when the test ends.
    const auto name = restore_on_out_of_scope<std::string>(get_avatar().name);
    clear_all_state();
    auto& you = get_avatar();
    clear_character(you, false);
    you.name.clear();
    // A manager of its own starts without rules and leaves the game's alone.
    auto manager = safemode{};
    REQUIRE(manager.empty());
    const auto guard = screen_guard{};
    auto stage = 0;
    open_stack(
        [&] { manager.show(" SAFE MODE MANAGER ", false); },
        [&](const snapshot_t& snapshot, const ec::screen_view& screen) {
            switch (stage++) {
                case 0:
                    CHECK(screen.kind == "safemode");
                    CHECK(selected_tab(screen, "safemode:tabs") == "global");
                    CHECK(row_ids(screen, "safemode:rules").empty());
                    CHECK(body_of<ec::list_body>(screen, "safemode:rules")
                              .empty.starts_with("Safe Mode manager currently inactive."));
                    return run_action("ADD_DEFAULT_RULESET");
                case 1: {
                    CHECK(row_ids(screen, "safemode:rules")
                          == std::vector<std::string>{"rule:1", "rule:2"});
                    // The native cursor goes to the last rule added: the sound rule.
                    CHECK(screen.focus_row == "rule:2");
                    const auto& sound = row_named(screen, "safemode:rules", "rule:2");
                    CHECK(column_value(sound, "category") == "Sound");
                    CHECK(column_value(sound, "proximity") == "5");
                    CHECK(field_value(screen, "safemode:editor", "proximity") == "5");
                    CHECK(field_value(screen, "safemode:editor", "active") == "true");
                    return invoke_event(screen, "safemode:set", {.row = "active", .text = "false"});
                }
                case 2: {
                    CHECK(row_named(screen, "safemode:rules", "rule:2").toggled
                          == std::optional{false});
                    CHECK(field_value(screen, "safemode:editor", "active") == "false");
                    return invoke_event(
                        screen, "safemode:set", {.row = "category", .text = "hostile"});
                }
                case 3:
                    CHECK(column_value(row_named(screen, "safemode:rules", "rule:2"), "category")
                          == "Hostile");
                    // A whitelisted hostile rule takes no distance.
                    CHECK(field_value(screen, "safemode:editor", "proximity") == std::nullopt);
                    return invoke_event(
                        screen, "safemode:set", {.row = "list", .text = "blacklist"});
                case 4:
                    CHECK(field_value(screen, "safemode:editor", "proximity") == "5");
                    return invoke_event(screen, "safemode:set", {.row = "proximity", .text = "7"});
                case 5:
                    CHECK(column_value(row_named(screen, "safemode:rules", "rule:2"), "proximity")
                          == "7");
                    return invoke_event(screen, "safemode:select", {.row = "rule:1"});
                case 6:
                    CHECK(screen.focus_row == "rule:1");
                    REQUIRE(offers(screen, "bn:activate:safemode:select"));
                    return invoke_event(screen, "bn:activate:safemode:select", {.row = "rule:1"});
                case 7:
                    CHECK(snapshot.message.contains("* is used as a Wildcard."));
                    return cancel(snapshot);
                case 8:
                    CHECK(screen.focus_row == "rule:1");
                    CHECK(field_value(screen, "safemode:editor", "attitude") == "hostile");
                    return invoke_event(screen, "safemode:set", {.row = "attitude", .text = "any"});
                case 9:
                    CHECK(field_value(screen, "safemode:editor", "attitude") == "any");
                    return invoke_event(screen, "safemode:tab", {.row = "character"});
                case 10:
                    CHECK(selected_tab(screen, "safemode:tabs") == "character");
                    CHECK(row_ids(screen, "safemode:rules").empty());
                    CHECK(body_of<ec::list_body>(screen, "safemode:rules").empty
                          == "Please load a character first to use this page!");
                    CHECK_FALSE(has_part(screen, "safemode:editor"));
                    return run_action("QUIT");
                case 11:
                    // The changes are not kept.
                    return invoke_event(screen, "NO");
                default:
                    FAIL_CHECK("the manager reads input after it closed");
                    return run_action("QUIT");
            }
        });
    CHECK(stage == 12);
    CHECK(manager.empty());
}

/// The auto notes manager used to publish only its drawn terminal. This opens the real manager,
/// first before any map extra is discovered, where it says so and offers no row to pick, then with
/// one discovered, where Enter on its row a client runs toggles its note as the native CONFIRM
/// does, and saving on quit writes the toggle to the settings.
TEST_CASE(
    "the auto notes manager publishes the discovered map extras and toggles the one a client runs",
    "[rule_editor_screens][engine_client_component]") {
    clear_all_state();
    auto& settings = get_auto_notes_settings();
    const auto old_settings = settings;
    settings = auto_notes::auto_note_settings{};
    const auto guard = screen_guard{};
    auto stage = 0;
    open_stack([] { auto_notes::auto_note_manager_gui{}.show(); },
               [&](const snapshot_t&, const ec::screen_view& screen) {
                   if (stage++ == 0) {
                       CHECK(screen.kind == "auto_notes");
                       CHECK(row_ids(screen, "auto_notes:extras").empty());
                       CHECK(body_of<ec::list_body>(screen, "auto_notes:extras").empty
                             == "Discover more special encounters to populate this list");
                       CHECK_FALSE(offers(screen, "auto_notes:select"));
                   }
                   return run_action("QUIT");
               });
    CHECK(stage == 1);

    const auto& extras = MapExtras::mapExtraFactory().get_all();
    const auto noted = std::ranges::find_if(extras, &map_extra::autonote);
    REQUIRE(noted != extras.end());
    const auto id = noted->id;
    const auto row = "extra:" + id.str();
    settings.set_discovered(id);
    const auto was_enabled = settings.has_auto_note_enabled(id);
    stage = 0;
    open_stack(
        [] { auto_notes::auto_note_manager_gui{}.show(); },
        [&](const snapshot_t&, const ec::screen_view& screen) {
            switch (stage++) {
                case 0: {
                    CHECK(row_ids(screen, "auto_notes:extras") == std::vector{row});
                    CHECK(screen.focus_row == row);
                    const auto& entry = row_named(screen, "auto_notes:extras", row);
                    CHECK(entry.label == noted->name());
                    CHECK(column_value(entry, "symbol") == noted->get_symbol());
                    CHECK(entry.toggled == std::optional{was_enabled});
                    REQUIRE(offers(screen, "bn:activate:auto_notes:select"));
                    return invoke_event(screen, "bn:activate:auto_notes:select", {.row = row});
                }
                case 1:
                    CHECK(row_named(screen, "auto_notes:extras", row).toggled
                          == std::optional{!was_enabled});
                    return run_action("QUIT");
                case 2:
                    return invoke_event(screen, "YES");
                default:
                    FAIL_CHECK("the manager reads input after it closed");
                    return run_action("QUIT");
            }
        });
    CHECK(stage == 3);
    CHECK(settings.has_auto_note_enabled(id) == !was_enabled);
    settings = old_settings;
}

/// The distractions manager used to publish only its drawn terminal. This opens the real manager
/// and checks that it lists each distraction by the name its setting is saved under, that a
/// client's select moves the cursor and the description beside the list follows it, and that
/// Enter on a row a client runs toggles it as the native CONFIRM does.
TEST_CASE(
    "the distractions manager publishes its distractions and toggles the one a client runs",
    "[rule_editor_screens][engine_client_component]") {
    clear_all_state();
    auto gui = distraction_manager::distraction_manager_gui{};
    for (auto i = 0; i < static_cast<int>(distraction_type::num_distraction_type); ++i) {
        gui.distractions.emplace(static_cast<distraction_type>(i), false);
    }
    const auto guard = screen_guard{};
    auto stage = 0;
    open_stack(
        [&] { gui.show(); },
        [&](const snapshot_t&, const ec::screen_view& screen) {
            switch (stage++) {
                case 0:
                    CHECK(screen.kind == "distraction_manager");
                    CHECK(row_ids(screen, "distractions:rows").front() == "distraction:Noise");
                    CHECK(screen.focus_row == "distraction:Noise");
                    CHECK(row_named(screen, "distractions:rows", "distraction:Pain").toggled
                          == std::optional{true});
                    return invoke_event(screen, "distractions:select", {.row = "distraction:Pain"});
                case 1:
                    CHECK(screen.focus_row == "distraction:Pain");
                    CHECK(body_of<ec::text_body>(screen, "distractions:description").markup
                          == "Interrupts you if you feel pain.");
                    REQUIRE(offers(screen, "bn:activate:distractions:select"));
                    return invoke_event(
                        screen, "bn:activate:distractions:select", {.row = "distraction:Pain"});
                case 2: {
                    const auto& pain = row_named(screen, "distractions:rows", "distraction:Pain");
                    CHECK(pain.toggled == std::optional{false});
                    CHECK(column_value(pain, "status") == "Disabled");
                    return run_action("QUIT");
                }
                default:
                    FAIL_CHECK("the manager reads input after it closed");
                    return run_action("QUIT");
            }
        });
    CHECK(stage == 3);
    auto pain = distraction_type::pain;
    CHECK(gui.is_ignored(pain));
}

/// The color manager used to publish only its drawn terminal. This opens the real manager and
/// checks that each color lists its normal and inverted custom colors, that a client's select moves
/// the cursor with the editor following it, that the editor sets a custom color and its default
/// choice removes it, and that declining to save on quit is asked once a change was made.
TEST_CASE(
    "the color manager publishes its colors and sets the custom color a client picks",
    "[rule_editor_screens][engine_client_component]") {
    clear_all_state();
    const auto guard = screen_guard{};
    auto stage = 0;
    open_stack(
        [] { get_all_colors().show_gui(); },
        [&](const snapshot_t&, const ec::screen_view& screen) {
            switch (stage++) {
                case 0: {
                    CHECK(screen.kind == "colors");
                    CHECK(std::ranges::contains(
                        body_of<ec::panel_body>(screen, "colors:panel").stats, "column",
                        &ec::panel_stat::key));
                    const auto ids = row_ids(screen, "colors:rows");
                    REQUIRE(std::ranges::contains(ids, "color:c_red"));
                    CHECK(screen.focus_row == ids.front());
                    return invoke_event(screen, "colors:select", {.row = "color:c_red"});
                }
                case 1:
                    CHECK(screen.focus_row == "color:c_red");
                    CHECK(field_value(screen, "colors:editor", "normal") == "default");
                    return invoke_event(screen, "colors:set", {.row = "normal", .text = "c_green"});
                case 2:
                    CHECK(column_value(row_named(screen, "colors:rows", "color:c_red"), "normal")
                          == "c_green");
                    CHECK(field_value(screen, "colors:editor", "normal") == "c_green");
                    return invoke_event(screen, "colors:set", {.row = "normal", .text = "default"});
                case 3:
                    CHECK(column_value(row_named(screen, "colors:rows", "color:c_red"), "normal")
                          == "default");
                    return run_action("QUIT");
                case 4:
                    // The changes are not kept.
                    return invoke_event(screen, "NO");
                default:
                    FAIL_CHECK("the manager reads input after it closed");
                    return run_action("QUIT");
            }
        });
    CHECK(stage == 5);
}

/// Open each Settings screen and use only advertised invokes. A search must keep the
/// original row ids, wrap arrows within the matches and stay editable without matches.
TEST_CASE(
    "Settings lists support search and navigation without a canvas",
    "[engine_client_component][settings_screens]") {
    clear_all_state();
    const auto guard = screen_guard{};
    const auto check = [](const std::function<auto()->void>& open, const std::string& list_id) {
        auto stage = 0;
        auto ids = std::vector<std::string>{};
        auto target = ec::row{};
        auto matches = std::vector<std::string>{};
        open_stack(open, [&](const snapshot_t&, const ec::screen_view& screen) {
            REQUIRE(screen.root);
            CHECK_FALSE(has_canvas(*screen.root));
            CHECK(screen.role == "screen");
            const auto& list = body_of<ec::list_body>(screen, list_id);
            REQUIRE(list.filterable);
            const auto& actions = part(screen, list_id).affordances;
            const auto search = std::ranges::find_if(screen.affordances, [&](const auto& entry) {
                return std::ranges::contains(actions, entry.id) && entry.args.text
                    && !entry.args.row;
            });
            REQUIRE(search != screen.affordances.end());
            switch (stage++) {
                case 0:
                    ids = row_ids(screen, list_id);
                    REQUIRE(list.rows.size() >= 2);
                    target = list.rows[1];
                    return invoke_event(screen, search->id, {.text = target.label});
                case 1:
                    CHECK(list.filter == target.label);
                    matches = row_ids(screen, list_id);
                    REQUIRE(std::ranges::contains(matches, target.id));
                    CHECK(matches.size() < ids.size());
                    CHECK(screen.focus_row == matches.front());
                    return invoke_event(screen, "UP");
                case 2:
                    CHECK(screen.focus_row == matches.back());
                    return invoke_event(screen, "DOWN");
                case 3:
                    CHECK(screen.focus_row == matches.front());
                    return invoke_event(screen, search->id, {.text = "zzzz no such setting"});
                case 4:
                    CHECK(list.rows.empty());
                    CHECK(screen.focus_row.empty());
                    CHECK_FALSE(has_part(screen, list_id.substr(0, list_id.find(':')) + ":editor"));
                    return invoke_event(screen, search->id, {.text = ""});
                default:
                    REQUIRE(stage == 6);
                    CHECK(row_ids(screen, list_id) == ids);
                    return invoke_event(screen, "QUIT");
            }
        });
        CHECK(stage == 6);
    };

    SECTION("Options") {
        check([] { get_options().show(false); }, "options:items");
    }
    SECTION("Keybindings") {
        check([] { get_default_mode_input_context().display_menu(); }, "keybindings:actions");
    }
    SECTION("Autopickup") {
        auto rules = auto_pickup::rule_list{};
        rules.emplace_back("apple", true, false);
        rules.emplace_back("rock", false, true);
        rules.emplace_back("large rock", true, true);
        auto ui = auto_pickup::user_interface{};
        ui.tabs.emplace_back("[<Global>]", rules);
        ui.is_autopickup = true;
        check([&] { ui.show(); }, "auto_pickup:rules");
    }
    SECTION("Safemode") {
        auto manager = safemode{};
        auto data = std::istringstream{R"([
            {"rule":"wolf","active":true,"whitelist":false,"attitude":0,"proximity":1},
            {"rule":"zombie","active":true,"whitelist":false,"attitude":0,"proximity":2}
        ])"};
        auto input = JsonIn{data};
        manager.deserialize(input);
        check([&] { manager.show(); }, "safemode:rules");
    }
    SECTION("Distractions") {
        auto gui = distraction_manager::distraction_manager_gui{};
        gui.load();
        check([&] { gui.show(); }, "distractions:rows");
    }
    SECTION("Colors") {
        check([] { get_all_colors().show_gui(); }, "colors:rows");
    }
}
