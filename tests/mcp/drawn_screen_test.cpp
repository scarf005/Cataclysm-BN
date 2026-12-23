#include "cached_options.h"
#include "catacharset.h"
#include "catch/catch.hpp"
#include "client_screen_support.h"
#include "cursesdef.h"
#include "engine_client/engine_client_contract.h"
#include "engine_client/engine_client_patch.h"
#include "engine_client/engine_client_world.h"
#include "game_client/client_memory.h"
#include "game_client/client_memory_scope.h"
#include "game_ui.h"
#include "input.h"
#include "mcp/mcp_engine_server.h"
#include "output.h"
#include "ui_manager.h"

#include <algorithm>
#include <functional>
#include <memory>
#include <nlohmann/json.hpp>
#include <optional>
#include <ranges>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {
using json = nlohmann::json;

using client_screen_test::screen_guard;

/// An invoke of the top screen's affordance.
struct invocation {
    std::string affordance;
    json args = json::object();
};

/// A protocol client on the real server and session, answering the native reads of the real
/// screens.
struct wire_client {
    engine_client::session authority;
    std::vector<bn::mcp::key_event> queued;
    std::ostringstream output;
    std::ostringstream errors;
    bn::mcp::engine_server server{
        {
            .submit =
                [this](const auto& input) {
                    queued = input;
                    return true;
                },
            .has_input = [this] { return !queued.empty(); },
        },
        {.authority = &authority},
    };
    bool greeted = false;
    int next_id = 10;

    wire_client() {
        authority.set_world_capture(&engine_client::world::capture_world);
        authority.set_world_publisher(std::make_shared<engine_client::patch_publisher>(
            &engine_client::world::capture_world, &engine_client::world::capture_patch));
    }

    /// The members of the response to the request `id` among the frames written so far.
    auto response(const int id) const -> json {
        auto lines = std::istringstream{output.str()};
        for (auto line = std::string{}; std::getline(lines, line);) {
            const auto frame = json::parse(line);
            if (frame.contains("id") && frame["id"] == id) { return frame; }
        }
        FAIL("no response to request " << id << ": " << output.str());
        return {};
    }

    auto request(const std::string& method, const json& params) -> std::string {
        return json{{"jsonrpc", "2.0"}, {"id", ++next_id}, {"method", method}, {"params", params}}
                   .dump()
             + "\n";
    }

    /// The top screen of the stack, as a connection reads it at this native read.
    auto top() -> json {
        REQUIRE(authority.publish_boundary());
        auto text = std::string{};
        if (!greeted) {
            text =
                request("bn.hello",
                        {{"versions", {"0.3"}}, {"client", {{"name", "test"}, {"version", "1"}}}});
            greeted = true;
        }
        text += request("bn.subscribe", json::object());
        output.str("");
        auto input = std::istringstream{text};
        for (auto lines = std::ranges::count(text, '\n'); lines > 0; --lines) {
            REQUIRE(server.poll_input(input, output, errors));
        }
        const auto header = response(next_id);
        REQUIRE(header.contains("result"));
        return header["result"]["interaction"]["stack"].back();
    }

    /// The expectation an invoke of `found` on `screen` carries, as its `expect` says.
    auto expect_of(const json& screen, const json& found) -> json {
        if (found["expect"] == "screen") { return {{"screen_id", screen["screen_id"]}}; }
        const auto current = authority.current();
        REQUIRE(current);
        return {{"boundary_id", current->value.interaction.id},
                {"revision", std::to_string(current->at.revision)}};
    }

    auto invoke_request(const json& screen, const invocation& call) -> std::string {
        const auto& offered = screen["affordances"];
        const auto found = std::ranges::find_if(offered, [&](const json& entry) {
            return entry["id"].get<std::string>() == call.affordance;
        });
        INFO("affordance " << call.affordance);
        REQUIRE(found != offered.end());
        return request(
            "bn.command.submit",
            {{"epoch", authority.epoch()},
             {"expect", expect_of(screen, *found)},
             {"operation",
              {{"kind", "invoke"}, {"affordance_id", call.affordance}, {"args", call.args}}}});
    }

