#include "avatar.h"
#include "calendar.h"
#include "catalua.h"
#include "catch/catch.hpp"
#include "client_screen_support.h"
#include "computer.h"
#include "computer_session.h"
#include "engine_client/engine_client_component.h"
#include "engine_client/engine_client_panels.h"
#include "event/kill_tracker.h"
#include "event/records.h"
#include "game.h"
#include "game/mission.h"
#include "game_client/technique_reference.h"
#include "help.h"
#include "item.h"
#include "map_helpers.h"
#include "martialarts.h"
#include "morale_types.h"
#include "overmap_helpers.h"
#include "player_helpers.h"
#include "state_helpers.h"
#include "ui.h"

#include <algorithm>
#include <nlohmann/json.hpp>
#include <optional>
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
auto selected_tab(const ec::screen_view& screen, const std::string& id) -> std::string {
    const auto& tabs = body_of<ec::tabs_body>(screen, id).tabs;
    const auto found = std::ranges::find(tabs, true, &ec::tab_entry::selected);
    REQUIRE(found != tabs.end());
    return found->id;
}
auto offers(const ec::screen_view& screen, const std::string& id) -> bool {
    return std::ranges::contains(screen.affordances, id, &ec::affordance::id);
}
auto fresh_avatar() -> avatar& {
    clear_all_state();
    clear_map();
    auto& you = get_avatar();
    clear_character(you, false);
    return you;
}

} // namespace

/// The help menu lists its topics as rows, and a client reads one by its row as the native
/// hotkey does: the topic opens in the text reader, which closes back to the menu.
TEST_CASE(
    "the help menu publishes its topics and opens one a client invokes",
    "[text_screens][engine_client_component]") {
    get_help().load();
    const auto guard = screen_guard{};
    auto stage = 0;
    open_stack(
        [] { get_help().display_help(); },
        [&](const snapshot_t&, const ec::screen_view& screen) {
            switch (stage++) {
                case 0: {
                    CHECK(screen.kind == "help");
                    const auto ids = row_ids(screen, "help:topics");
                    REQUIRE_FALSE(ids.empty());
                    // A topic is named by its order in the help data, not by its words.
                    CHECK(ids.front() == "topic:0");
                    CHECK_FALSE(
                        body_of<ec::list_body>(screen, "help:topics").rows[0].hotkey.empty());
                    return invoke_event(screen, "help:topic", {.row = "topic:0"});
                }
                case 1:
                    CHECK(screen.kind == "scrollable_text");
                    return run_action("QUIT");
                case 2:
                    CHECK(screen.kind == "help");
                    return run_action("QUIT");
                default:
                    FAIL("the help menu outlived its quit");
                    return run_action("QUIT");
            }
        });
    CHECK(stage == 3);
}

/// A client's topics name only the small letter of their hotkey, and BN takes both.
TEST_CASE(
    "the help menu opens a topic by the capital of its hotkey",
    "[text_screens][engine_client_component]") {
    get_help().load();
    const auto guard = screen_guard{};
    auto stage = 0;
    open_stack(
        [] { get_help().display_help(); },
        [&](const snapshot_t&, const ec::screen_view& screen) {
            switch (stage++) {
                case 0:
                    CHECK(screen.kind == "help");
                    return invoke_event(screen, "bn:key", {.text = "B"});
                case 1:
                    CHECK(screen.kind == "scrollable_text");
                    return run_action("QUIT");
                default:
                    CHECK(screen.kind == "help");
                    return run_action("QUIT");
            }
        });
    CHECK(stage == 3);
}

