#include "catch/catch.hpp"
#include "client_screen_support.h"
#include "color.h"
#include "engine_client/engine_client_component.h"
#include "engine_client/engine_client_state.h"
#include "iuse_software_kitten.h"
#include "iuse_software_lightson.h"
#include "iuse_software_minesweeper.h"
#include "iuse_software_snake.h"
#include "iuse_software_sokoban.h"
#include "translations.h"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <functional>
#include <map>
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
auto grid_of(const ec::screen_view& screen, const std::string& id) -> const ec::grid_body& {
    const auto& component = part(screen, id);
    REQUIRE(std::holds_alternative<ec::grid_body>(component.body));
    return std::get<ec::grid_body>(component.body);
}
auto stat_of(const ec::screen_view& screen, const std::string& panel, const std::string& key)
    -> const ec::panel_stat& {
    const auto& component = part(screen, panel);
    REQUIRE(std::holds_alternative<ec::panel_body>(component.body));
    const auto& stats = std::get<ec::panel_body>(component.body).stats;
    const auto found = std::ranges::find(stats, key, &ec::panel_stat::key);
    INFO(key);
    REQUIRE(found != stats.end());
    return *found;
}
auto offers(const ec::screen_view& screen, const std::string& id) -> bool {
    return std::ranges::contains(screen.affordances, id, &ec::affordance::id);
}
/// The listed cell at `at`; nullptr where the grid lists none.
auto cell_at(const ec::grid_body& grid, const ec::grid_point at) -> const ec::grid_cell* {
    const auto found = std::ranges::find(grid.cells, at, &ec::grid_cell::at);
    return found == grid.cells.end() ? nullptr : &*found;
}
auto cells_labelled(const ec::grid_body& grid, const std::string& label)
    -> std::vector<ec::grid_cell> {
    return grid.cells
         | std::views::filter([&](const ec::grid_cell& cell) { return cell.label == label; })
         | std::ranges::to<std::vector>();
}
auto cells_showing(const ec::grid_body& grid, const std::string& glyph)
    -> std::vector<ec::grid_cell> {
    return grid.cells
         | std::views::filter([&](const ec::grid_cell& cell) { return cell.glyph == glyph; })
         | std::ranges::to<std::vector>();
}

/// A step of the four the games register, and the square it moves to from `from`.
struct step {
    std::string action;
    ec::grid_point offset;
};
constexpr auto steps = std::array{
    step{.action = "UP", .offset = {.x = 0, .y = -1}},
    step{.action = "DOWN", .offset = {.x = 0, .y = 1}},
    step{.action = "LEFT", .offset = {.x = -1, .y = 0}},
    step{.action = "RIGHT", .offset = {.x = 1, .y = 0}},
};
auto moved(const ec::grid_point from, const step& by) -> ec::grid_point {
    return {.x = from.x + by.offset.x, .y = from.y + by.offset.y};
}
auto inside(const ec::grid_body& grid, const ec::grid_point at) -> bool {
    return at.x >= 0 && at.y >= 0 && at.x < grid.cols && at.y < grid.rows;
}

/// The lights of a board by square, lit or not.
auto lights_of(const ec::grid_body& grid) -> std::map<ec::grid_point, bool> {
    auto result = std::map<ec::grid_point, bool>{};
    for (const auto& cell : grid.cells) { result[cell.at] = cell.glyph == "#"; }
    return result;
}
/// The lights after toggling `at`: it and the four beside it.
auto toggled(std::map<ec::grid_point, bool> lights, const ec::grid_point at)
    -> std::map<ec::grid_point, bool> {
    for (auto& [square, lit] : lights) {
        const auto dx = square.x - at.x;
        const auto dy = square.y - at.y;
        if ((dx == 0 && std::abs(dy) <= 1) || (dy == 0 && std::abs(dx) <= 1)) { lit = !lit; }
    }
    return lights;
}

} // namespace