    /// The input the native read takes from `call`, after the server has turned away each of
    /// `refused`.
    auto invoke(
        const json& screen, const invocation& call, const std::vector<invocation>& refused = {})
        -> input_event {
        auto text = std::string{};
        for (const auto& entry : refused) { text += invoke_request(screen, entry); }
        text += invoke_request(screen, call);
        output.str("");
        auto input = std::istringstream{text};
        REQUIRE(server.pump_until_input({.in = input, .out = output, .err = errors}));
        INFO(output.str());
        CHECK(
            std::ranges::count_if(
                std::views::split(output.str(), '\n'),
                [](const auto& line) {
                    return std::string_view{line}.find("\"stage\":\"rejected\"")
                        != std::string_view::npos;
                })
            == std::ssize(refused));
        REQUIRE(queued.size() == 1);
        const auto native =
            game_client::resolve_input_command(queued.front(), game_client::memory::screen_size());
        REQUIRE(native);
        auto delivered = authority.delivered(*native);
        queued.clear();
        return delivered;
    }
};

auto is_canvas(const json& screen) -> bool {
    return screen["root"].is_object() && screen["root"]["kind"] == "canvas";
}

/// The drawn rows of a canvas, as text without their colors.
auto rows_of(const json& screen) -> std::vector<std::string> {
    REQUIRE(is_canvas(screen));
    return screen["root"]["rows"] | std::views::transform([](const json& row) {
               auto text = std::string{};
               for (const auto& run : row) { text += run[0].get<std::string>(); }
               return text;
           })
         | std::ranges::to<std::vector>();
}

auto grid_contains(const json& screen, const std::string& text) -> bool {
    return std::ranges::any_of(rows_of(screen), [&](const std::string& row) {
        return row.find(text) != std::string::npos;
    });
}

/// The column of the terminal where `text` is first drawn.
auto column_of(const json& screen, const std::string& text) -> std::optional<int> {
    for (const auto& row : rows_of(screen)) {
        const auto at = row.find(text);
        if (at != std::string::npos) { return utf8_width(row.substr(0, at)); }
    }
    return std::nullopt;
}

auto affordance_of(const json& screen, const std::string& id) -> json {
    const auto& offered = screen["affordances"];
    const auto found = std::ranges::find_if(offered, [&](const json& entry) {
        return entry["id"].get<std::string>() == id;
    });
    REQUIRE(found != offered.end());
    return *found;
}

} // namespace

