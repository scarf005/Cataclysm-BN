#include "action.h"
#include "avatar.h"
#include "catch/catch.hpp"
#include "client_screen_support.h"
#include "clzones.h"
#include "engine_client/engine_client_component.h"
#include "engine_client/screen_lookup.h"
#include "event/achievement.h"
#include "event/kill_tracker.h"
#include "event/stats_tracker.h"
#include "faction.h"
#include "game.h"
#include "map/map.h"
#include "map_helpers.h"
#include "npc.h"
#include "panels.h"
#include "player_helpers.h"
#include "scores_ui.h"
#include "state_helpers.h"
#include "utils/path_info.h"

#include <filesystem>
#include <optional>
#include <string>

namespace {

using namespace client_screen_test;

/// The native yes/no prompt some of these screens ask on leaving, answered with `answer`.
auto prompt_answer(const snapshot_t& snapshot, const std::string& answer)
    -> std::optional<input_event> {
    if (snapshot.context != "YESNO") { return std::nullopt; }
    const auto choice =
        std::ranges::find(snapshot.choices, answer, &game_client::interaction_choice::action_id);
    REQUIRE(choice != snapshot.choices.end());
    return choose(snapshot, choice->id);
}

/// The target the look screen on top shows, as a client reads it.
auto look_target() -> nlohmann::json { return top_json()["root"]["child"]["target"]; }

} // namespace

TEST_CASE(
    "adding a zone names the selection step of its area in the look target",
    "[client][interaction][mcp][screens]") {
    clear_all_state();
    clear_map();
    auto& you = get_avatar();
    clear_character(you, false);
    zone_manager::reset_manager();
    const auto guard = screen_guard{};
    auto stage = 0;
    open_stack(
        [] { g->zones_manager(); },
        [&](const auto& snapshot, const auto& top) {
            if (const auto answer = prompt_answer(snapshot, "NO")) { return *answer; }
            switch (stage++) {
                case 0:
                    CHECK(top.kind == "zones");
                    return event_of({.action = "ADD_ZONE"});
                case 1:
                    return choose(snapshot, snapshot.choices.at(0).id);
                case 2:
                    REQUIRE(snapshot.field.has_value());
                    return operate(
                        snapshot,
                        {.operation = game_client::interaction_operation::fill,
                         .target = snapshot.field->id,
                         .value = "new zone"});
                case 3:
                    CHECK(look_target()["status"] == "zone_first");
                    CHECK(look_target()["status_text"] == "Select first point.");
                    return event_of({.action = "CONFIRM"});
                case 4:
                    CHECK(look_target()["status"] == "zone_second");
                    CHECK(look_target()["status_text"] == "Select second point.");
                    return event_of({.action = "CONFIRM"});
                case 5: {
                    CHECK(top.kind == "zones");
                    REQUIRE(top.root);
                    const auto* const rows = engine_client::find_component(*top.root, "zones:rows");
                    REQUIRE(rows != nullptr);
                    const auto& list = std::get<engine_client::list_body>(rows->body);
                    REQUIRE(list.rows.size() == 1);
                    CHECK(list.rows.front().label == "new zone");
                    return event_of({.action = "QUIT"});
                }
                default:
                    FAIL("unexpected extra screen " << snapshot.context);
            }
            return input_event{};
        });
    CHECK(stage == 6);
    zone_manager::reset_manager();
}

/// Open the real sidebar manager in its own config directory. Invoke rows on both sides,
/// including a move across a native cursor step, then check that exit saves the layout.
TEST_CASE(
    "sidebar options expose panel toggles, moves and layout selection without a canvas",
    "[sidebar_options][engine_client_component]") {
    namespace ec = engine_client;
    namespace fs = std::filesystem;
    clear_all_state();
    const auto guard = screen_guard{};
    const auto config = PATH_INFO::config_dir();
    const auto options = PATH_INFO::options();
    const auto autopickup = PATH_INFO::autopickup();
    const auto dir = PATH_INFO::user_dir() + "sidebar_options_test/";
    REQUIRE(fs::create_directory(dir));
    const auto restore = on_out_of_scope([&] {
        PATH_INFO::set_config_dir(config);
        PATH_INFO::set_options(options);
        PATH_INFO::set_autopickup(autopickup);
        auto error = std::error_code{};
        fs::remove_all(dir, error);
    });
    PATH_INFO::set_config_dir(dir);
    auto manager = panel_manager{};
    auto stage = 0;
    open_stack(
        [&] { manager.show_adm(); },
        [&](const auto&, const ec::screen_view& screen) {
            CHECK(screen.kind == "sidebar_options");
            REQUIRE(screen.root);
            REQUIRE(std::holds_alternative<ec::split_body>(screen.root->body));
            REQUIRE(screen.root->children.size() == 2);
            CHECK(screen.root->children.front().id == "sidebar:panels");
            const auto* panels = ec::body_in<ec::list_body>(screen, "sidebar:panels");
            const auto* layouts = ec::body_in<ec::list_body>(screen, "sidebar:layouts");
            REQUIRE(panels);
            REQUIRE(layouts);
            REQUIRE(panels->rows.size() >= 2);
            const auto binds = [&](const std::string& id, const std::string& key) {
                const auto it = std::ranges::find(screen.affordances, id, &ec::affordance::id);
                REQUIRE(it != screen.affordances.end());
                return std::ranges::contains(it->keys, key);
            };
            switch (stage++) {
                case 0: {
                    CHECK(binds("sidebar:toggle", "TAB"));
                    CHECK(binds("sidebar:move", "s"));
                    CHECK(binds("sidebar:move", "RETURN"));
                    CHECK(binds("sidebar:exit", "ESC"));
                    CHECK(panels->activate == "sidebar:toggle");
                    CHECK(layouts->activate == "sidebar:select_layout");
                    CHECK(ec::row_ids(screen.root->children.back())
                          == std::vector<
                              std::string>{"classic", "compact", "labels", "labels-narrow"});
                    CHECK(panels->rows[1].toggled == true);
                    return invoke_event(screen, panels->activate, {.row = panels->rows[1].id});
                }
                case 1:
                    CHECK(panels->rows[1].toggled == false);
                    CHECK(panels->rows[1].selectable);
                    CHECK(screen.focus_row == panels->rows[1].id);
                    return invoke_event(screen, "sidebar:move", {.row = panels->rows[1].id});
                case 2:
                    CHECK(panels->activate == "sidebar:move");
                    return run_action("UP");
                case 3:
                    CHECK(panels->rows.front().id == "panel:Limbs");
                    CHECK(screen.focus_row == panels->rows.front().id);
                    return invoke_event(screen, panels->activate, {.row = screen.focus_row});
                case 4:
                    CHECK(manager.get_current_layout().front().get_name() == "Limbs");
                    CHECK_FALSE(manager.get_current_layout().front().toggle);
                    return invoke_event(screen, layouts->activate, {.row = "compact"});
                case 5:
                    CHECK(manager.get_current_layout_id() == "compact");
                    CHECK(screen.focus_component == "sidebar:layouts");
                    CHECK(screen.focus_row == "compact");
                    CHECK(layouts->rows[1].selected);
                    CHECK(binds("sidebar:select_layout", "RETURN"));
                    CHECK(panels->rows.front().toggled == true);
                    return invoke_event(screen, "sidebar:exit");
                default:
                    FAIL("unexpected sidebar input");
            }
            return input_event{};
        });
    CHECK(stage == 6);
    CHECK_FALSE(g->show_panel_adm);
    CHECK(fs::exists(PATH_INFO::panel_options()));
}