/// A client runs the action bound to a key before it looks for a row or types the key, and h, q and
/// 2 are a step, QUIT and a step. BN reads them as topics first.
TEST_CASE(
    "the help menu offers no action with the key of a topic",
    "[text_screens][engine_client_component]") {
    get_help().load();
    const auto guard = screen_guard{};
    const auto key = GENERATE(as<std::string>{}, "h", "H", "q", "Q", "2");
    CAPTURE(key);
    // The key of a topic that also quits shows the topic and stays in the help, as in BN.
    auto stage = 0;
    open_stack(
        [] { get_help().display_help(); },
        [&](const snapshot_t&, const ec::screen_view& screen) {
            switch (stage++) {
                case 0: {
                    CHECK(screen.kind == "help");
                    for (const auto& offered : screen.affordances) {
                        CAPTURE(offered.id);
                        CHECK_FALSE(std::ranges::contains(offered.keys, key));
                    }
                    return invoke_event(screen, "bn:key", {.text = key});
                }
                case 1:
                    CHECK(screen.kind == "scrollable_text");
                    return run_action("QUIT");
                default:
                    CHECK(screen.kind == "help");
                    return run_action("QUIT");
            }
        });
    CHECK(stage == 3);
}

/// The help loop reads topic keys and QUIT. An action it ignores is not offered, so a client's
/// own list focus takes the arrows and Return.
TEST_CASE(
    "the help menu offers only what its loop answers",
    "[text_screens][engine_client_component]") {
    get_help().load();
    const auto guard = screen_guard{};
    auto stage = 0;
    auto read = std::string{};
    open_stack(
        [] { get_help().display_help(); },
        [&](const snapshot_t&, const ec::screen_view& screen) {
            switch (stage++) {
                case 0: {
                    CHECK(screen.kind == "help");
                    for (const auto& offered : screen.affordances) {
                        CHECK_FALSE(std::ranges::contains(
                            std::vector<std::string>{"UP", "DOWN", "LEFT", "RIGHT", "CONFIRM"},
                            offered.id));
                    }
                    const auto& rows = body_of<ec::list_body>(screen, "help:topics").rows;
                    REQUIRE(rows.size() > 2);
                    // A marked row, so Return reads a topic at once.
                    CHECK(screen.focus_row == rows[0].id);
                    read = rows[2].id;
                    return invoke_event(screen, "help:topic", {.row = read});
                }
                case 1:
                    CHECK(screen.kind == "scrollable_text");
                    return run_action("QUIT");
                default:
                    CHECK(screen.kind == "help");
                    CHECK(screen.focus_row == read);
                    return run_action("QUIT");
            }
        });
    CHECK(stage == 3);
}

/// The extended description shows its three targets as tabs over the text of the selected one;
/// a client picks a tab, which runs that target's action.
TEST_CASE(
    "the extended description publishes its targets as tabs over the description",
    "[text_screens][engine_client_component]") {
    auto& you = fresh_avatar();
    const auto guard = screen_guard{};
    const auto at = you.bub_pos() + tripoint_east;
    auto stage = 0;
    open_stack(
        [&] { g->extended_description(at); },
        [&](const snapshot_t&, const ec::screen_view& screen) {
            switch (stage++) {
                case 0: {
                    CHECK(screen.kind == "extended_description");
                    const auto& tabs = body_of<ec::tabs_body>(screen, "description:tabs").tabs;
                    CHECK((tabs | std::views::transform(&ec::tab_entry::id)
                           | std::ranges::to<std::vector>())
                          == std::vector<std::string>{"CREATURE", "FURNITURE", "TERRAIN"});
                    // An empty square with no furniture describes its terrain first.
                    CHECK(selected_tab(screen, "description:tabs") == "TERRAIN");
                    return invoke_event(screen, "description:target", {.row = "FURNITURE"});
                }
                case 1:
                    CHECK(selected_tab(screen, "description:tabs") == "FURNITURE");
                    CHECK(body_of<ec::text_body>(screen, "description:text")
                              .markup.find("You do not see any furniture here.")
                          != std::string::npos);
                    return run_action("QUIT");
                default:
                    FAIL("the description outlived its quit");
                    return run_action("QUIT");
            }
        });
    CHECK(stage == 2);
}