/// A screen with no code for clients is published as its drawn terminal. This opens a synthetic
/// two-pane screen, with an item drawn in its left half, that moves the item to its right half and
/// closes on CONFIRM, as a screen that hands its work to an activity does, and is then opened
/// again. It checks that the drawn screen is named by its context, offers that context's actions
/// with their names and keys, fits one inline message, and that the reopened screen is a new one
/// that shows the item where it moved.
TEST_CASE(
    "a client runs an action of a drawn screen and reads the screen it reopens",
    "[drawn_screen][client][mcp]") {
    const auto guard = screen_guard{};
    auto window = catacurses::newwin(10, 60, point_zero);
    auto moved = false;
    // One opening of the screen: it draws the item in its half and reads one input.
    const auto open_screen = [&]() -> std::string {
        auto ui = ui_adaptor{};
        ui.position_from_window(window);
        ui.on_redraw([&](const ui_adaptor&) {
            werase(window);
            mvwprintz(window, point(moved ? 32 : 2, 1), c_light_gray, "Test cube");
            catacurses::wnoutrefresh(window);
        });
        auto ctxt = input_context{"TEST_DRAWN_MOVER"};
        ctxt.register_action("CONFIRM");
        ctxt.register_action("QUIT");
        ui_manager::redraw();
        return ctxt.handle_input();
    };
    auto client = wire_client{};
    auto reads = 0;
    auto before = std::vector<std::string>{};
    auto first_id = json{};
    auto half = 0;
    game_client::memory::set_input_provider([&](const int /*timeout*/) -> input_event {
        const auto top = client.top();
        switch (reads++) {
            case 0: {
                CHECK(top["context"] == "TEST_DRAWN_MOVER");
                CHECK(top["kind"] == "test_drawn_mover");
                CHECK(top["role"] == "screen");
                CHECK(top["root"]["id"] == "canvas:screen");
                half = top["root"]["cols"].get<int>() / 2;
                const auto column = column_of(top, "Test cube");
                REQUIRE(column);
                CHECK(*column < half);
                const auto confirm = affordance_of(top, "CONFIRM");
                CHECK(confirm["label"].get<std::string>() != "CONFIRM");
                CHECK_FALSE(confirm["keys"].empty());
                CHECK(confirm["expect"] == "screen");
                const auto wire = top.dump();
                CAPTURE(wire.size());
                CHECK(wire.size() < engine_client::maximum_inline_bytes);
                before = rows_of(top);
                first_id = top["screen_id"];
                return client.invoke(top, {.affordance = "CONFIRM"});
            }
            case 1: {
                // The screen closed after the move and opened again in a new context.
                CHECK(top["kind"] == "test_drawn_mover");
                CHECK(top["screen_id"] != first_id);
                CHECK(rows_of(top) != before);
                const auto column = column_of(top, "Test cube");
                REQUIRE(column);
                CHECK(*column >= half);
                return client.invoke(top, {.affordance = "QUIT"});
            }
            default:
                FAIL("the screen should be closed at read " << reads);
                return input_event{};
        }
    });
    REQUIRE(open_screen() == "CONFIRM");
    moved = true;
    CHECK(open_screen() == "QUIT");
    CHECK(reads == 2);
}

/// A screen in the default context, which no data names, is shown and run by the actions it
/// registers. This opens a synthetic screen of two side-by-side windows that scrolls on UP and
/// DOWN until QUIT, as a comparison of two items does, and checks that both windows are drawn,
/// that its actions carry their roles, and that `bn:key` refuses a name that is no key and takes
/// a key through the context to its action.
TEST_CASE(
    "a screen with no code of its own is shown and run by its context",
    "[drawn_screen][client][mcp]") {
    const auto guard = screen_guard{};
    auto left = catacurses::newwin(10, 30, point_zero);
    auto right = catacurses::newwin(10, 30, point(30, 0));
    auto ui = ui_adaptor{};
    ui.on_screen_resize([&](ui_adaptor& self) { self.position(point_zero, point(60, 10)); });
    ui.mark_resize();
    ui.on_redraw([&](const ui_adaptor&) {
        mvwprintz(left, point_zero, c_light_gray, "Left facts");
        mvwprintz(right, point_zero, c_light_gray, "Right facts");
        catacurses::wnoutrefresh(left);
        catacurses::wnoutrefresh(right);
    });
    auto ctxt = input_context{};
    ctxt.register_action("HELP_KEYBINDINGS");
    ctxt.register_action("QUIT");
    ctxt.register_action("UP");
    ctxt.register_action("DOWN");
    ctxt.register_action("PAGE_UP");
    ctxt.register_action("PAGE_DOWN");
    auto client = wire_client{};
    auto reads = 0;
    game_client::memory::set_input_provider([&](const int /*timeout*/) -> input_event {
        const auto top = client.top();
        switch (reads++) {
            case 0: {
                CHECK(top["kind"] == "default");
                CHECK(grid_contains(top, "Left facts"));
                CHECK(grid_contains(top, "Right facts"));
                CHECK(affordance_of(top, "PAGE_DOWN")["role"] == "navigate");
                CHECK(affordance_of(top, "QUIT")["role"] == "cancel");
                CHECK(affordance_of(top, "bn:key")["args"].contains("text"));
                return client.invoke(top, {.affordance = "DOWN"});
            }
            case 1: {
                // A name that is no key is refused; a key takes the path of the native read, where
                // the context maps it to its action.
                return client
                    .invoke(top, {.affordance = "bn:key", .args = {{"text", "ESC"}}},
                            {{.affordance = "bn:key", .args = {{"text", "NO_SUCH_KEY"}}}});
            }
            default:
                FAIL("the screen should be closed at read " << reads);
                return input_event{};
        }
    });
    auto actions = std::vector<std::string>{};
    do {
        ui_manager::redraw();
        actions.push_back(ctxt.handle_input());
    } while (actions.back() != "QUIT" && actions.size() < 4);
    CHECK(actions == std::vector<std::string>{"DOWN", "QUIT"});
    CHECK(reads == 2);
}