/// Lights On used to publish only its drawn terminal. This plays the real game: it checks that the
/// board is a grid of every light with the cursor on the first, that a client's pick of a light
/// toggles it and its four neighbours and moves the cursor there, as the native toggle does at the
/// cursor, and that QUIT, offered beside the board, ends the game. The light picked is one whose
/// toggle does not win, so that no new level replaces the board.
TEST_CASE(
    "lights on publishes its board and toggles the light a client picks",
    "[minigame_screens][engine_client_component]") {
    const auto guard = screen_guard{};
    auto game = lightson_game{};
    auto before = std::map<ec::grid_point, bool>{};
    auto picked = ec::grid_point{};
    auto stage = 0;
    auto won = -1;
    open_stack(
        [&] { won = game.start_game(); },
        [&](const snapshot_t&, const ec::screen_view& screen) {
            switch (stage++) {
                case 0: {
                    CHECK(screen.kind == "lightson");
                    CHECK(screen.role == "screen");
                    const auto& board = grid_of(screen, "lightson:board");
                    REQUIRE(board.cols >= 4);
                    REQUIRE(board.rows >= 2);
                    CHECK(std::ssize(board.cells) == board.cols * board.rows);
                    CHECK(board.cursor == ec::grid_point{.x = 0, .y = 0});
                    CHECK(screen.focus_row == ec::square_id({.x = 0, .y = 0}));
                    CHECK(std::ranges::all_of(board.cells, [](const ec::grid_cell& cell) {
                        return cell.affordance == "lightson:toggle";
                    }));
                    CHECK(offers(screen, "lightson:toggle"));
                    CHECK(offers(screen, "TOGGLE_SPACE"));
                    CHECK(offers(screen, "RESET"));
                    CHECK(offers(screen, "QUIT"));
                    before = lights_of(board);
                    const auto lit = std::ranges::count(before | std::views::values, true);
                    CHECK(stat_of(screen, "lightson:status", "lit").value == std::to_string(lit));
                    const auto squares = before | std::views::keys | std::ranges::to<std::vector>();
                    const auto found = std::ranges::find_if(squares, [&](const auto at) {
                        return !std::ranges::
                            all_of(toggled(before, at) | std::views::values, std::identity{});
                    });
                    REQUIRE(found != squares.end());
                    picked = *found;
                    return invoke_event(screen, "lightson:toggle", {.row = ec::square_id(picked)});
                }
                case 1: {
                    const auto& board = grid_of(screen, "lightson:board");
                    CHECK(board.cursor == picked);
                    CHECK(screen.focus_row == ec::square_id(picked));
                    CHECK(lights_of(board) == toggled(before, picked));
                    return run_action("QUIT");
                }
                default:
                    FAIL("the game read input after QUIT");
                    return run_action("QUIT");
            }
        });
    CHECK(stage == 2);
    CHECK(won == 0);
}