/// The mission list shows its tabs, the missions of the selected one and the facts of the
/// selected mission; Enter on an active mission a client invokes makes it the active one and
/// closes the list, as the native CONFIRM does.
TEST_CASE(
    "the mission list publishes its tabs and missions and activates the one a client runs",
    "[text_screens][engine_client_component]") {
    auto& you = fresh_avatar();
    const auto world = overmap_helpers::fixed_world{};
    overmap_helpers::lay_mission(world.center + point(5, 0));
    const auto missions = you.get_active_missions();
    REQUIRE(missions.size() == 1);
    const auto mission_id = "mission:" + std::to_string(missions.front()->get_id());
    const auto guard = screen_guard{};
    auto stage = 0;
    open_stack(
        [] { g->list_missions(); },
        [&](const snapshot_t&, const ec::screen_view& screen) {
            switch (stage++) {
                case 0:
                    CHECK(screen.kind == "missions");
                    CHECK(selected_tab(screen, "missions:tabs") == "active");
                    CHECK(row_ids(screen, "missions:rows") == std::vector{mission_id});
                    CHECK(screen.focus_row == mission_id);
                    CHECK(body_of<ec::text_body>(screen, "missions:detail")
                              .markup.starts_with(missions.front()->name()));
                    return invoke_event(screen, "missions:tab", {.row = "failed"});
                case 1:
                    CHECK(selected_tab(screen, "missions:tabs") == "failed");
                    CHECK(row_ids(screen, "missions:rows").empty());
                    CHECK(body_of<ec::list_body>(screen, "missions:rows").empty
                          == "You haven't failed any missions!");
                    return invoke_event(screen, "missions:tab", {.row = "active"});
                case 2:
                    REQUIRE(offers(screen, "bn:activate:missions:pick"));
                    return invoke_event(screen, "bn:activate:missions:pick", {.row = mission_id});
                default:
                    FAIL("the mission list outlived its confirm");
                    return run_action("QUIT");
            }
        });
    CHECK(stage == 3);
    CHECK(you.get_active_mission() == missions.front());
    you.reset_all_missions();
}

/// The scores screen shows its three tabs over the text of the selected one, and the kill list
/// its text alone; a client shows another tab by its id.
TEST_CASE(
    "the scores screen publishes its tabs and text and the kill list its text",
    "[text_screens][engine_client_component]") {
    fresh_avatar();
    records::clear();
    const auto guard = screen_guard{};
    auto stage = 0;
    const auto scores = ec::panel_view({.panel = "scores", .row = "kills"});
    REQUIRE(scores.has_value());
    CHECK(selected_tab(*scores, "scores:tabs") == "kills");
    CHECK(scores->screen_id == "panel:scores");
    const auto mood = ec::panel_view({.panel = "morale"});
    REQUIRE(mood.has_value());
    CHECK(mood->screen_id == "panel:morale");
    open_stack([&] { records::show_scores(); },
               [&](const snapshot_t&, const ec::screen_view& screen) {
                   switch (stage++) {
                       case 0:
                           CHECK(screen.kind == "scores");
                           CHECK(selected_tab(screen, "scores:tabs") == "achievements");
                           CHECK(body_of<ec::text_body>(screen, "scores:text")
                                     .markup.find("only achievements that existed")
                                 != std::string::npos);
                           return invoke_event(screen, "scores:tab", {.row = "kills"});
                       case 1:
                           CHECK(selected_tab(screen, "scores:tabs") == "kills");
                           CHECK(body_of<ec::text_body>(screen, "scores:text").markup
                                 == g->get_kill_tracker().get_kills_text());
                           return run_action("QUIT");
                       default:
                           FAIL("the scores outlived their quit");
                           return run_action("QUIT");
                   }
               });
    CHECK(stage == 2);
}

/// The morale screen lists its sources under the positive and negative totals they make up, and
/// its summary lines as stats.
TEST_CASE(
    "the morale screen publishes its sources under their totals and its summary",
    "[text_screens][engine_client_component]") {
    auto& you = fresh_avatar();
    you.add_morale(MORALE_FOOD_GOOD, 20, 20);
    you.add_morale(MORALE_WET, -10, -10);
    const auto view = ec::panel_view({.panel = "morale"});
    REQUIRE(view.has_value());
    const auto& screen = *view;
    CHECK(screen.kind == "morale");
    const auto& rows = body_of<ec::list_body>(screen, "morale:sources").rows;
    CHECK((rows | std::views::transform(&ec::row::id) | std::ranges::to<std::vector>())
          == std::vector<std::string>{"group:1", "group:1:1", "group:2", "group:2:1"});
    CHECK(rows[0].header);
    CHECK(rows[0].label == "Total positive morale");
    CHECK(rows[1].parent_id == std::optional<std::string>{"group:1"});
    CHECK(rows[2].label == "Total negative morale");
    const auto& stats = body_of<ec::panel_body>(screen, "morale").stats;
    CHECK(std::ranges::contains(stats, "Total morale:", &ec::panel_stat::label));
}