TEST_CASE(
    "a drawn screen keeps its id between reads and shows only a small top window",
    "[drawn_screen][client][mcp]") {
    const auto guard = screen_guard{};
    auto window = catacurses::newwin(5, 20, point(10, 10));
    auto ui = ui_adaptor{};
    ui.position_from_window(window);
    ui.on_redraw([&](const ui_adaptor&) {
        mvwprintz(window, point_zero, c_light_gray, "Marked");
        catacurses::wnoutrefresh(window);
    });
    auto ctxt = input_context{"TEST_DRAWN_SCREEN"};
    ctxt.register_action("SELECT");
    ctxt.register_action("QUIT");
    auto client = wire_client{};
    auto reads = 0;
    auto id = json{};
    game_client::memory::set_input_provider([&](const int /*timeout*/) -> input_event {
        const auto top = client.top();
        switch (reads++) {
            case 0: {
                CHECK(top["kind"] == "test_drawn_screen");
                CHECK(top["root"]["cols"] == 20);
                CHECK(rows_of(top).size() == 5);
                CHECK(column_of(top, "Marked") == 0);
                id = top["screen_id"];
                return client.invoke(top, {.affordance = "SELECT"});
            }
            default:
                CHECK(top["screen_id"] == id);
                return client.invoke(top, {.affordance = "QUIT"});
        }
    });
    ui_manager::redraw();
    CHECK(ctxt.handle_input() == "SELECT");
    ui_manager::redraw();
    CHECK(ctxt.handle_input() == "QUIT");
}
TEST_CASE(
    "a drawn screen shows what its windows cover, not what the map and sidebar drew between them",
    "[drawn_screen][client][mcp]") {
    const auto guard = screen_guard{};
    auto behind = catacurses::newwin(TERMY, TERMX, point_zero);
    auto first = catacurses::newwin(3, 20, point(10, 10));
    auto second = catacurses::newwin(3, 20, point(40, 12));
    auto background = ui_adaptor{};
    background.set_background();
    background.position_from_window(behind);
    background.on_redraw([&](const ui_adaptor&) {
        mvwprintz(behind, point(30, 11), c_light_gray, "Behind");
        mvwprintz(behind, point(0, 0), c_light_gray, "Sidebar");
        catacurses::wnoutrefresh(behind);
    });
    auto ui_first = ui_adaptor{};
    ui_first.position_from_window(first);
    ui_first.on_redraw([&](const ui_adaptor&) {
        mvwprintz(first, point_zero, c_light_gray, "First");
        catacurses::wnoutrefresh(first);
    });
    auto ui_second = ui_adaptor{};
    ui_second.position_from_window(second);
    ui_second.on_redraw([&](const ui_adaptor&) {
        mvwprintz(second, point_zero, c_light_gray, "Second");
        catacurses::wnoutrefresh(second);
    });
    auto ctxt = input_context{"TEST_DRAWN_LAYERS"};
    ctxt.register_action("QUIT");
    auto client = wire_client{};
    game_client::memory::set_input_provider([&](const int /*timeout*/) -> input_event {
        const auto top = client.top();
        CHECK(top["root"]["cols"] == 50);
        CHECK(rows_of(top).size() == 5);
        CHECK(grid_contains(top, "First"));
        CHECK(grid_contains(top, "Second"));
        CHECK_FALSE(grid_contains(top, "Behind"));
        CHECK_FALSE(grid_contains(top, "Sidebar"));
        return client.invoke(top, {.affordance = "QUIT"});
    });
    ui_manager::redraw();
    CHECK(ctxt.handle_input() == "QUIT");
}