/// Minesweeper used to publish only its drawn terminal. This plays the real game on the beginner
/// board it is asked for: it checks that every square is a hidden cell that does not tell a mine
/// apart, that a client's flag of a square flags it and moves the cursor there, and flags it off
/// again, and that a client's reveal of a square shows it or sets off the mine, as the native keys
/// do at the cursor.
TEST_CASE(
    "minesweeper publishes its board and flags and reveals the squares a client picks",
    "[minigame_screens][engine_client_component]") {
    const auto guard = screen_guard{};
    auto game = minesweeper_game{};
    const auto picked = ec::grid_point{.x = 3, .y = 2};
    const auto picked_id = ec::square_id(picked);
    auto stage = 0;
    open_stack(
        [&] { game.start_game(); },
        [&](const snapshot_t&, const ec::screen_view& screen) {
            switch (stage++) {
                case 0:
                    // The difficulty, asked before the board.
                    REQUIRE(screen.kind == "uilist");
                    return invoke_event(screen, "bn:choose:list:choices", {.row = "entry:0"});
                case 1: {
                    CHECK(screen.kind == "minesweeper");
                    const auto& board = grid_of(screen, "minesweeper:board");
                    CHECK(board.cols == 8);
                    CHECK(board.rows == 8);
                    REQUIRE(board.cells.size() == 64);
                    // A hidden mine looks like any other hidden square.
                    const auto& first = board.cells.front();
                    CHECK(first.glyph == "#");
                    CHECK(std::ranges::all_of(board.cells, [&](const ec::grid_cell& cell) {
                        return cell.glyph == first.glyph && cell.label == first.label
                            && cell.color == first.color;
                    }));
                    CHECK(board.cursor == ec::grid_point{.x = 0, .y = 0});
                    CHECK(board.secondary == "minesweeper:flag");
                    CHECK(first.affordance == "minesweeper:reveal");
                    CHECK(stat_of(screen, "minesweeper:status", "mines").value == "10");
                    CHECK(stat_of(screen, "minesweeper:status", "flags").value == "0");
                    CHECK(offers(screen, "NEW"));
                    CHECK(offers(screen, "QUIT"));
                    return invoke_event(screen, "minesweeper:flag", {.row = picked_id});
                }
                case 2: {
                    const auto& board = grid_of(screen, "minesweeper:board");
                    CHECK(board.cursor == picked);
                    REQUIRE(cell_at(board, picked) != nullptr);
                    CHECK(cell_at(board, picked)->glyph == "!");
                    CHECK(stat_of(screen, "minesweeper:status", "flags").value == "1");
                    return invoke_event(screen, "minesweeper:flag", {.row = picked_id});
                }
                case 3: {
                    const auto& board = grid_of(screen, "minesweeper:board");
                    REQUIRE(cell_at(board, picked) != nullptr);
                    CHECK(cell_at(board, picked)->glyph == "#");
                    CHECK(stat_of(screen, "minesweeper:status", "flags").value == "0");
                    return invoke_event(screen, "minesweeper:reveal", {.row = picked_id});
                }
                default:
                    // A mine that goes off, or a board cleared at once, ends the game with a
                    // popup; otherwise the square shows what it hid.
                    if (screen.kind != "minesweeper") { return invoke_event(screen, "bn:cancel"); }
                    {
                        const auto& board = grid_of(screen, "minesweeper:board");
                        REQUIRE(cell_at(board, picked) != nullptr);
                        CHECK(cell_at(board, picked)->glyph != "#");
                        CHECK(board.cursor == picked);
                    }
                    return run_action("QUIT");
            }
        });
    CHECK(stage == 5);
}

/// Snake used to publish only its drawn terminal. This plays the real game: it checks that the
/// field inside the border is a grid that lists the snake's squares, the head brighter than the
/// body, and asks a client to read it again while the snake moves on its own; that the steps a
/// client runs turn the snake; and that the score is a banner once the snake runs into itself,
/// with the field then still.
TEST_CASE(
    "snake publishes its field, turns where a client steps, and ends in its score",
    "[minigame_screens][engine_client_component]") {
    const auto guard = screen_guard{};
    auto game = snake_game{};
    // The snake starts at the middle of the field heading east, one step taken before it reads.
    auto head = ec::grid_point{.x = FULL_SCREEN_WIDTH / 2, .y = FULL_SCREEN_HEIGHT / 2 - 1};
    auto stage = 0;
    // Up, left and down: the head runs into the square of the body it started on.
    const auto turns = std::array{steps[0], steps[2], steps[1]};
    open_stack([&] { game.start_game(); },
               [&](const snapshot_t&, const ec::screen_view& screen) {
                   CHECK(screen.kind == "snake");
                   const auto& field = grid_of(screen, "snake:field");
                   CHECK(field.cols == FULL_SCREEN_WIDTH - 2);
                   CHECK(field.rows == FULL_SCREEN_HEIGHT - 2);
                   REQUIRE(field.blank);
                   if (stage < std::ssize(turns)) {
                       CHECK(screen.refresh_ms > 0);
                       const auto* const shown = cell_at(field, head);
                       REQUIRE(shown != nullptr);
                       CHECK(shown->glyph == "#");
                       CHECK(shown->color == string_from_color(c_white));
                       if (stage == 0) {
                           const auto* const body = cell_at(field, {.x = head.x - 1, .y = head.y});
                           REQUIRE(body != nullptr);
                           CHECK(body->color == string_from_color(c_light_gray));
                           CHECK(stat_of(screen, "snake:status", "score").value == "0");
                           CHECK(ec::find_component(*screen.root, "snake:over") == nullptr);
                       }
                       const auto& turn = turns[stage++];
                       head = moved(head, turn);
                       return run_action(turn.action);
                   }
                   ++stage;
                   CHECK(screen.refresh_ms == 0);
                   CHECK(ec::find_component(*screen.root, "snake:over") != nullptr);
                   return run_action("QUIT");
               });
    CHECK(stage == std::ssize(turns) + 1);
}

