#include "catch/catch.hpp"
#include "cursesdef.h"
#include "game_client/client_input.h"
#include "game_client/client_memory.h"
#include "game_client/client_memory_scope.h"
#include "input.h"
#include "mcp/mcp_server.h"

#include <algorithm>
#include <nlohmann/json.hpp>
#include <sstream>
#include <string>
#include <vector>

namespace {

auto rpc(const std::string& method, const std::string& params, const std::string& id)
    -> std::string {
    return R"({"jsonrpc":"2.0","method":")" + method + R"(","params":)" + params
         + (id.empty() ? "" : R"(,"id":)" + id) + "}\n";
}
auto call(const std::string& id, const std::string& name, const std::string& arguments = "{}")
    -> std::string {
    return rpc("tools/call", R"({"name":")" + name + R"(","arguments":)" + arguments + "}", id);
}
/// One frame that holds the requests `lines`, each written by `rpc`.
auto batch(const std::vector<std::string>& lines) -> std::string {
    auto result = std::string{};
    for (const auto& line : lines) {
        result += (result.empty() ? "[" : ",") + line.substr(0, line.size() - 1);
    }
    return result + "]\n";
}
const auto handshake =
    rpc("initialize", R"({"protocolVersion":"2025-06-18"})", "1")
    + rpc("notifications/initialized", "{}", "");

/// The response to request `id` in `output`, alone or in a batch; null when none was written.
auto answer(const std::string& output, const int id) -> nlohmann::json {
    auto lines = std::istringstream{output};
    for (auto line = std::string{}; std::getline(lines, line);) {
        const auto frame = nlohmann::json::parse(line);
        for (const auto& response : frame.is_array() ? frame : nlohmann::json::array({frame})) {
            if (response.value("id", nlohmann::json{}) == id) { return response; }
        }
    }
    return nullptr;
}
auto is_tool_error(const nlohmann::json& response) -> bool {
    return response.at("result").value("isError", false);
}

struct fixture {
    input_context context{"YESNO"};
    game_client::input_context_scope input{context, "YESNO"};
    std::vector<bn::mcp::key_event> queued;
    std::ostringstream output;
    std::ostringstream errors;
    bn::mcp::server server{{
        .submit = [this](const auto& keys) { return queued = keys, true; },
        .has_input = [this] { return !queued.empty(); },
    }};
    fixture() {
        context.register_action("YES");
        game_client::begin_input_boundary();
    }
    /// Feed `text` and stop at the next native input; true when input was queued.
    auto pump(const std::string& text) -> bool {
        auto in = std::istringstream{text};
        return server.pump_until_input({.in = in, .out = output, .err = errors});
    }
    /// Answer the requests in `text`. They must queue no input.
    auto run(const std::string& text) -> void { REQUIRE_FALSE(pump(text)); }
    /// Answer `text` while an activity runs, which reaches no input boundary.
    auto poll(const std::string& text) -> bool {
        auto in = std::istringstream{text};
        return server.poll_input(in, output, errors);
    }
    /// Deliver the queued input as the native backend would, then reach the next boundary.
    auto run_native_input() -> void {
        REQUIRE(queued.size() == 1);
        REQUIRE(game_client::resolve_input_command(queued.front(), point{80, 24}));
        queued.clear();
        game_client::begin_input_boundary();
    }
};
} // namespace

TEST_CASE("MCP answers only ping and the handshake before initialization", "[mcp]") {
    auto test = fixture{};
    // tools/list before the handshake is refused; a notification with any params stays silent.
    test.run(
        rpc("tools/list", "{}", "2") + rpc("ping", "{}", "3")
        + rpc("notifications/initialized", "[1]", "") + handshake + rpc("tools/list", "{}", "4")
        + rpc("tools/call", R"({"name":"bn.observe","extra":1})", "5"));
    const auto out = test.output.str();
    CHECK(answer(out, 2).at("error").at("code") == -32002);
    CHECK(answer(out, 3).at("result") == nlohmann::json::object());
    CHECK(answer(out, 1).at("result").at("protocolVersion") == "2025-06-18");
    auto names = std::vector<std::string>{};
    for (const auto& tool : answer(out, 4).at("result").at("tools")) {
        names.push_back(tool.at("name"));
    }
    CHECK(names == std::vector<std::string>{"bn.observe", "bn.press", "bn.actions"});
    CHECK(answer(out, 5).at("error").at("code") == -32602);
    CHECK(std::count(out.begin(), out.end(), '\n') == 5);
}

TEST_CASE("bn.press answers with the screen of the next input boundary", "[mcp]") {
    auto test = fixture{};
    const auto press = call("5", "bn.press", R"({"keys":[{"action":"YES"}]})");
    SECTION("the answer waits until the input is delivered") {
        REQUIRE(test.pump(handshake + press));
        CHECK(answer(test.output.str(), 5).is_null());
        test.run_native_input();
        CHECK_FALSE(test.pump(""));
        const auto response = answer(test.output.str(), 5);
        CHECK_FALSE(is_tool_error(response));
        CHECK(response.at("result").at("structuredContent").contains("rows"));
    }
    SECTION("a press while another waits is refused and leaves the waiting keys") {
        REQUIRE(test.pump(handshake + press));
        // An activity reads `bn.press` 6 before the input of 5 reaches its boundary.
        CHECK(test.poll(call("6", "bn.press", R"({"keys":[{"key":"n"}]})")));
        CHECK(is_tool_error(answer(test.output.str(), 6)));
        REQUIRE(test.queued.size() == 1);
        CHECK(test.queued.front().action == "YES");
        CHECK(answer(test.output.str(), 5).is_null());
    }
    SECTION("shutdown writes the batch that holds the waiting answer") {
        // `[ping 2, bn.press 5, ping 4]`: the press ends the game before 4 is read.
        REQUIRE(
            test.pump(handshake + batch({rpc("ping", "{}", "2"), press, rpc("ping", "{}", "4")})));
        test.run_native_input();
        // As `finish_session` does.
        test.server.finish_pending(test.output, test.errors);
        const auto out = test.output.str();
        CHECK(answer(out, 2).at("result") == nlohmann::json::object());
        CHECK(answer(out, 5).at("result").at("structuredContent").contains("rows"));
        CHECK(answer(out, 4).contains("error"));
    }
}