TEST_CASE(
    "the sidebar canvas keeps the cells a window above the game covers",
    "[drawn_screen][client][mcp]") {
    const auto guard = screen_guard{};
    auto behind = catacurses::newwin(TERMY, TERMX, point_zero);
    auto modal = catacurses::newwin(3, 30, point(70, 0));
    auto background = ui_adaptor{};
    background.set_background();
    background.position_from_window(behind);
    background.on_redraw([&](const ui_adaptor&) {
        mvwprintz(behind, point(80, 0), c_light_gray, "Sidebar");
        catacurses::wnoutrefresh(behind);
    });
    const auto sidebar = rectangle<point>{point(70, 0), point(100, 3)};
    const auto text_of = [](const game_client::interaction_canvas& canvas) {
        auto result = std::string{};
        for (const auto& row : canvas.rows) {
            for (const auto& run : row) { result += run.text; }
        }
        return result;
    };
    ui_manager::redraw();
    CHECK(text_of(game_client::terminal_canvas(sidebar)).contains("Sidebar"));
    auto ui_modal = ui_adaptor{};
    ui_modal.position_from_window(modal);
    ui_modal.on_redraw([&](const ui_adaptor&) {
        mvwprintz(modal, point_zero, c_light_gray, "Modal");
        catacurses::wnoutrefresh(modal);
    });
    ui_manager::redraw();
    const auto covered = text_of(game_client::terminal_canvas(sidebar));
    CHECK(covered.contains("Sidebar"));
    CHECK_FALSE(covered.contains("Modal"));
}

TEST_CASE(
    "the sidebar canvas holds no cell of a window that closed before the game redrew its sidebar",
    "[drawn_screen][client][mcp]") {
    const auto guard = screen_guard{};
    auto behind = catacurses::newwin(TERMY, TERMX, point_zero);
    auto modal = catacurses::newwin(3, 30, point(70, 0));
    auto background = ui_adaptor{};
    background.set_background();
    background.position_from_window(behind);
    background.on_redraw([&](const ui_adaptor&) {
        mvwprintz(behind, point(80, 0), c_light_gray, "Sidebar");
        catacurses::wnoutrefresh(behind);
    });
    const auto sidebar = rectangle<point>{point(70, 0), point(100, 3)};
    const auto text_of = [](const game_client::interaction_canvas& canvas) {
        auto result = std::string{};
        for (const auto& row : canvas.rows) {
            for (const auto& run : row) { result += run.text; }
        }
        return result;
    };
    ui_manager::redraw();
    {
        auto ui_modal = ui_adaptor{};
        ui_modal.position_from_window(modal);
        ui_modal.on_redraw([&](const ui_adaptor&) {
            mvwprintz(modal, point_zero, c_light_gray, "Modal");
            catacurses::wnoutrefresh(modal);
        });
        ui_manager::redraw();
        CHECK_FALSE(text_of(game_client::terminal_canvas(sidebar)).contains("Modal"));
    }
    // The window is gone and the game has not drawn over its cells yet: they are not the sidebar's.
    CHECK_FALSE(text_of(game_client::terminal_canvas(sidebar)).contains("Modal"));
}