/// Enter only ends the wait before the next step, so it is no button; its key still does that.
TEST_CASE(
    "snake steps early on Return without offering a confirm button",
    "[minigame_screens][engine_client_component]") {
    const auto guard = screen_guard{};
    auto game = snake_game{};
    const auto start = ec::grid_point{.x = FULL_SCREEN_WIDTH / 2, .y = FULL_SCREEN_HEIGHT / 2 - 1};
    auto stage = 0;
    open_stack([&] { game.start_game(); },
               [&](const snapshot_t&, const ec::screen_view& screen) {
                   if (stage++ == 0) {
                       CHECK_FALSE(offers(screen, "CONFIRM"));
                       const auto step = std::ranges::find(screen.affordances, "snake:step",
                                                           &ec::affordance::id);
                       REQUIRE(step != screen.affordances.end());
                       // A client draws no button for this role.
                       CHECK(step->role == "edit");
                       CHECK(std::ranges::contains(step->keys, std::string{"RETURN"}));
                       return invoke_event(screen, "snake:step");
                   }
                   const auto* const head =
                       cell_at(grid_of(screen, "snake:field"), {.x = start.x + 1, .y = start.y});
                   REQUIRE(head != nullptr);
                   CHECK(head->color == string_from_color(c_white));
                   return run_action("QUIT");
               });
    CHECK(stage == 2);
}

/// Sokoban used to publish only its drawn terminal. This plays the real game on its first level:
/// it checks that the level is a grid that lists every tile but floor, one of them the player,
/// with the level, score and moves beside it; that a step onto floor moves the player and counts
/// the move; that UNDO steps back; and that NEXT shows the next level.
TEST_CASE(
    "sokoban publishes its level and moves, undoes and changes level as a client asks",
    "[minigame_screens][engine_client_component]") {
    const auto guard = screen_guard{};
    auto game = sokoban_game{};
    auto stage = 0;
    auto start = ec::grid_point{};
    auto target = ec::grid_point{};
    const auto player_of = [](const ec::grid_body& board) {
        const auto players = cells_showing(board, "@");
        REQUIRE(players.size() == 1);
        return players.front().at;
    };
    open_stack([&] { game.start_game(); },
               [&](const snapshot_t&, const ec::screen_view& screen) {
                   CHECK(screen.kind == "sokoban");
                   const auto& board = grid_of(screen, "sokoban:board");
                   switch (stage++) {
                       case 0: {
                           CHECK(board.cols > 0);
                           CHECK(board.rows > 0);
                           CHECK_FALSE(cells_labelled(board, _("Wall")).empty());
                           CHECK_FALSE(cells_showing(board, "$").empty());
                           const auto& level = stat_of(screen, "sokoban:status", "level");
                           CHECK(level.value == "1");
                           CHECK_FALSE(level.max.empty());
                           CHECK(stat_of(screen, "sokoban:status", "moves").value == "0");
                           for (const auto* const id : {"NEXT", "PREV", "RESET", "UNDO", "QUIT"}) {
                               CHECK(offers(screen, id));
                           }
                           start = player_of(board);
                           // A step onto a square the level lists no tile at is a step onto floor.
                           const auto free = std::ranges::find_if(steps, [&](const step& by) {
                               return cell_at(board, moved(start, by)) == nullptr;
                           });
                           REQUIRE(free != steps.end());
                           target = moved(start, *free);
                           return run_action(free->action);
                       }
                       case 1:
                           CHECK(player_of(board) == target);
                           CHECK(stat_of(screen, "sokoban:status", "moves").value == "1");
                           CHECK(stat_of(screen, "sokoban:status", "total_moves").value == "1");
                           return run_action("UNDO");
                       case 2:
                           CHECK(player_of(board) == start);
                           return run_action("NEXT");
                       case 3:
                           CHECK(stat_of(screen, "sokoban:status", "level").value == "2");
                           CHECK(stat_of(screen, "sokoban:status", "moves").value == "0");
                           return run_action("QUIT");
                       default:
                           FAIL("the game read input after QUIT");
                           return run_action("QUIT");
                   }
               });
    CHECK(stage == 4);
}