TEST_CASE("diary panel steps do not take over map input", "[text_screens][mcp]") {
    fresh_avatar();
    records::clear();
    CHECK_FALSE(
        ec::decode_panel_request(R"({"epoch":"e","screen_id":"s","action":"EDITED","done":true})"));
    CHECK_FALSE(ec::decode_panel_request(R"({"epoch":"e","screen_id":"s","action":"diary:page"})"));
    auto screen = std::string{};
    const auto send = [&](ec::panel_request request) {
        request.screen_id = screen;
        const auto wire = ec::diary_panel(request);
        REQUIRE(wire.has_value());
        const auto answer = nlohmann::json::parse(*wire);
        screen = answer.at("screen_id");
        CHECK(answer.at("kind") == "diary");
        return answer;
    };
    send({});
    const auto stale = screen;
    send({.action = "NEW_PAGE"});
    CHECK_FALSE(ec::diary_panel({.screen_id = stale, .action = "NEW_PAGE"}));
    const auto ask = send({.action = "CONFIRM"});
    REQUIRE(ask.at("ask").contains("edit"));
    CHECK(ec::panel_view({.panel = "scores"}).has_value());
    CHECK(ec::panel_view({.panel = "morale"}).has_value());
    CHECK_FALSE(send({.action = "QUIT"}).contains("ask"));
    send({.action = "CONFIRM"});
    send({.action = "EDITED", .text = "First", .done = true});
    CHECK(send({.action = "CONFIRM"}).at("ask").at("edit") == "First");
    send({});
    CHECK_FALSE(
        ec::diary_panel({.screen_id = stale, .action = "EDITED", .text = "Late", .done = true}));
}

/// The diary lists its pages, named by the turn they were written, beside the changes and text
/// of the open page. Select a page by its row, edit it and read back the submitted text.
TEST_CASE(
    "the diary publishes its pages and opens the one a client selects",
    "[text_screens][engine_client_component]") {
    fresh_avatar();
    records::clear();
    const auto turn = std::to_string(to_turn<int>(calendar::turn));
    // Two pages of one turn are told apart by how many of that turn precede them.
    const auto first = "page:" + turn;
    const auto second = "page:" + turn + "#1";
    const auto guard = screen_guard{};
    auto stage = 0;
    open_stack(
        [&] { records::show_diary(); },
        [&](const snapshot_t&, const ec::screen_view& screen) {
            switch (stage++) {
                case 0:
                    CHECK(screen.kind == "diary");
                    CHECK(row_ids(screen, "diary:pages").empty());
                    return run_action("NEW_PAGE");
                case 1:
                    return run_action("NEW_PAGE");
                case 2:
                    CHECK(row_ids(screen, "diary:pages") == std::vector{first, second});
                    // A new page opens, as natively.
                    CHECK(screen.focus_row == second);
                    return invoke_event(screen, "diary:page", {.row = first});
                case 3:
                    CHECK(screen.focus_row == first);
                    return run_action("CONFIRM");
                case 4: {
                    const auto& form = body_of<ec::form_body>(screen, "editor");
                    REQUIRE(form.fields.size() == 1);
                    CHECK(form.fields.front().multiline);
                    return invoke_event(screen, "editor:fill", {.text = "Day 1\nRain"});
                }
                case 5: {
                    const auto& form = body_of<ec::form_body>(screen, "editor");
                    CHECK(form.fields.front().value == "Day 1\nRain");
                    return invoke_event(screen, form.submit, {.text = "Day 1\nSun"});
                }
                case 6:
                    CHECK(body_of<ec::text_body>(screen, "diary:text").markup == "Day 1\nSun");
                    return run_action("QUIT");
                default:
                    FAIL("the diary outlived its quit");
                    return run_action("QUIT");
            }
        });
    CHECK(stage == 7);
}