TEST_CASE("bn.observe leaves out the blanks that end a row", "[mcp]") {
    const auto memory = game_client::memory::scoped_state{};
    game_client::memory::resize(7, 2);
    catacurses::stdscr = catacurses::newwin(2, 7, point_zero);
    catacurses::mvwprintw(catacurses::stdscr, point_zero, " x");
    catacurses::wrefresh(catacurses::stdscr);
    auto test = fixture{};
    test.run(handshake + call("5", "bn.observe"));
    const auto result = answer(test.output.str(), 5).at("result");
    const auto& screen = result.at("structuredContent");
    // The cells are " x     " and a blank row: a row keeps the blanks before its text.
    CHECK(screen.at("rows") == nlohmann::json::array({" x", ""}));
    CHECK(result.at("content").at(0).at("text") == " x\n\n");
    // The color runs still cover all 14 cells.
    auto styled = 0;
    for (const auto& run : screen.at("styles")) { styled += run.at(1).get<int>(); }
    CHECK(styled == 14);
}

TEST_CASE("bn.press refuses keys outside its schema", "[mcp]") {
    auto test = fixture{};
    // Two modes, a negative or fractional number, an unknown button or member, a lone modifier.
    const auto keys = std::vector<std::string>{
        R"({"action":"YES","key":"y"})",
        R"({"mouse":{"x":-1,"y":0,"button":"left"}})",
        R"({"mouse":{"x":0,"y":0,"button":"middle"}})",
        R"({"key":"y","input_id":1.5})",
        R"({"key":"y","repeat":2})",
        R"({"text":"y","modifiers":["CTRL"]})",
    };
    auto requests = handshake;
    for (auto id = 0; id < static_cast<int>(keys.size()); ++id) {
        requests += call(std::to_string(10 + id), "bn.press", R"({"keys":[)" + keys[id] + "]}");
    }
    test.run(requests);
    for (auto id = 0; id < static_cast<int>(keys.size()); ++id) {
        CAPTURE(keys[id]);
        CHECK(is_tool_error(answer(test.output.str(), 10 + id)));
    }
    CHECK(test.queued.empty());
}

/// `bn.actions` names the context that awaits input, here "YESNO", and its action "YES".
TEST_CASE("bn.actions lists the actions of the context that awaits input", "[mcp]") {
    auto test = fixture{};
    test.run(handshake + call("5", "bn.actions"));
    const auto listed = answer(test.output.str(), 5).at("result").at("structuredContent");
    CHECK(listed.at("category") == "YESNO");
    CHECK(listed.at("actions").dump().find(R"("id":"YES")") != std::string::npos);
}

TEST_CASE("resources/read accepts _meta and refuses an unknown resource", "[mcp]") {
    auto test = fixture{};
    test.run(
        handshake + rpc("resources/read", R"({"uri":"bn://screen","_meta":{}})", "2")
        + rpc("resources/read", R"({"uri":"bn://nothing"})", "6"));
    CHECK(answer(test.output.str(), 2).contains("result"));
    CHECK(answer(test.output.str(), 6).at("error").at("code") == -32602);
}

/// A screen of 500 x 460 cells makes a `bn.observe` result about 480 kB: two fit the 1 MiB frame
/// of a batch, and the third does not. The batch is `[observe 2, observe 3, observe 4,
/// resources/read 5, ping 6]`: 4 is a tool error, 5 is error -32603, and the rest succeed.
TEST_CASE("a batch result that overflows the frame fails only its own member", "[mcp]") {
    const auto memory = game_client::memory::scoped_state{};
    game_client::memory::resize(500, 460);
    catacurses::stdscr = catacurses::newwin(460, 500, point_zero);
    for (auto y = 0; y < 460; ++y) {
        catacurses::mvwprintw(catacurses::stdscr, point(0, y), std::string(500, 'x'));
    }
    catacurses::wrefresh(catacurses::stdscr);
    auto test = fixture{};
    test.run(
        handshake
        + batch({call("2", "bn.observe"), call("3", "bn.observe"), call("4", "bn.observe"),
                 rpc("resources/read", R"({"uri":"bn://screen"})", "5"), rpc("ping", "{}", "6")}));
    const auto out = test.output.str();
    CHECK_FALSE(is_tool_error(answer(out, 2)));
    CHECK_FALSE(is_tool_error(answer(out, 3)));
    CHECK(is_tool_error(answer(out, 4)));
    CHECK(answer(out, 5).at("error").at("code") == -32603);
    CHECK(answer(out, 6).at("result") == nlohmann::json::object());
    CHECK(test.errors.str().empty());
}