/// Robot Finds Kitten used to publish only its drawn terminal, and a client had no key to start
/// it with. This plays the real game: it checks that the instructions are a text with an
/// affordance that starts the game, as any key does natively; that the field is then a grid of
/// the robot and the things on it, kitten drawn and named like the things that are not kitten;
/// that a step onto an empty square moves the robot; and that QUIT ends the game unfound.
TEST_CASE(
    "robot finds kitten publishes its field and starts and steps as a client asks",
    "[minigame_screens][engine_client_component]") {
    const auto guard = screen_guard{};
    auto stage = 0;
    auto target = ec::grid_point{};
    const auto robot_of = [](const ec::grid_body& field) {
        const auto robots = cells_labelled(field, _("Robot"));
        REQUIRE(robots.size() == 1);
        return robots.front().at;
    };
    auto found = std::optional<bool>{};
    open_stack(
        [&] { found = robot_finds_kitten{}.ret; },
        [&](const snapshot_t&, const ec::screen_view& screen) {
            CHECK(screen.kind == "robot_finds_kitten");
            switch (stage++) {
                case 0: {
                    REQUIRE(screen.root);
                    CHECK(screen.root->id == "kitten:message");
                    const auto start =
                        std::ranges::find(screen.affordances, "kitten:start", &ec::affordance::id);
                    REQUIRE(start != screen.affordances.end());
                    CHECK(start->role == "any_key");
                    CHECK(offers(screen, "QUIT"));
                    return invoke_event(screen, "kitten:start");
                }
                case 1: {
                    CHECK_FALSE(offers(screen, "kitten:start"));
                    const auto& field = grid_of(screen, "kitten:field");
                    CHECK(field.cols == 60);
                    CHECK(field.rows == 17);
                    // The robot, kitten and the twenty things that are not kitten.
                    REQUIRE(field.cells.size() == 22);
                    const auto robot = robot_of(field);
                    // Nothing but the robot is named before kitten is found.
                    CHECK(cells_labelled(field, "").size() == 21);
                    for (const auto& by : steps) {
                        INFO(by.action);
                        CHECK(offers(screen, by.action));
                    }
                    const auto free = std::ranges::find_if(steps, [&](const step& by) {
                        const auto to = moved(robot, by);
                        return inside(field, to) && cell_at(field, to) == nullptr;
                    });
                    REQUIRE(free != steps.end());
                    target = moved(robot, *free);
                    return run_action(free->action);
                }
                case 2:
                    CHECK(robot_of(grid_of(screen, "kitten:field")) == target);
                    return run_action("QUIT");
                default:
                    FAIL("the game read input after QUIT");
                    return run_action("QUIT");
            }
        });
    CHECK(stage == 3);
    CHECK(found == false);
}