TEST_CASE(
    "the sidebar canvas shows what the game redrew after a window above it closed",
    "[drawn_screen][client][mcp]") {
    const auto guard = screen_guard{};
    auto behind = catacurses::newwin(TERMY, TERMX, point_zero);
    auto modal = catacurses::newwin(3, 30, point(70, 0));
    auto line = std::string{"Before"};
    auto background = ui_adaptor{};
    background.set_background();
    background.position_from_window(behind);
    background.on_redraw([&](const ui_adaptor&) {
        werase(behind);
        mvwprintz(behind, point(70, 1), c_light_gray, line);
        catacurses::wnoutrefresh(behind);
    });
    const auto sidebar = rectangle<point>{point(70, 0), point(100, 3)};
    const auto text_of = [](const game_client::interaction_canvas& canvas) {
        auto result = std::string{};
        for (const auto& row : canvas.rows) {
            for (const auto& run : row) { result += run.text; }
        }
        return result;
    };
    ui_manager::redraw();
    {
        auto ui_modal = ui_adaptor{};
        ui_modal.position_from_window(modal);
        ui_modal.on_redraw([&](const ui_adaptor&) {
            mvwprintz(modal, point(0, 1), c_light_gray, "Modal");
            catacurses::wnoutrefresh(modal);
        });
        ui_manager::redraw();
        CHECK(text_of(game_client::terminal_canvas(sidebar)).contains("Before"));
    }
    line = "After";
    ui_manager::redraw();
    const auto redrawn = text_of(game_client::terminal_canvas(sidebar));
    CHECK(redrawn.contains("After"));
    CHECK_FALSE(redrawn.contains("Before"));
    CHECK_FALSE(redrawn.contains("Modal"));
}

TEST_CASE(
    "a client viewport smaller than the main menu needs still leaves a terminal it lays out in",
    "[drawn_screen]") {
    const auto scope = game_client::memory::scoped_state{};
    game_client::memory::initialize(80, 24);
    game_ui::resize_terrain_window({40, 25});
    CHECK(game_client::memory::screen_size() == game_client::memory::minimum_terminal);
}

/// A client makes its window smaller while a full screen covers a window at the right edge. The
/// game moves the covered window only when the full screen closes, so until then it lies beyond the
/// new screen. Checks that the full screen still reaches the client.
TEST_CASE(
    "a drawn screen above a window reaches a client that made its window smaller",
    "[drawn_screen][client][mcp]") {
    const auto guard = screen_guard{300, 60};
    auto side = catacurses::window{};
    auto covered = ui_adaptor{};
    covered.on_screen_resize([&](ui_adaptor& ui) {
        side = catacurses::newwin(20, 40, point(TERMX - 40, 0));
        ui.position_from_window(side);
    });
    covered.mark_resize();
    ui_manager::redraw();
    REQUIRE(getbegx(side) == 260);

    const auto full = background_pane{[] {
        mvwprintz(catacurses::stdscr, point(1, 1), c_light_gray, "Caravan");
        wnoutrefresh(catacurses::stdscr);
    }};
    auto context = input_context{"DRAWN_SCREEN_TEST"};
    context.register_action("QUIT");
    const auto input_scope = game_client::input_context_scope{context, "DRAWN_SCREEN_TEST"};
    ui_manager::redraw();
    game_ui::resize_terrain_window({80, 24});
    REQUIRE(game_client::memory::screen_size().x < 260);
    REQUIRE(getbegx(side) == 260);

    game_client::begin_input_boundary();
    const auto boundary = engine_client::capture_boundary({.epoch = "epoch:screen"});
    REQUIRE(boundary);
    CHECK(engine_client::serialize_boundary(*boundary).contains("Caravan"));
    // The part of the screen the window had is beyond the screen too.
    CHECK(game_client::terminal_canvas({point(260, 0), point(300, 20)}).rows.empty());
}