/// The blood test lists each effect it finds, named by the effect's id, or says it found none.
TEST_CASE(
    "the blood test publishes the effects it finds", "[text_screens][engine_client_component]") {
    auto& you = fresh_avatar();
    const auto guard = screen_guard{};
    auto stage = 0;
    open_stack(
        [&] { you.conduct_blood_analysis(); },
        [&](const snapshot_t&, const ec::screen_view& screen) {
            if (stage++ == 0) {
                CHECK(screen.kind == "blood_test");
                CHECK(row_ids(screen, "blood_test:effects").empty());
                CHECK(body_of<ec::list_body>(screen, "blood_test:effects").empty == "No effects.");
            }
            return run_action("QUIT");
        });
    CHECK(stage == 1);
    you.add_effect(efftype_id("stung"), 1_minutes);
    stage = 0;
    open_stack([&] { you.conduct_blood_analysis(); },
               [&](const snapshot_t&, const ec::screen_view& screen) {
                   if (stage++ == 0) {
                       const auto& rows = body_of<ec::list_body>(screen, "blood_test:effects").rows;
                       REQUIRE(rows.size() == 1);
                       CHECK(rows[0].id == "effect:stung");
                       CHECK(rows[0].label == "Stung");
                       CHECK(rows[0].color == string_from_color(c_red));
                   }
                   return run_action("CONFIRM");
               });
    CHECK(stage == 1);
}

/// How many of the open screens show a computer's terminal.
auto terminals() -> int {
    const auto state = ec::capture_boundary({.epoch = "epoch:test",
                                             .ready = {.phase = "waiting_for_input",
                                                       .accepts_interaction_commands = true,
                                                       .accepts_registered_actions = true}});
    REQUIRE(state.has_value());
    return static_cast<int>(std::ranges::count_if(ec::interaction_stack(*state), [](const auto& open) {
        return open.root && ec::find_component(*open.root, "computer:terminal") != nullptr;
    }));
}

/// A computer's yes or no question shows the terminal's lines, which end with the question,
/// and offers the registered answers.
TEST_CASE(
    "a computer's question publishes the terminal and its answers",
    "[text_screens][engine_client_component]") {
    fresh_avatar();
    auto terminal = computer("Test Terminal", 3);
    const auto guard = screen_guard{};
    // Each leads to a wait for a key, whether or not the hack succeeds.
    const auto answer = GENERATE(as<std::string>{}, "NO", "YES");
    CAPTURE(answer);
    auto stage = 0;
    open_stack([&] { computer_session(terminal).use(); },
               [&](const snapshot_t&, const ec::screen_view& screen) {
                   if (stage++ == 0) {
                       CHECK(screen.kind == "computer_query");
                       CHECK(screen.title == "Test Terminal");
                       const auto& text = body_of<ec::text_body>(screen, "computer:terminal");
                       CHECK(text.role == "terminal_output");
                       CHECK(text.markup.find("Bypass security?") != std::string::npos);
                       CHECK(offers(screen, "YES"));
                       CHECK(offers(screen, "NO"));
                       // One window shows the terminal, not the question and a copy below it.
                       CHECK(terminals() == 1);
                       return run_action(answer);
                   }
                   // The terminal is back once the question is answered.
                   CHECK(terminals() == 1);
                   return input_event(' ', input_event_t::keyboard);
               });
    CHECK(stage == 2);
}

/// The lines a computer waits on a key with, such as its notes and logs, reach a client too.
TEST_CASE(
    "a computer's wait for a key publishes the terminal",
    "[text_screens][engine_client_component]") {
    fresh_avatar();
    auto terminal = computer("Test Terminal", 0);
    const auto guard = screen_guard{};
    auto stage = 0;
    open_stack([&] { computer_session(terminal).use(); },
               [&](const snapshot_t&, const ec::screen_view& screen) {
                   if (stage++ == 0) {
                       CHECK(screen.kind == "any_key");
                       // A client draws the screens below the wait too.
                       const auto state = ec::capture_boundary(
                           {.epoch = "epoch:test",
                            .ready = {.phase = "waiting_for_input",
                                      .accepts_interaction_commands = true,
                                      .accepts_registered_actions = true}});
                       REQUIRE(state.has_value());
                       const auto stack = ec::interaction_stack(*state);
                       const auto below = std::ranges::find(stack, "computer",
                                                            &ec::screen_view::kind);
                       REQUIRE(below != stack.end());
                       CHECK(below->title == "Test Terminal");
                       const auto& text = body_of<ec::text_body>(*below, "computer:terminal");
                       CHECK(text.markup.find("Login successful") != std::string::npos);
                       return input_event(' ', input_event_t::keyboard);
                   }
                   return run_action("QUIT");
               });
    CHECK(stage >= 1);
}

/// Cancel a multiline console edit. The console must show the draft again without executing it.
TEST_CASE("the Lua console keeps a canceled draft", "[text_screens][engine_client_component]") {
    const auto guard = screen_guard{};
    auto stage = 0;
    open_stack(
        [] { cata::show_lua_console(); },
        [&](const snapshot_t&, const ec::screen_view& screen) {
            switch (stage++) {
                case 0:
                    CHECK(screen.kind == "lua_console");
                    CHECK(body_of<ec::text_body>(screen, "lua:log").role == "terminal_output");
                    return run_action("EDIT");
                case 1:
                    return invoke_event(screen, "editor:fill", {.text = "-- draft"});
                case 2:
                    return invoke_event(screen, "editor:cancel");
                case 3:
                    CHECK(body_of<ec::text_body>(screen, "lua:prompt").markup == "-- draft");
                    return run_action("QUIT");
                default:
                    FAIL("unexpected console input");
            }
            return input_event{};
        });
    CHECK(stage == 4);
}

/// Check the readers at their real input boundary. The client gets the entire text before
/// the terminal folds it or scrolls it out of view.
TEST_CASE("detail windows publish text components", "[text_screens][engine_client_component]") {
    auto& you = fresh_avatar();
    const auto guard = screen_guard{};
    const auto message = std::string{"<color_green>Example</color>"};
    SECTION("item info") {
        auto data = item_info_data(message, "", {}, {});
        open_stack(
            [&] { draw_item_info(catacurses::stdscr, data); },
            [&](const snapshot_t&, const ec::screen_view& screen) {
                CHECK(body_of<ec::text_body>(screen, "item_info:text").markup.starts_with(message));
                return run_action("QUIT");
            });
    }
    SECTION("technique reference") {
        open_stack([&] { show_technique_reference_popup(message); },
                   [&](const snapshot_t&, const ec::screen_view& screen) {
                       CHECK(body_of<ec::text_body>(screen, "text:message").markup == message);
                       return invoke_event(screen, "bn:cancel");
                   });
    }
    SECTION("style description") {
        const auto styles = std::vector{matype_id("test_style_ma1")};
        const auto callback = make_style_callback(0, styles);
        auto ctxt = input_context("MELEE_STYLE_PICKER");
        ctxt.register_action("SHOW_DESCRIPTION");
        const auto& keys = inp_mngr.get_input_for_action("SHOW_DESCRIPTION", ctxt.get_category());
        REQUIRE_FALSE(keys.empty());
        open_stack(
            [&] { REQUIRE(callback->key(ctxt, keys.front(), 0, nullptr)); },
            [&](const snapshot_t&, const ec::screen_view& screen) {
                CHECK(screen.title == styles.front()->name.translated());
                CHECK_FALSE(body_of<ec::text_body>(screen, "style:description").markup.empty());
                return run_action("QUIT");
            });
    }
    SECTION("NPC positions") {
        open_stack([] { g->disp_NPCs(); },
                   [&](const snapshot_t&, const ec::screen_view& screen) {
                       CHECK(body_of<ec::text_body>(screen, "npcs:positions")
                                 .markup.contains(you.abs_omt_pos().to_string()));
                       return run_action("QUIT");
                   });
    }
}
