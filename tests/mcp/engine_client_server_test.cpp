#include "action.h"
#include "avatar.h"
#include "calendar.h"
#include "cata_utility.h"
#include "catalua.h"
#include "catalua/catalua_impl.h"
#include "catalua_sol.h"
#include "catch/catch.hpp"
#include "engine_client/engine_client_component.h"
#include "engine_client/engine_client_presentation.h"
#include "engine_client/engine_client_session.h"
#include "engine_client/game_session.h"
#include "game.h"
#include "game/handling_constants.h"
#include "game_client/client_input.h"
#include "init.h"
#include "input.h"
#include "item.h"
#include "json.h"
#include "map/map.h"
#include "map_helpers.h"
#include "mcp/mcp_engine_server.h"
#include "mcp/mcp_stdio.h"
#include "messages.h"
#include "monster.h"
#include "npc.h"
#include "npc/squad_deploy.h"
#include "npctalk.h"
#include "options.h"
#include "overmap/overmapbuffer.h"
#include "overmap/overmapbuffer_registry.h"
#include "player_helpers.h"
#include "rng.h"
#include "type_id.h"
#include "world.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <fstream>
#include <functional>
#include <future>
#include <limits>
#include <map>
#include <nlohmann/json.hpp>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#if !defined(_WIN32)
#    include <csignal>
#    include <fcntl.h>
#    include <unistd.h>
#endif

namespace {
using namespace engine_client;

auto rpc(const std::string& method, const std::string& params, const std::string& id = "1")
    -> std::string {
    return R"({"jsonrpc":"2.0","method":")" + method + R"(","params":)" + params
         + (id.empty() ? "" : R"(,"id":)" + id) + "}\n";
}
const auto subscribe = rpc("bn.subscribe", "{}", "2");
const auto hello =
    rpc("bn.hello", R"({"versions":["0.3"],"client":{"name":"test","version":"1"}})", "1");
/// The requests of `texts` as one JSON-RPC batch frame.
auto batch_of(const std::vector<std::string>& texts) -> std::string {
    auto frame = std::string{"["};
    for (const auto& text : texts) {
        frame += (frame.size() > 1 ? "," : "") + text.substr(0, text.find_last_not_of('\n') + 1);
    }
    return frame + "]\n";
}

auto contains(const std::string& text, const std::string& part) -> bool {
    return text.find(part) != std::string::npos;
}
auto index_of(const std::string& text, const std::string& part) -> std::size_t {
    return text.find(part);
}

auto count_of(const std::string& text, const std::string& part) -> std::size_t {
    auto count = std::size_t{0};
    for (auto at = text.find(part); at != std::string::npos; at = text.find(part, at + 1)) {
        ++count;
    }
    return count;
}
auto hello_with(const std::string& delivery) -> std::string {
    return rpc(
        "bn.hello",
        R"({"versions":["0.3"],"client":{"name":"test","version":"1"},"delivery":)" + delivery
            + "}",
        "1");
}

auto world_cell(const int x) -> cell {
    return {
        .at = {.x = x},
        .facts = cell_facts{
            .terrain = look{.kind = "terrain", .id = "t_dirt", .glyph = ".", .color = "brown"}}};
}
auto known_cells = std::vector<int>{1, 2};
auto declared_viewport = std::vector<std::pair<int, int>>{};
auto forgotten_viewports = 0;
auto with_avatar = true;
/// Where the test world puts the avatar; a step moves it by changing this.
auto avatar_x = 0;
auto capture_test_world() -> world_state {
    auto result = world_state{};
    result.coverage = bounds{.min = {.x = 0, .y = -5, .z = 0}, .max = {.x = 1000, .y = 5, .z = 0}};
    for (const auto x : known_cells) { result.cells[{.x = x}] = world_cell(x); }
    if (!declared_viewport.empty()) {
        const auto [cols, rows] = declared_viewport.back();
        result.view =
            bounds{.min = {.x = 0, .y = 0, .z = 0}, .max = {.x = cols - 1, .y = rows - 1, .z = 0}};
    }
    if (with_avatar) {
        result.avatar = avatar_value{.id = "e:avatar", .at = {.x = avatar_x}, .name = "Ada"};
    }
    return result;
}

struct input_boundary {
    input_context context{"YESNO"};
    game_client::input_context_scope input{context, "YESNO"};
    game_client::interaction_scope interaction{
        context, [] {
            return game_client::interaction_snapshot{
                .kind = game_client::interaction_kind::choices,
                .allow_cancel = true,
                .choices =
                    {{.id = "choice:yes", .label = "Yes"}, {.id = "choice:no", .label = "No"}},
            };
        }};
    input_boundary() {
        context.register_action("YES");
        game_client::begin_input_boundary();
    }
};

struct fixture {
    session authority;
    /// The wall clock that paces activity publication; frozen, so every step is published.
    std::function<auto()->std::chrono::steady_clock::time_point> clock = [] {
        return std::chrono::steady_clock::time_point{};
    };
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
        {.authority = &authority,
         .resize_viewport =
             [](const int cols, const int rows) { declared_viewport.push_back({cols, rows}); },
         .forget_viewport = [] { ++forgotten_viewports; },
         .now = [this] { return clock(); }}};
    /// Reads what the authority publishes, as a connection of its own would.
    engine_client::push_reader tap = authority.open_push();
    fixture() {
        known_cells = {1, 2};
        declared_viewport.clear();
        forgotten_viewports = 0;
        with_avatar = true;
        avatar_x = 0;
        authority.set_world_capture(&capture_test_world);
    }
    ~fixture() { presentation::collect(false); }
    /// Feed `text`, then stop at the next native input. Ending without queued input ends the
    /// server for good, so every step but the last must submit a command.
    auto pump(const std::string& text) -> bool {
        auto input = std::istringstream{text};
        return server.pump_until_input({.in = input, .out = output, .err = errors});
    }
    auto submit_text(const std::string& operation) -> std::string {
        const auto current = authority.current();
        REQUIRE(current);
        return rpc(
            "bn.command.submit",
            R"({"epoch":")" + authority.epoch() + R"(","expect":{"revision":")"
                + std::to_string(current->at.revision) + R"(","boundary_id":")"
                + current->value.interaction.id + R"("},"operation":)" + operation + "}",
            "3");
    }
    /// Serve each line of `text` as one request while an activity runs; the server stays alive.
    auto poll(const std::string& text) -> void {
        auto input = std::istringstream{text};
        for (auto lines = count_of(text, "\n"); lines > 0; --lines) {
            REQUIRE(server.poll_input(input, output, errors));
        }
    }
    /// One activity step: the world changes and the engine publishes it without any input boundary.
    auto step() -> void {
        known_cells.push_back(static_cast<int>(known_cells.size()) + 1);
        REQUIRE(server.publish_step(output));
    }
    /// A new native boundary, published before the next step reads its requests.
    auto next_boundary() -> void {
        game_client::begin_input_boundary();
        REQUIRE(authority.publish_boundary());
    }
    auto command_id(const std::string& text) -> std::string {
        const auto at = text.find(R"("command_id":")");
        REQUIRE(at != std::string::npos);
        return text.substr(at + 14, text.find('"', at + 14) - at - 14);
    }
    /// Deliver the queued input as the native backend would, then reach the next boundary.
    auto run_native_input() -> void {
        REQUIRE(queued.size() == 1);
        const auto native = game_client::resolve_input_command(queued.front(), point{80, 24});
        REQUIRE(native);
        authority.delivered(*native);
        queued.clear();
        game_client::begin_input_boundary();
    }
};
} // namespace

TEST_CASE("hello is required and checks the version", "[engine_client_server]") {
    auto boundary = input_boundary{};
    auto test = fixture{};
    test.pump(
        rpc("bn.subscribe", "{}", "1")
        + rpc("bn.hello", R"({"versions":["0.9"],"client":{"name":"t","version":"1"}})", "2")
        // "1.0" is reserved for the finished protocol; the engine offers "0.3".
        + rpc("bn.hello", R"({"versions":["1.0"],"client":{"name":"t","version":"1"}})", "3")
        + hello);
    const auto out = test.output.str();
    CHECK(count_of(out, R"("kind":"negotiation_failed","message":")") == 3);
    CHECK(contains(out, R"("action":"hello")"));
    CHECK(index_of(out, R"("id":1)") < index_of(out, R"("id":2)"));
    CHECK(contains(out, R"("version":"0.3")"));
    CHECK(contains(out, R"("epoch":")" + test.authority.epoch()));
}

TEST_CASE(
    "hello may declare the map viewport and bn.viewport resizes it", "[engine_client_server]") {
    auto boundary = input_boundary{};
    auto test = fixture{};
    const auto declare = [](const std::string& view) {
        return rpc(
            "bn.hello",
            R"({"versions":["0.3"],"client":{"name":"t","version":"1"},"viewport":)" + view + "}",
            "1");
    };
    SECTION("a hello without a viewport leaves the terminal alone") {
        test.pump(hello);
        CHECK(declared_viewport.empty());
    }
    SECTION("a client without a viewport does not take over that of the one before") {
        // One pump: a pump that ends without queued input ends the server.
        test.pump(declare(R"({"cols":40,"rows":25})") + subscribe + hello);
        CHECK(declared_viewport.size() == 1);
        CHECK(forgotten_viewports == 1);
    }
    SECTION("a declared viewport reaches the host once and shapes the next published view") {
        test.pump(declare(R"({"cols":40,"rows":25})") + subscribe);
        CHECK(declared_viewport == std::vector<std::pair<int, int>>{{40, 25}});
        test.next_boundary();
        CHECK(forgotten_viewports == 0);
        CHECK(test.authority.current()->value.world.view->max == position{.x = 39, .y = 24});
    }
    SECTION("an invalid viewport is rejected without resizing") {
        test.pump(
            declare(R"({"cols":0,"rows":25})") + declare(R"({"cols":40})")
            + declare(R"({"cols":513,"rows":25})") + declare(R"({"cols":40,"rows":25,"extra":1})"));
        CHECK(declared_viewport.empty());
        CHECK(contains(test.output.str(), R"("code":-32602)"));
    }
    SECTION("bn.viewport resizes and publishes the new view as one event") {
        test.pump(
            declare(R"({"cols":40,"rows":25})") + subscribe
            + rpc("bn.viewport", R"({"cols":60,"rows":30})", "5"));
        CHECK(declared_viewport == std::vector<std::pair<int, int>>{{40, 25}, {60, 30}});
        const auto out = test.output.str();
        CHECK(contains(out, R"("id":5,"result":{})"));
        CHECK(test.authority.current()->value.world.view->max == position{.x = 59, .y = 29});
        CHECK(contains(
            out,
            R"("changes":{"view":{"min":{"dim":"","x":0,"y":0,"z":0},"max":{"dim":"","x":59,"y":29,"z":0}}})"));
    }
    SECTION("bn.viewport needs a hello first") {
        test.pump(rpc("bn.viewport", R"({"cols":60,"rows":30})", "5"));
        CHECK(declared_viewport.empty());
        CHECK(contains(test.output.str(), R"("kind":"negotiation_failed")"));
    }
}

TEST_CASE("subscribe answers first and then sends the cell parts", "[engine_client_server]") {
    auto boundary = input_boundary{};
    auto test = fixture{};
    known_cells.clear();
    for (auto x = 0; x < static_cast<int>(cells_per_part) + 3; ++x) { known_cells.push_back(x); }
    test.pump(hello + subscribe);
    const auto out = test.output.str();
    const auto response = index_of(out, R"("id":2)");
    const auto first = index_of(out, R"("method":"bn.snapshot.part")");
    REQUIRE(response != std::string::npos);
    REQUIRE(first != std::string::npos);
    CHECK(response < first);
    CHECK(contains(out, R"("parts":2)"));
    CHECK(contains(out, R"("index":0,"last":false)"));
    CHECK(contains(out, R"("index":1,"last":true)"));
    CHECK(contains(
        out,
        R"("at":{"epoch":")" + test.authority.epoch() + R"(","sequence":"0","revision":"0"})"));
}

TEST_CASE("subscribing twice changes neither the clock nor the game", "[engine_client_server]") {
    auto boundary = input_boundary{};
    auto test = fixture{};
    REQUIRE(test.authority.publish_boundary());
    const auto before = test.authority.at();
    const auto rng = rng_get_engine();
    const auto actor = [] {
        auto output = std::ostringstream{};
        auto json = JsonOut{output};
        get_avatar().serialize(json);
        return output.str();
    };
    const auto actor_before = actor();
    test.pump(hello + subscribe + subscribe);
    CHECK(test.authority.at() == before);
    CHECK(rng_get_engine() == rng);
    CHECK(actor() == actor_before);
}

TEST_CASE("a command streams its stages around its events", "[engine_client_server]") {
    auto boundary = input_boundary{};
    auto test = fixture{};
    REQUIRE(test.authority.publish_boundary());
    REQUIRE(test.pump(
        hello + subscribe + test.submit_text(R"({"kind":"choose","choice_id":"choice:yes"})")));
    CHECK(contains(test.output.str(), R"("stage":"received")"));
    CHECK(contains(test.output.str(), R"("method":"bn.command")"));
    CHECK(contains(test.output.str(), R"("stage":"validated")"));
    CHECK_FALSE(contains(test.output.str(), "executing"));

    test.run_native_input();
    known_cells.push_back(3); // the world changes while the input runs
    test.output.str("");
    CHECK_FALSE(test.pump(""));
    const auto out = test.output.str();
    const auto executing = index_of(out, R"("stage":"executing")");
    const auto events = index_of(out, R"("method":"bn.events")");
    const auto completed = index_of(out, R"("stage":"completed")");
    REQUIRE(executing != std::string::npos);
    REQUIRE(events != std::string::npos);
    REQUIRE(completed != std::string::npos);
    CHECK(executing < events);
    CHECK(events < completed);
    CHECK(contains(out, R"("type":"cells.seen")"));
    CHECK(contains(out, R"("command":"command)"));
    const auto now = test.authority.at();
    REQUIRE(now);
    CHECK(now->sequence == 1);
    CHECK(contains(out, R"("at":{"epoch":")" + now->epoch + R"(","sequence":"1","revision":"1"})"));
}

/// A list may show a row by another id than its loop uses: one the loop does not know, or one that
/// is the loop's id of another row. The server resolves a command twice, to accept it and to wake
/// the native read, and the shown id must reach the game as the native id of its own row both
/// times.
TEST_CASE("a row is chosen by its shown id through the server", "[engine_client_server]") {
    auto context = input_context{"YESNO"};
    const auto input = game_client::input_context_scope{context, "YESNO"};
    const auto choice = [](const std::string& id, const std::string& shown) {
        return game_client::
            interaction_choice{.id = id, .label = shown, .available_count = 5, .identity = shown};
    };
    const auto interaction = game_client::interaction_scope{
        context, [&] {
            return game_client::interaction_snapshot{
                .kind = game_client::interaction_kind::choices,
                .allow_set_count = true,
                .choices = {choice("entry:0", "entry:1"), choice("entry:1", "entry:0"),
                            choice("entry:2", "option:NO")}};
        }};
    game_client::begin_input_boundary();
    auto test = fixture{};
    REQUIRE(test.authority.publish_boundary());
    const auto [shown, native_id] = GENERATE(
        table<std::string, std::string>({{"entry:0", "entry:1"}, {"option:NO", "entry:2"}}));
    const auto operation = GENERATE(
        as<std::string>{}, R"({"kind":"choose","choice_id":")",
        R"({"kind":"set_count","count":2,"choice_id":")",
        R"({"kind":"invoke","affordance_id":"bn:choose:list:choices","args":{"row":")");
    CAPTURE(operation, shown);
    const auto end = operation.contains("args") ? "\"}}" : "\"}";
    REQUIRE(test.pump(hello + test.submit_text(operation + shown + end)));
    REQUIRE(test.queued.size() == 1);
    const auto native = game_client::resolve_input_command(test.queued.front(), point{80, 24});
    REQUIRE(native);
    const auto event = test.authority.delivered(*native);
    REQUIRE(event.interaction);
    CHECK(event.interaction->target_id == native_id);
}

TEST_CASE(
    "a stale submit is rejected with its reason and delivers nothing", "[engine_client_server]") {
    auto boundary = input_boundary{};
    auto test = fixture{};
    REQUIRE(test.authority.publish_boundary());
    const auto stale = rpc(
        "bn.command.submit",
        R"({"epoch":")" + test.authority.epoch()
            + R"(","expect":{"revision":"99","boundary_id":"boundary:old"},"operation":{"kind":"cancel"}})",
        "3");
    const auto other = rpc(
        "bn.command.submit",
        R"({"epoch":"epoch:other","expect":{"revision":"0","boundary_id":"b"},"operation":{"kind":"cancel"}})",
        "4");
    CHECK_FALSE(test.pump(hello + subscribe + stale + other));
    CHECK(test.queued.empty());
    CHECK(contains(test.output.str(),
                   R"("stage":"rejected","stage_text":"Refused.","error":"stale_revision")"));
    CHECK(contains(test.output.str(), R"("kind":"stale_epoch")"));
}

TEST_CASE("bn.command.result recovers a lost notification", "[engine_client_server]") {
    auto boundary = input_boundary{};
    auto test = fixture{};
    REQUIRE(test.authority.publish_boundary());
    REQUIRE(test.pump(hello + test.submit_text(R"({"kind":"choose","choice_id":"choice:yes"})")));
    const auto id = test.command_id(test.output.str());
    CHECK(contains(test.output.str(), R"("stage":"received")"));
    test.run_native_input();
    test.output.str("");
    const auto query = [&](const std::string& command, const std::string& n) {
        return rpc(
            "bn.command.result",
            R"({"epoch":")" + test.authority.epoch() + R"(","command_id":")" + command + R"("})",
            n);
    };
    CHECK_FALSE(test.pump(query(id, "9") + query("c:unknown", "10")));
    CHECK(contains(test.output.str(), R"("stage":"completed")")); // the answer, not a push
    CHECK(contains(test.output.str(), R"("kind":"unknown_command")"));
    CHECK_FALSE(contains(test.output.str(), R"("method":"bn.command")"));
}

TEST_CASE(
    "world replacement sends one resync and silences the stale stream", "[engine_client_server]") {
    auto boundary = input_boundary{};
    auto test = fixture{};
    REQUIRE(test.authority.publish_boundary());
    REQUIRE(test.pump(
        hello + subscribe + test.submit_text(R"({"kind":"choose","choice_id":"choice:yes"})")));
    const auto old_epoch = test.authority.epoch();
    const auto lost_after = test.authority.at()->sequence;
    test.queued.clear();
    test.authority.replace_world();
    test.next_boundary(); // new epoch, first publication has no event
    known_cells.push_back(3);
    test.next_boundary(); // an event of the new epoch the client never subscribed to
    CHECK(test.authority.epoch() != old_epoch);
    REQUIRE(test.authority.at()->sequence == 1);
    test.output.str("");
    REQUIRE(
        test.pump(subscribe + test.submit_text(R"({"kind":"choose","choice_id":"choice:yes"})")));
    const auto out = test.output.str();
    const auto interrupted =
        index_of(out, R"("stage":"interrupted","stage_text":"Interrupted.","error":"stale_epoch")");
    const auto resync = index_of(out, R"("method":"bn.resync")");
    REQUIRE(interrupted != std::string::npos);
    REQUIRE(resync != std::string::npos);
    CHECK(interrupted < resync);
    CHECK(
        contains(out, R"("reason":"world_replaced","lost_after":")" + std::to_string(lost_after)));
    CHECK(contains(out, R"("epoch":")" + old_epoch));
    CHECK_FALSE(contains(out, "bn.events"));
    CHECK(index_of(out, R"("sequence":"1","revision":"1")") != std::string::npos); // the new
                                                                                   // snapshot
}


TEST_CASE("a hello is answered with the locale", "[engine_client_server]") {
    auto boundary = input_boundary{};
    auto test = fixture{};
    SECTION("the locale is answered") {
        test.pump(hello);
        const auto out = test.output.str();
        CHECK(contains(out, R"("version":"0.3")"));
        CHECK(contains(out, R"("locale":")"));
        CHECK_FALSE(contains(out, R"("schema")"));
        CHECK(contains(out, R"("engine_locale":")"));
        CHECK(contains(out, R"("screen_queue":8)"));
    }
    SECTION("a 0.2 hello is refused with negotiation_failed, and negotiates nothing") {
        test.pump(
            rpc("bn.hello", R"({"versions":["0.2"],"client":{"name":"t","version":"1"}})", "5")
            + rpc("bn.subscribe", "{}", "7"));
        const auto out = test.output.str();
        CHECK(count_of(out, R"("kind":"negotiation_failed")") == 2);
        CHECK(contains(out, R"("action":"hello")"));
        CHECK_FALSE(contains(out, R"("version":"0.)"));
    }
    SECTION("a refused hello negotiates nothing, and a hello after it is served") {
        test.pump(
            rpc("bn.hello", R"({"versions":["0.1"],"client":{"name":"t","version":"1"}})", "5")
            + rpc("bn.subscribe", "{}", "7") + hello + subscribe);
        const auto out = test.output.str();
        CHECK(index_of(out, R"("id":7,"error")") != std::string::npos);
        CHECK(contains(out, R"("version":"0.3")"));
    }
    SECTION("a schema member is ignored") {
        test.pump(rpc(
            "bn.hello",
            R"({"versions":["0.3"],"client":{"name":"t","version":"1"},"schema":"sha256:0123456789abcdef"})",
            "1"));
        CHECK(contains(test.output.str(), R"("version":"0.3")"));
        CHECK_FALSE(contains(test.output.str(), R"("schema")"));
    }
    SECTION("a client that also offers 0.3.1 gets it") {
        const auto cleanup = on_out_of_scope([]() { set_alike_cells(false); });
        test.pump(
            rpc("bn.hello", R"({"versions":["0.3.1","0.3"],"client":{"name":"t","version":"1"}})",
                "1"));
        CHECK(contains(test.output.str(), R"("version":"0.3.1")"));
    }
    SECTION("0.3.1 alone is refused") {
        test.pump(
            rpc("bn.hello", R"({"versions":["0.3.1"],"client":{"name":"t","version":"1"}})", "1"));
        CHECK(contains(test.output.str(), R"("kind":"negotiation_failed")"));
    }
    SECTION("capabilities carry what the loose members do") {
        test.pump(rpc(
            "bn.hello",
            R"({"versions":["0.3"],"client":{"name":"t","version":"1"},"capabilities":{"viewport":{"cols":40,"rows":25},"delivery":{"credits":4}}})",
            "1"));
        CHECK(declared_viewport == std::vector<std::pair<int, int>>{{40, 25}});
        CHECK(contains(test.output.str(), R"("delivery":{"credits":4)"));
    }
}

TEST_CASE("a connection reads the stack of a boundary", "[engine_client_server]") {
    auto boundary = input_boundary{};
    auto test = fixture{};
    REQUIRE(test.authority.publish_boundary());
    const auto stack = R"("stack":[{"screen_id":")";
    const auto connect = [&](const std::string& greeting) {
        REQUIRE(test.pump(
            greeting + subscribe
            + test.submit_text(R"({"kind":"choose","choice_id":"choice:yes"})")));
        return test.output.str();
    };
    SECTION("snapshot and events") {
        const auto snapshot = connect(hello);
        CHECK(contains(snapshot, stack));
        test.run_native_input();
        known_cells.push_back(3);
        test.output.str("");
        CHECK_FALSE(test.pump(""));
        const auto events = test.output.str();
        REQUIRE(contains(events, R"("method":"bn.events")"));
        CHECK(contains(events, stack));
    }
}

TEST_CASE("a list of the top screen is paged by component", "[engine_client_server]") {
    auto boundary = input_boundary{};
    auto test = fixture{};
    REQUIRE(test.authority.publish_boundary());
    const auto before = test.authority.at();
    const auto id = test.authority.current()->value.interaction.id;
    const auto rows = [&](const std::string& component, const std::string& n) {
        return rpc(
            "bn.interaction.choices",
            R"({"epoch":")" + test.authority.epoch() + R"(","boundary_id":")" + id
                + R"(","offset":1,"limit":5,"component_id":")" + component + R"("})",
            n);
    };
    SECTION("rows from the offset and the whole total") {
        test.pump(hello + rows("list:choices", "6"));
        const auto out = test.output.str();
        CHECK(contains(out, R"("component_id":"list:choices","total":2,"rows":[)"));
        CHECK(contains(out, R"("id":"choice:no")"));
        CHECK_FALSE(contains(out, R"("id":"choice:yes")"));
        CHECK(test.authority.at() == before);
    }
    SECTION("a component the screen does not hold is validation_failed") {
        test.pump(hello + rows("list:missing", "6"));
        CHECK(contains(test.output.str(), R"("kind":"validation_failed")"));
    }
    SECTION("a boundary that has passed is stale") {
        test.pump(
            hello
            + rpc(
                "bn.interaction.choices",
                R"({"epoch":")" + test.authority.epoch()
                    + R"(","boundary_id":"boundary:old","offset":0,"limit":5,"component_id":"list:choices"})",
                "6"));
        CHECK(contains(test.output.str(), R"("kind":"stale_boundary")"));
    }
}

TEST_CASE("an invoke runs an affordance of the top screen", "[engine_client_server]") {
    auto boundary = input_boundary{};
    auto screen = std::optional<screen_scope>{};
    screen.emplace(boundary.context, "test");
    auto test = fixture{};
    REQUIRE(test.authority.publish_boundary());
    const auto screen_id = top_screen(*test.authority.boundary()).screen_id;
    const auto invoke = [&](const std::string& n, const std::string& expect = {}) {
        return rpc(
            "bn.command.submit",
            R"({"epoch":")" + test.authority.epoch() + R"(","expect":)"
                + (expect.empty() ? R"({"screen_id":")" + screen_id + R"("})" : expect)
                + R"(,"operation":{"kind":"invoke","affordance_id":"YES"}})",
            n);
    };
    SECTION("a registered action completes at the next boundary") {
        REQUIRE(test.pump(hello + subscribe + invoke("3")));
        CHECK(contains(test.output.str(), R"("stage":"received")"));
        CHECK(contains(test.output.str(), R"("stage":"validated")"));
        test.run_native_input();
        test.output.str("");
        CHECK_FALSE(test.pump(""));
        CHECK(contains(test.output.str(), R"("stage":"executing")"));
        CHECK(contains(test.output.str(), R"("stage":"completed")"));
    }
    SECTION("a screen that is not on top is stale_screen and delivers nothing") {
        CHECK_FALSE(test.pump(hello + subscribe + invoke("3", R"({"screen_id":"screen:closed"})")));
        CHECK(test.queued.empty());
        CHECK(contains(test.output.str(),
                       R"("stage":"rejected","stage_text":"Refused.","error":"stale_screen")"));
    }
    SECTION("an affordance the screen does not offer is unknown_affordance") {
        CHECK_FALSE(test.pump(
            hello + subscribe
            + rpc("bn.command.submit",
                  R"({"epoch":")" + test.authority.epoch() + R"(","expect":{"screen_id":")"
                      + screen_id
                      + R"("},"operation":{"kind":"invoke","affordance_id":"bn:nothing"}})",
                  "3")));
        CHECK(test.queued.empty());
        CHECK(
            contains(test.output.str(),
                     R"("stage":"rejected","stage_text":"Refused.","error":"unknown_affordance")"));
    }
    SECTION("a boundary expectation for an affordance that expects a screen is invalid_arguments") {
        const auto current = test.authority.current();
        REQUIRE(current);
        CHECK_FALSE(test.pump(
            hello + subscribe
            + invoke("3",
                     R"({"boundary_id":")" + current->value.interaction.id + R"(","revision":")"
                         + std::to_string(current->at.revision) + R"("})")));
        CHECK(test.queued.empty());
        CHECK(
            contains(test.output.str(),
                     R"("stage":"rejected","stage_text":"Refused.","error":"invalid_arguments")"));
    }
}

TEST_CASE("screen-scoped invokes queue behind the running command", "[engine_client_server]") {
    auto boundary = input_boundary{};
    auto screen = std::optional<screen_scope>{};
    screen.emplace(boundary.context, "test");
    auto test = fixture{};
    REQUIRE(test.authority.publish_boundary());
    const auto screen_id = top_screen(*test.authority.boundary()).screen_id;
    const auto yes = [&](const std::string& n) {
        return rpc(
            "bn.command.submit",
            R"({"epoch":")" + test.authority.epoch() + R"(","expect":{"screen_id":")" + screen_id
                + R"("},"operation":{"kind":"invoke","affordance_id":"YES"}})",
            n);
    };
    SECTION("a held key: five in one frame all complete, one at a time") {
        REQUIRE(test.pump(
            hello + subscribe + batch_of({yes("3"), yes("4"), yes("5"), yes("6"), yes("7")})));
        // Five receipts, and only the first is running.
        CHECK(count_of(test.output.str(), R"("stage":"received")") == 5);
        CHECK(count_of(test.output.str(), R"("stage":"validated")") == 1);
        for (auto done = 1; done < 5; ++done) {
            test.run_native_input();
            REQUIRE(test.pump(""));
            CHECK(count_of(test.output.str(), R"("stage":"completed")") == done);
            CHECK(count_of(test.output.str(), R"("stage":"validated")") == done + 1);
        }
        test.run_native_input();
        CHECK_FALSE(test.pump(""));
        CHECK(count_of(test.output.str(), R"("stage":"completed")") == 5);
        CHECK_FALSE(contains(test.output.str(), R"("stage":"rejected")"));
    }
    SECTION("the queue holds eight behind the running command") {
        auto frame = std::vector<std::string>{};
        for (auto n = 0; n < 10; ++n) { frame.push_back(yes(std::to_string(10 + n))); }
        REQUIRE(test.pump(hello + subscribe + batch_of(frame)));
        // One running, eight waiting; the tenth is busy.
        CHECK(count_of(test.output.str(), R"("stage":"received")") == 9);
        CHECK(count_of(test.output.str(), R"("kind":"command_busy")") == 1);
    }
    SECTION("a boundary-scoped command is busy while one runs") {
        REQUIRE(test.pump(
            hello + subscribe + batch_of({yes("3"), test.submit_text(R"({"kind":"cancel"})")})));
        CHECK(count_of(test.output.str(), R"("stage":"received")") == 1);
        CHECK(contains(test.output.str(), R"("kind":"command_busy")"));
    }
    SECTION("a burst aimed at a screen that closed is stale_screen for every key after the first") {
        REQUIRE(test.pump(hello + subscribe + batch_of({yes("3"), yes("4"), yes("5")})));
        test.run_native_input();
        // The first key closed the popup; another screen is on top now.
        screen.reset();
        screen.emplace(boundary.context, "test");
        CHECK_FALSE(test.pump(""));
        const auto out = test.output.str();
        CHECK(count_of(out, R"("stage":"completed")") == 1);
        CHECK(count_of(out, R"("stage":"rejected","stage_text":"Refused.","error":"stale_screen")")
              == 2);
        CHECK(test.queued.empty());
    }
    SECTION("a world replacement interrupts what waits") {
        REQUIRE(test.pump(hello + subscribe + batch_of({yes("3"), yes("4"), yes("5")})));
        test.queued.clear();
        test.output.str("");
        test.authority.replace_world();
        test.next_boundary();
        CHECK_FALSE(test.pump(""));
        CHECK(count_of(test.output.str(),
                       R"("stage":"interrupted","stage_text":"Interrupted.","error":"stale_epoch")")
              == 3);
    }
}

TEST_CASE(
    "an invoke queued for a drawn screen is stale_screen once another of its kind opens",
    "[engine_client_server]") {
    /// A native view that reads input without a screen scope, so the engine draws it.
    struct drawn_screen {
        input_context context{"YESNO"};
        game_client::input_context_scope input{context, "YESNO"};
        drawn_screen() {
            context.register_action("YES");
            game_client::begin_input_boundary();
        }
    };
    auto screen = std::optional<drawn_screen>{};
    screen.emplace();
    auto test = fixture{};
    REQUIRE(test.authority.publish_boundary());
    const auto screen_id = top_screen(*test.authority.boundary()).screen_id;
    const auto yes = [&](const std::string& n) {
        return rpc(
            "bn.command.submit",
            R"({"epoch":")" + test.authority.epoch() + R"(","expect":{"screen_id":")" + screen_id
                + R"("},"operation":{"kind":"invoke","affordance_id":"YES"}})",
            n);
    };
    REQUIRE(test.pump(hello + subscribe + batch_of({yes("3"), yes("4")})));
    test.run_native_input();
    // The first key closed the view; a new one of the same category reads input now.
    screen.reset();
    screen.emplace();
    CHECK_FALSE(test.pump(""));
    const auto out = test.output.str();
    CHECK(count_of(out, R"("stage":"completed")") == 1);
    CHECK(
        count_of(out, R"("stage":"rejected","stage_text":"Refused.","error":"stale_screen")") == 1);
    CHECK(test.queued.empty());
}

namespace {
/// The map is the top screen: a running game whose input context is the map's, with a move action.
struct map_boundary {
    bool was_running = game_session::running();
    input_context context{"DEFAULTMODE"};
    game_client::input_context_scope input{context, "DEFAULTMODE"};
    map_boundary() {
        game_session::set_running(true);
        context.register_action("UP");
        game_client::begin_input_boundary();
    }
    ~map_boundary() { game_session::set_running(was_running); }
};

/// A controller that holds a key, reading its requests from a stream it can ask about, and the
/// steps the game takes for it: one native input per prompt.
struct held_walk {
    fixture test;
    std::stringstream in;
    int steps = 0;
    bn::mcp::engine_server server{
        {
            .submit = [this](const auto& input) { return test.queued = input, true; },
            .has_input = [this] { return !test.queued.empty(); },
            .wait_input = [this](int) { return in.rdbuf()->in_avail() > 0; },
        },
        {.authority = &test.authority,
         .now = [] { return std::chrono::steady_clock::time_point{}; }}};
    auto map_id() -> std::string { return "screen:map:" + test.authority.epoch(); }
    auto frame(const std::string& method, const std::string& params, const std::string& id = "5")
        -> std::string {
        return rpc(method, params, id);
    }
    auto hold(
        const std::string& affordance = "UP", const std::string& screen = {},
        const std::string& id = "5") -> std::string {
        return frame(
            "bn.hold",
            R"({"epoch":")" + test.authority.epoch() + R"(","screen_id":")"
                + (screen.empty() ? map_id() : screen) + R"(","affordance_id":")" + affordance
                + R"("})",
            id);
    }
    auto release(const std::string& id = "6") -> std::string {
        return frame("bn.release", "{}", id);
    }
    /// Reaches the next prompt; true when the game was given a step to take there.
    auto prompt() -> bool {
        return server.pump_until_input({.in = in, .out = test.output, .err = test.errors});
    }
    /// The game takes the step it was given: the avatar moves one square east.
    auto take_step(const bool moves = true) -> void {
        REQUIRE(test.queued.size() == 1);
        CHECK(test.queued.front().action == "UP");
        test.run_native_input();
        ++steps;
        if (moves) { ++avatar_x; }
    }
};
} // namespace

/// Orders reach a real follower and the published map shows the same destination as the RPC.
TEST_CASE("squad orders publish follower waypoints", "[mcp][engine_client][engine_client_server]") {
    clear_map();
    const auto avatar_start = get_avatar().abs_pos();
    const auto center = tripoint_bub_ms{60, 60, 0};
    get_avatar().setpos(map_local_to_abs(g->m, center));
    const auto start = center + tripoint_east;
    const auto goal = start + tripoint_east;
    auto& follower = spawn_npc(start, "test_talker");
    const auto id = follower.getID();
    g->add_npc_follower(id);
    follower.set_attitude(NPCATT_FOLLOW);
    follower.set_fac(faction_id("your_followers"));
    const auto cleanup = on_out_of_scope([&] {
        g->remove_npc_follower(id);
        clear_npcs();
        get_avatar().setpos(avatar_start);
    });
    const auto boundary = map_boundary{};
    auto test = fixture{};
    using json = nlohmann::json;
    const auto abs_goal = map_local_to_abs(g->m, goal);
    const auto target = json{
        {"x", abs_goal.x()},
        {"y", abs_goal.y()},
        {"z", abs_goal.z()},
        {"dim", g->m.get_bound_dimension().str()},
    };
    const auto order = json{
        {"npc_id", id.get_value()},
        {"priorities", {{"haul", 4}}},
        {"orders", json::array({{{"guard_at", target}}})},
    };
    test.pump(
        hello + rpc("exp.squad.order", order.dump(), "3") + rpc("exp.squad.status", "{}", "4")
        + rpc("exp.squad.step", "{}", "5"));
    auto replies = json::object();
    auto lines = std::istringstream{test.output.str()};
    for (auto line = std::string{}; std::getline(lines, line);) {
        const auto frame = json::parse(line);
        if (frame.contains("id")) { replies[frame.at("id").dump()] = frame; }
    }
    CHECK(replies.at("1").at("result").at("capabilities").at("squad") == true);
    CHECK(replies.at("1").at("result").at("capabilities").at("squad_deploy") == true);
    REQUIRE(replies.at("3").at("result").at("members").size() == 1);
    const auto& roster = replies.at("4").at("result").at("members");
    REQUIRE(roster.size() == 1);
    const auto& member = roster.front();
    CHECK(member.at("npc_id") == id.get_value());
    CHECK(member.at("current_task").is_null());
    CHECK(member.at("priorities").at("haul") == 2);
    CHECK(member.at("reason").at("kind") == "order");
    const auto& stepped_roster = replies.at("5").at("result").at("members");
    REQUIRE(stepped_roster.size() == 1);
    const auto& stepped = stepped_roster.front();
    CHECK(stepped.at("at") == target);
    CHECK(stepped.at("reason").at("kind") == "task");
    const auto state = test.authority.boundary();
    REQUIRE(state);
    const auto wire = json::parse(serialize_boundary(*state));
    const auto& waypoints = wire.at("stack").front().at("root").at("waypoints");
    REQUIRE(waypoints.size() == 1);
    const auto& plan = waypoints.front();
    CHECK(plan.at("actor") == stepped.at("actor"));
    CHECK(plan.at("from") == stepped.at("at"));
    CHECK(plan.at("color_hint") == "c_light_cyan");
    CHECK(plan.at("opacity") == 0.65);
    CHECK(plan.at("legs").front().at("to") == target);
    CHECK(plan.at("legs").front().at("label") == "Guard");
}

/// A squad step moves along the cached route even when normal AI would pause. Send each
/// order through the server and let the follower decide its own moves within one overmap tile.
TEST_CASE(
    "squad destinations work on ordinary NPC turns", "[mcp][engine_client][engine_client_server]") {
    clear_map();
    const auto avatar_start = get_avatar().abs_pos();
    const auto center = tripoint_bub_ms{60, 60, 0};
    get_avatar().setpos(map_local_to_abs(g->m, center));
    const auto start = center + tripoint_east;
    auto& follower = spawn_npc(start, "test_talker");
    const auto id = follower.getID();
    g->add_npc_follower(id);
    follower.set_attitude(NPCATT_FOLLOW);
    follower.set_fac(faction_id("your_followers"));
    const auto cleanup = on_out_of_scope([&] {
        g->remove_npc_follower(id);
        clear_npcs();
        get_avatar().setpos(avatar_start);
    });
    const auto boundary = map_boundary{};
    auto test = fixture{};
    using json = nlohmann::json;
    const auto goal = map_local_to_abs(g->m, start + tripoint_east + tripoint_east + tripoint_east);
    const auto target = json{
        {"x", goal.x()},
        {"y", goal.y()},
        {"z", goal.z()},
        {"dim", g->m.get_bound_dimension().str()},
    };
    const auto guard = GENERATE(false, true);
    if (!guard) { talk_function::assign_guard(follower); }
    const auto order = json{
        {"npc_id", id.get_value()},
        {"orders", json::array({{{guard ? "guard_at" : "move_to", target}}})},
    };
    test.pump(hello + rpc("exp.squad.order", order.dump(), "3"));
    REQUIRE(follower.is_guarding() == guard);
    REQUIRE(follower.path.size() >= 3);
    // The squad step button bypasses the normal AI. Exercise the same decisions as waiting.
    for (auto turn = 0; turn < 10 && follower.abs_pos() != goal; ++turn) {
        follower.set_moves(100);
        follower.move();
    }
    REQUIRE(follower.abs_pos() == goal);
    CHECK_FALSE(follower.goto_to_this_pos.has_value());
    if (guard) {
        follower.set_moves(100);
        follower.move();
        CHECK(follower.abs_pos() == goal);
    } else {
        CHECK(follower.is_following());
    }
}

namespace {
/// Two followers beside the avatar on an empty map, and a client that gives them orders. Each
/// request comes from a connection of its own, because a pump without queued input ends its server.
struct squad_scene {
    using json = nlohmann::json;
    tripoint_abs_ms avatar_start = get_avatar().abs_pos();
    tripoint_bub_ms center{60, 60, 0};
    map_boundary boundary;
    std::vector<npc*> members;
    json last_waypoints;

    squad_scene() {
        clear_map();
        get_avatar().setpos(map_local_to_abs(g->m, center));
        for (const auto& offset : {tripoint_east, tripoint_west}) {
            auto& member = spawn_npc(center + offset, "test_talker");
            g->add_npc_follower(member.getID());
            member.set_attitude(NPCATT_FOLLOW);
            member.set_fac(faction_id("your_followers"));
            members.push_back(&member);
        }
    }
    ~squad_scene() {
        for (const auto* member : members) { g->remove_npc_follower(member->getID()); }
        clear_npcs();
        clear_map();
        get_avatar().setpos(avatar_start);
    }
    auto ids() const -> json {
        auto result = json::array();
        for (const auto* member : members) { result.push_back(member->getID().get_value()); }
        return result;
    }
    auto place(const tripoint_bub_ms& at) const -> json {
        const auto abs = map_local_to_abs(g->m, at);
        return {{"x", abs.x()},
                {"y", abs.y()},
                {"z", abs.z()},
                {"dim", g->m.get_bound_dimension().str()}};
    }
    /// Sends `params`, with the current epoch and revision unless they are set, and gives the
    /// reply.
    auto send(json params, const std::string& method = "exp.squad.deploy") -> json {
        auto test = fixture{};
        REQUIRE(test.authority.publish_boundary());
        const auto at = test.authority.at();
        REQUIRE(at);
        if (method == "exp.squad.deploy") {
            if (!params.contains("epoch")) { params["epoch"] = at->epoch; }
            if (!params.contains("revision")) { params["revision"] = std::to_string(at->revision); }
        }
        test.pump(hello + rpc(method, params.dump(), "3"));
        const auto state = test.authority.boundary();
        REQUIRE(state);
        last_waypoints =
            json::parse(serialize_boundary(*state)).at("stack").front().at("root").at("waypoints");
        auto lines = std::istringstream{test.output.str()};
        for (auto line = std::string{}; std::getline(lines, line);) {
            auto frame = json::parse(line);
            if (frame.value("id", 0) == 3) { return frame; }
        }
        FAIL("no reply to " << method);
        return {};
    }
    auto deploy(const tripoint_bub_ms& at) -> json {
        return send({{"npc_ids", ids()}, {"action", "deploy"}, {"target", place(at)}});
    }
    auto release() -> json { return send({{"npc_ids", ids()}, {"action", "release"}}); }
    auto take_turns(const int count) -> void {
        for (auto turn = 0; turn < count; ++turn) {
            for (auto* member : members) {
                member->set_moves(100);
                member->move();
            }
        }
    }
    auto is_nobody_deployed() const -> bool {
        return std::ranges::none_of(members, [](const auto* member) {
            return squad_deploy::current(*member).has_value();
        });
    }
};
} // namespace

TEST_CASE(
    "holding keeps the exact square and reports unavailable followers", "[mcp][squad_deploy]") {
    auto scene = squad_scene{};
    auto& member = *scene.members.front();
    const auto id = member.getID().get_value();
    const auto here = member.abs_pos();
    const auto hold = nlohmann::json{{"action", "hold"}, {"npc_ids", {id}}};
    REQUIRE(scene.send(hold).contains("error"));
    scene.members.back()->goto_to_this_pos = here;
    const auto result = scene.send({{"action", "draft"}, {"npc_ids", {id}}});
    const auto& rows = result.at("result").at("members");
    REQUIRE(rows.size() == 2);
    for (const auto& row : rows) {
        CHECK(row.contains("draft_blocked") == (row.at("npc_id") != id));
    }
    scene.members.back()->goto_to_this_pos.reset();
    REQUIRE(scene.deploy(scene.center + point_rel_ms(5, 0)).contains("result"));
    const auto before = member.deployment->target;
    auto& other = *scene.members.back();
    const auto previous = other.deployment->target;
    other.deployment->target = here;
    const auto prior = member.deployment;
    member.deployment.reset();
    CHECK(squad_deploy::unavailable(member).has_value());
    member.deployment = prior;
    CHECK(scene.send(hold).contains("error"));
    CHECK(member.deployment->target == before);
    other.deployment->target = previous;
    g->m.ter_set(member.bub_pos(), ter_id("t_door_o"));
    REQUIRE(scene.send(hold).contains("result"));
    CHECK(member.deployment->target == here);
    CHECK(other.deployment->target == previous);
}

TEST_CASE("drafting in place disables autonomous movement until release", "[mcp][squad_deploy]") {
    auto scene = squad_scene{};
    auto& member = *scene.members.front();
    const auto id = member.getID().get_value();
    const auto start = member.abs_pos();
    const auto answer = scene.send({{"action", "draft"}, {"npc_ids", {id}}});
    INFO(answer.dump());
    REQUIRE(answer.contains("result"));
    REQUIRE(squad_deploy::current(member));
    CHECK(squad_deploy::current(member)->target == start);
    CHECK_FALSE(squad_deploy::current(*scene.members.back()));
    auto& other = *scene.members.back();
    const auto before = other.abs_pos();
    other.path = {other.bub_pos() + tripoint_west};
    scene.send(nlohmann::json::object(), "exp.squad.step");
    CHECK(other.abs_pos() == before);
    member.set_moves(100);
    member.move();
    CHECK(member.abs_pos() == start);
    CHECK(member.get_moves() <= 0);
    REQUIRE(scene.send({{"action", "release"}, {"npc_ids", {id}}}).contains("result"));
    CHECK_FALSE(squad_deploy::current(member));
}

TEST_CASE("drafted followers defend their post without a pursuit target", "[mcp][squad_deploy]") {
    auto scene = squad_scene{};
    auto& who = *scene.members.front();
    REQUIRE(scene.send({{"action", "draft"}, {"npc_ids", scene.ids()}}).contains("result"));
    const auto post = who.abs_pos();
    const auto avatar = get_avatar().abs_pos();
    auto& enemy = spawn_test_monster("mon_test_zombie", who.bub_pos() + tripoint_east);
    const auto health = enemy.get_hp();
    REQUIRE(who.sees(enemy));
    REQUIRE(who.attitude_to(enemy) == Attitude::A_HOSTILE);
    REQUIRE_FALSE(who.current_target());
    who.rules.set_flag(ally_rule::forbid_engage);
    who.set_moves(100);
    REQUIRE(squad_deploy::take_turn(who));
    CHECK(enemy.get_hp() == health);
    who.rules.clear_flag(ally_rule::forbid_engage);
    for (auto tick = 0; tick < 20 && enemy.get_hp() == health; ++tick) {
        who.set_moves(100);
        REQUIRE(squad_deploy::take_turn(who));
        REQUIRE(who.get_moves() < 100);
    }
    CHECK(enemy.get_hp() < health);
    CHECK(who.abs_pos() == post);
    CHECK(get_avatar().abs_pos() == avatar);
}

namespace {
/// Keep the shooter outside follow distance, with daylight and a clear line to the east.
struct firing_post: squad_scene {
    const time_point previous = calendar::turn;
    npc& who = *members.front();
    const tripoint_abs_ms post = get_avatar().abs_pos() + point_rel_ms(10, 0);
    const itype_id ammo{"shot_slug"};

    firing_post() {
        clear_character(who);
        who.setpos(post);
        who.set_skill_level(skill_id("gun"), 10);
        who.set_skill_level(skill_id("shotgun"), 10);
        who.set_primary_weapon(item::spawn("test_shotgun"));
        who.recoil = MAX_RECOIL;
        REQUIRE(send({{"action", "draft"}, {"npc_ids", ids()}}).contains("result"));
        REQUIRE(who.rules.has_flag(ally_rule::use_guns));
        set_time(calendar::turn_zero + 12_hours);
    }
    ~firing_post() { set_time(previous); }

    /// The client can recenter the map when it handles the draft order.
    auto target() const -> tripoint_bub_ms { return who.bub_pos() + point_rel_ms(6, 0); }

    auto zombie() const -> monster& {
        auto& enemy = spawn_test_monster("mon_test_zombie", target());
        REQUIRE(who.sees(enemy));
        REQUIRE(who.attitude_to(enemy) == Attitude::A_HOSTILE);
        return enemy;
    }

    auto until_hit(const Creature& enemy) -> void {
        const auto hp = enemy.get_hp();
        const auto rounds = who.primary_weapon().ammo_remaining();
        REQUIRE(rounds > 0);
        for (auto turn = 0; turn < 20 && enemy.get_hp() == hp; ++turn) {
            take_turns(1);
            REQUIRE(who.abs_pos() == post);
        }
        CHECK(who.primary_weapon().ammo_remaining() < rounds);
        CHECK(enemy.get_hp() < hp);
    }
};
} // namespace

/// Exercise npc::move from maximum recoil, including the turn spent aiming before a shot.
TEST_CASE("drafted gunners aim and fire from a distant post", "[mcp][squad_deploy]") {
    auto scene = firing_post{};
    auto& who = scene.who;
    who.primary_weapon().ammo_set(scene.ammo, 8);
    auto& enemy = scene.zombie();
    scene.take_turns(1);
    CHECK(who.abs_pos() == scene.post);
    CHECK(who.recoil < MAX_RECOIL);
    CHECK(who.primary_weapon().ammo_remaining() == 8);
    scene.until_hit(enemy);
}

/// A refusal must hold for long enough to aim and shoot. Lifting it must permit the same shot.
TEST_CASE("drafted gunners obey standing fire orders", "[mcp][squad_deploy]") {
    auto scene = firing_post{};
    auto& who = scene.who;
    who.primary_weapon().ammo_set(scene.ammo, 8);
    REQUIRE_FALSE(who.primary_weapon().is_silent());
    auto& enemy = scene.zombie();
    const auto rule =
        GENERATE(ally_rule::forbid_engage, ally_rule::use_guns, ally_rule::use_silent);
    CAPTURE(rule);
    REQUIRE(who.rules.has_flag(rule) == (rule == ally_rule::use_guns));
    who.rules.toggle_flag(rule);
    scene.take_turns(5);
    CHECK(who.abs_pos() == scene.post);
    CHECK(who.recoil == MAX_RECOIL);
    CHECK(who.primary_weapon().ammo_remaining() == 8);
    who.rules.toggle_flag(rule);
    scene.until_hit(enemy);
}

/// A direct turn has no fresh friends cache. Block a fully aimed shot with a live occupant.
TEST_CASE("drafted gunners hold fire across friends", "[mcp][squad_deploy]") {
    auto scene = firing_post{};
    auto& who = scene.who;
    who.primary_weapon().ammo_set(scene.ammo, 8);
    who.recoil = 0;
    const auto between = scene.post + point_rel_ms(3, 0);
    SECTION("clear line") {
        scene.zombie();
        who.set_moves(100);
        REQUIRE(squad_deploy::take_turn(who));
        CHECK(who.primary_weapon().ammo_remaining() < 8);
        CHECK(who.abs_pos() == scene.post);
        return;
    }
    SECTION("avatar") { get_avatar().setpos(between); }
    SECTION("follower") { scene.members.back()->setpos(between); }
    SECTION("beside the muzzle") { get_avatar().setpos(scene.post + tripoint_east); }
    SECTION("behind the target") { get_avatar().setpos(scene.post + point_rel_ms(8, 0)); }
    SECTION("friendly monster") {
        auto& pet = spawn_test_monster("mon_test_zombie", who.bub_pos() + point_rel_ms(3, 0));
        pet.friendly = -1;
        REQUIRE(who.attitude_to(pet) == Attitude::A_FRIENDLY);
    }
    scene.zombie();
    who.set_moves(100);
    REQUIRE(squad_deploy::take_turn(who));
    CHECK(who.primary_weapon().ammo_remaining() == 8);
    CHECK(who.abs_pos() == scene.post);
    CHECK(who.get_moves() <= 0);
}

/// An empty gun needs ammunition before aiming. The hold-fire order also forbids reloading.
TEST_CASE("drafted gunners reload at their post", "[mcp][squad_deploy]") {
    auto scene = firing_post{};
    auto& who = scene.who;
    who.i_add(item::spawn(scene.ammo, calendar::turn, 8));
    auto& enemy = scene.zombie();
    REQUIRE(who.can_reload_current());
    who.rules.set_flag(ally_rule::forbid_engage);
    scene.take_turns(1);
    CHECK(who.primary_weapon().ammo_remaining() == 0);
    CHECK(who.abs_pos() == scene.post);
    who.rules.clear_flag(ally_rule::forbid_engage);
    scene.take_turns(1);
    CHECK(who.abs_pos() == scene.post);
    scene.until_hit(enemy);
}

/// The rounds in a spare magazine supply the pistol's range. An empty pistol must still reload.
TEST_CASE("drafted gunners load a spare magazine before checking range", "[mcp][squad_deploy]") {
    auto scene = firing_post{};
    auto& who = scene.who;
    who.set_skill_level(skill_id("pistol"), 10);
    who.set_primary_weapon(item::spawn("glock_19"));
    auto spare = item::spawn("glockmag_test");
    spare->ammo_set(spare->ammo_default(), 8);
    who.i_add(std::move(spare));
    const auto distant = GENERATE(false, true);
    if (distant) { who.rules.engagement = combat_engagement::FREE_FIRE; }
    auto& enemy =
        distant ? spawn_test_monster("mon_test_zombie", scene.target() + tripoint_east)
                : scene.zombie();
    REQUIRE(who.sees(enemy));
    REQUIRE(who.primary_weapon().gun_range(true) == 0);
    REQUIRE(who.can_reload_current());
    scene.take_turns(1);
    CHECK(who.abs_pos() == scene.post);
    REQUIRE(who.primary_weapon().ammo_remaining() == 8);
    scene.until_hit(enemy);
}

/// Outside the group's defense radius, wait for the player to attack the target first.
TEST_CASE("drafted gunners wait for a marked target beyond the post", "[mcp][squad_deploy]") {
    auto scene = firing_post{};
    auto& who = scene.who;
    who.primary_weapon().ammo_set(scene.ammo, 8);
    who.rules.engagement = combat_engagement::HIT;
    auto& enemy = spawn_test_monster("mon_test_zombie", scene.target() + tripoint_east);
    REQUIRE(who.sees(enemy));
    REQUIRE(who.attitude_to(enemy) == Attitude::A_HOSTILE);
    scene.take_turns(5);
    CHECK(who.abs_pos() == scene.post);
    CHECK(who.recoil == MAX_RECOIL);
    REQUIRE(who.primary_weapon().ammo_remaining() == 8);
    enemy.add_effect(efftype_id("hit_by_player"), 1_minutes);
    scene.until_hit(enemy);
}

/// Only a blocked march can be interrupted. A shot must never move the blocked follower.
TEST_CASE("drafted gunners keep marching until blocked", "[mcp][squad_deploy]") {
    auto scene = firing_post{};
    auto& who = scene.who;
    who.primary_weapon().ammo_set(scene.ammo, 8);
    who.recoil = 0;
    scene.zombie();
    REQUIRE(who.deployment);
    who.deployment->target = scene.post + point_rel_ms(0, 5);
    SECTION("clear route") {
        scene.take_turns(1);
        CHECK(who.abs_pos() != scene.post);
        CHECK(who.primary_weapon().ammo_remaining() == 8);
    }
    SECTION("blocked route") {
        who.deployment->blocked = true;
        scene.take_turns(1);
        CHECK(who.abs_pos() == scene.post);
        CHECK(who.primary_weapon().ammo_remaining() < 8);
    }
}

/// A hostile NPC is a target even when the monster list is empty.
TEST_CASE("drafted gunners fire at hostile NPCs", "[mcp][squad_deploy]") {
    auto scene = firing_post{};
    scene.who.primary_weapon().ammo_set(scene.ammo, 8);
    auto& enemy = spawn_npc(scene.target(), "test_talker");
    enemy.set_attitude(NPCATT_KILL);
    REQUIRE(enemy.bub_pos() == scene.target());
    REQUIRE(scene.who.attitude_to(enemy) == Attitude::A_HOSTILE);
    REQUIRE(scene.who.sees(enemy));
    scene.until_hit(enemy);
}

/// One order sends both followers to squares of their own. They walk there and stay on ordinary
/// turns, although a follower would walk back to the avatar, and a release lets them do that.
TEST_CASE("a deployed squad holds separate squares until released", "[mcp][squad_deploy]") {
    auto scene = squad_scene{};
    const auto spot = scene.center + point_rel_ms(10, 0);
    const auto reply = scene.deploy(spot);
    INFO(reply.dump());
    const auto& roster = reply.at("result").at("members");
    REQUIRE(roster.size() == 2);
    auto targets = std::vector<nlohmann::json>{};
    for (const auto& member : roster) {
        CHECK(member.at("deployment").at("state") == "moving");
        CHECK(member.at("deployment").at("detail") == "");
        CHECK(member.at("current_task").at("kind") == "deploy");
        CHECK(member.at("current_task").at("target") == member.at("deployment").at("target"));
        targets.push_back(member.at("deployment").at("target"));
    }
    CHECK(targets[0] != targets[1]);
    CHECK(std::ranges::contains(targets, scene.place(spot)));
    REQUIRE(scene.last_waypoints.size() == 2);
    for (const auto& plan : scene.last_waypoints) {
        CHECK(plan.at("legs").front().at("label") == "Deploy");
        CHECK(std::ranges::contains(targets, plan.at("legs").front().at("to")));
    }

    // The button that moves followers without their turn leaves these two alone.
    const auto before = scene.members[0]->abs_pos();
    scene.send(nlohmann::json::object(), "exp.squad.step");
    CHECK(scene.members[0]->abs_pos() == before);

    scene.take_turns(30);
    for (const auto* member : scene.members) {
        const auto order = squad_deploy::current(*member);
        REQUIRE(order);
        CHECK(order->state == squad_deploy::progress::holding);
        CHECK(member->abs_pos() == order->target);
        CHECK(member->is_following());
    }
    scene.take_turns(10);
    for (const auto* member : scene.members) {
        CHECK(member->abs_pos() == squad_deploy::current(*member)->target);
    }

    const auto released = scene.release();
    for (const auto& member : released.at("result").at("members")) {
        CHECK_FALSE(member.contains("deployment"));
        CHECK(member.at("current_task").is_null());
    }
    scene.take_turns(30);
    for (const auto* member : scene.members) {
        CHECK(rl_dist(member->bub_pos(), scene.center) < 6);
    }
}

/// A request that is wrong for one member changes nobody.
TEST_CASE("a refused squad deployment changes nobody", "[mcp][squad_deploy]") {
    using json = nlohmann::json;
    auto scene = squad_scene{};
    const auto spot = scene.center + point_rel_ms(5, 0);
    auto params =
        json{{"npc_ids", scene.ids()}, {"action", "deploy"}, {"target", scene.place(spot)}};
    SECTION("stale epoch") {
        params["epoch"] = "another";
        CHECK(scene.send(params).at("error").at("data").at("kind") == "stale_epoch");
    }
    SECTION("stale revision") {
        params["revision"] = "999999";
        CHECK(scene.send(params).at("error").at("data").at("kind") == "stale_revision");
    }
    SECTION("the same member twice") {
        params["npc_ids"].push_back(params["npc_ids"].front());
        CHECK(scene.send(params).at("error").at("code") == -32602);
    }
    SECTION("a member who is not here") {
        params["npc_ids"].push_back(std::numeric_limits<int>::max());
        CHECK(scene.send(params).contains("error"));
    }
    SECTION("a release with a target") {
        params["action"] = "release";
        CHECK(scene.send(params).at("error").at("code") == -32602);
    }
    SECTION("a release of members who are not deployed") {
        CHECK(scene.release().contains("error"));
    }
    SECTION("a member with another order") {
        scene.members[1]->goto_to_this_pos = map_local_to_abs(g->m, spot);
        CHECK(scene.send(params).contains("error"));
        CHECK(scene.members[1]->goto_to_this_pos.has_value());
    }
    SECTION("a spot behind walls") {
        for (const auto& at : g->m.points_in_radius(spot, 2)) {
            if (square_dist(at, spot) == 2) {
                g->m.ter_set(at, ter_id("t_test_indestructible_wall"));
            }
        }
        CHECK(scene.send(params).contains("error"));
    }
    CHECK(scene.is_nobody_deployed());
}

TEST_CASE("a squad can deploy down a single file corridor", "[mcp][squad_deploy]") {
    auto scene = squad_scene{};
    const auto spot = scene.center + point_rel_ms(8, 0);
    // The rear member must wait for the front one to clear the only route to the dead end.
    for (const auto& at : g->m.points_in_radius(scene.center, 9)) {
        if (at.y() != scene.center.y() || at.x() > spot.x() || at.x() < scene.center.x() - 1) {
            g->m.ter_set(at, ter_id("t_test_indestructible_wall"));
        }
    }
    // Keep the avatar in the same submap so the corridor coordinates stay local.
    const auto outside = scene.center + point_rel_ms(0, 3);
    g->m.ter_set(outside, ter_id("t_floor"));
    get_avatar().setpos(map_local_to_abs(g->m, outside));
    for (const auto* who : scene.members) {
        INFO(who->bub_pos());
        CHECK(g->m.passable(who->bub_pos()));
    }
    const auto answer = scene.deploy(spot);
    INFO(answer.dump());
    REQUIRE(answer.contains("result"));
    // Both members act on the same clock, including the blocked follower's next retry.
    const auto start_turn = calendar::turn;
    const auto restore = on_out_of_scope([&] { calendar::turn = start_turn; });
    for (auto tick = 0; tick < 30; ++tick) {
        calendar::turn += 1_turns;
        scene.take_turns(1);
    }
    for (const auto* member : scene.members) {
        const auto order = squad_deploy::current(*member);
        REQUIRE(order);
        CHECK(order->state == squad_deploy::progress::holding);
    }
}

/// The order is part of the saved NPC, so a loaded game goes on with it.
TEST_CASE("a squad deployment survives saving", "[mcp][squad_deploy]") {
    auto scene = squad_scene{};
    REQUIRE(scene.deploy(scene.center + point_rel_ms(6, 0)).contains("result"));
    auto& member = *scene.members[0];
    const auto target = squad_deploy::current(member)->target;
    auto saved = std::ostringstream{};
    auto out = JsonOut{saved};
    member.serialize(out);
    squad_deploy::forget(member);
    REQUIRE_FALSE(squad_deploy::current(member));
    auto stored = std::istringstream{saved.str()};
    auto in = JsonIn{stored};
    // Deserialization assigns the saved ID, as it does for a newly constructed NPC.
    member.setID(character_id(), true);
    member.deserialize(in);
    const auto loaded = squad_deploy::current(member);
    REQUIRE(loaded);
    CHECK(loaded->target == target);
    for (auto turn = 0; turn < 20; ++turn) {
        member.set_moves(100);
        member.move();
    }
    CHECK(member.abs_pos() == target);
}

/// A spoken order replaces the deployment for good. An order of the squad panel is refused, because
/// the player has to release the member first.
TEST_CASE("other orders do not mix with a squad deployment", "[mcp][squad_deploy]") {
    auto scene = squad_scene{};
    const auto spot = scene.center + point_rel_ms(6, 0);
    REQUIRE(scene.deploy(spot).contains("result"));
    auto& member = *scene.members[0];
    const auto order = nlohmann::
        json{{"npc_id", member.getID().get_value()},
             {"orders", nlohmann::json::array({{{"guard_at", scene.place(spot)}}})}};
    CHECK(scene.send(order, "exp.squad.order").contains("error"));
    CHECK(squad_deploy::current(member));
    CHECK_FALSE(member.is_guarding());

    talk_function::assign_guard(member);
    CHECK_FALSE(squad_deploy::current(member));
    // Changing the order twice before the next turn must not revive the deployment.
    talk_function::stop_guard(member);
    CHECK_FALSE(squad_deploy::current(member));
    CHECK(squad_deploy::current(*scene.members[1]));
}

/// The engine uses the function that Lua has now and checks what it answers.
TEST_CASE("Lua chooses the squares of a squad and the engine checks them", "[mcp][squad_deploy]") {
    auto scene = squad_scene{};
    auto& lua = DynamicDataLoader::get_instance().lua->lua;
    const auto restore = on_out_of_scope([] { cata::reload_lua_code(); });
    lua.script(R"(game.mod_runtime["bn"].squad_deploy.assign = function() return { 1, 1 } end)");
    CHECK(scene.deploy(scene.center + point_rel_ms(6, 0)).contains("error"));
    lua.script(R"(game.mod_runtime["bn"].squad_deploy.assign = function() end)");
    CHECK(scene.deploy(scene.center + point_rel_ms(6, 0)).contains("error"));
    CHECK(scene.is_nobody_deployed());
    lua.script(R"(
        local policy = game.mod_runtime["bn"].squad_deploy
        policy.retry = TimeDuration.from_turns(17)
        policy.assign = function(params)
            assert(#params.assigned == #params.members)
            assert(params.assigned[1] ~= params.assigned[2])
            for i, slot in ipairs(params.assigned) do
                assert(params.slots[slot] and params.members[i].costs[slot])
            end
            return { 2, 1 }
        end
    )");
    REQUIRE(scene.deploy(scene.center + point_rel_ms(6, 0)).contains("result"));
    CHECK(scene.members.front()->deployment->retry == 17_turns);
    CHECK(squad_deploy::current(*scene.members[1])->target
          == map_local_to_abs(g->m, scene.center + point_rel_ms(6, 0)));
}

TEST_CASE("a follower told to guard is shown where they stand", "[mcp][engine_client]") {
    clear_map();
    const auto avatar_start = get_avatar().abs_pos();
    const auto center = tripoint_bub_ms{60, 60, 0};
    get_avatar().setpos(map_local_to_abs(g->m, center));
    auto& follower = spawn_npc(center + tripoint_east, "test_talker");
    const auto id = follower.getID();
    g->add_npc_follower(id);
    follower.set_attitude(NPCATT_FOLLOW);
    follower.set_fac(faction_id("your_followers"));
    const auto cleanup = on_out_of_scope([&] {
        g->remove_npc_follower(id);
        clear_npcs();
        get_avatar().setpos(avatar_start);
    });
    // Still on the way to the avatar when the order comes.
    follower.path = {center + point_rel_ms(0, 5)};
    talk_function::assign_guard(follower);
    const auto boundary = map_boundary{};
    auto test = fixture{};
    test.pump(hello);
    const auto state = test.authority.boundary();
    REQUIRE(state);
    const auto wire = nlohmann::json::parse(serialize_boundary(*state));
    const auto& waypoints = wire.at("stack").front().at("root").at("waypoints");
    REQUIRE(waypoints.size() == 1);
    const auto& plan = waypoints.front();
    CHECK(plan.at("legs").front().at("to") == plan.at("from"));
    CHECK(plan.at("legs").front().at("label") == "Guard");
}

/// The snake of the portable console moves while its player does nothing. A screen that says so
/// gets a timeout as its input; any other screen waits until the client sends something or leaves.
TEST_CASE("only a timed screen goes on without its client", "[engine_client_server]") {
    const auto refresh_ms = GENERATE(0, 1);
    auto context = input_context("SNAKE");
    const auto input = game_client::input_context_scope(context, "SNAKE");
    const auto screen = engine_client::screen_scope(
        context, "snake",
        {.role = "screen", .view = [&](const engine_client::boundary_state&) {
             return engine_client::screen_view{.refresh_ms = refresh_ms};
         }});
    game_client::begin_input_boundary();
    auto client = held_walk{};
    CHECK(client.prompt() == (refresh_ms > 0));
    REQUIRE(client.test.queued.size() == (refresh_ms > 0 ? 1 : 0));
    if (refresh_ms > 0) { CHECK(client.test.queued.front().key == "TIMEOUT"); }
}

TEST_CASE(
    "a held walk takes one step per prompt until it is released",
    "[engine_client_server][held_walk]") {
    auto map = map_boundary{};
    auto walk = held_walk{};
    walk.in << hello << subscribe << walk.hold();
    REQUIRE(walk.prompt());
    walk.take_step();
    REQUIRE(walk.prompt());
    walk.take_step();
    REQUIRE(walk.prompt());
    walk.take_step();
    CHECK(walk.steps == 3);
    walk.in << walk.release();
    // The prompt reads the release before it can give the game another step.
    CHECK_FALSE(walk.prompt());
    CHECK(walk.test.queued.empty());
    CHECK(walk.steps == 3);
    CHECK(contains(walk.test.output.str(), R"("id":6,"result":{})"));
}

TEST_CASE(
    "a walk holds until the key is released, not until a request waits",
    "[engine_client_server][held_walk]") {
    auto map = map_boundary{};
    auto walk = held_walk{};
    walk.in << hello << subscribe << walk.hold();
    REQUIRE(walk.prompt());
    walk.take_step();
    // A request that arrives mid-walk is served before the next step.
    walk.in << rpc("bn.viewport", R"({"cols":10,"rows":10})", "7");
    REQUIRE(walk.prompt());
    CHECK(contains(walk.test.output.str(), R"("id":7,"result":{})"));
    walk.take_step();
    CHECK(walk.steps == 2);
}

TEST_CASE(
    "a tap steps exactly once even when it is released before the step ran",
    "[engine_client_server][held_walk]") {
    auto map = map_boundary{};
    auto walk = held_walk{};
    walk.in << hello << subscribe << batch_of({walk.hold(), walk.release()});
    REQUIRE(walk.prompt());
    walk.take_step();
    CHECK_FALSE(walk.prompt());
    CHECK(walk.test.queued.empty());
    CHECK(walk.steps == 1);
}

TEST_CASE(
    "a walk that changes nothing ends instead of spinning", "[engine_client_server][held_walk]") {
    auto map = map_boundary{};
    auto walk = held_walk{};
    walk.in << hello << subscribe << walk.hold();
    REQUIRE(walk.prompt());
    // A wall: no time passes and the avatar stays.
    walk.take_step(false);
    CHECK_FALSE(walk.prompt());
    CHECK(walk.test.queued.empty());
    CHECK(walk.steps == 1);
}

TEST_CASE("another screen on top ends the walk", "[engine_client_server][held_walk]") {
    auto map = map_boundary{};
    auto walk = held_walk{};
    walk.in << hello << subscribe << walk.hold();
    REQUIRE(walk.prompt());
    walk.take_step();
    // A confirmation popup opens over the map: the walk does not go on under it.
    auto popup = input_context{"YESNO"};
    const auto popup_input = game_client::input_context_scope{popup, "YESNO"};
    const auto popup_screen = screen_scope{popup, "test"};
    game_client::begin_input_boundary();
    CHECK_FALSE(walk.prompt());
    CHECK(walk.test.queued.empty());
    CHECK(walk.steps == 1);
}

TEST_CASE(
    "a hold is refused unless the map is on top and the affordance may be held",
    "[engine_client_server][held_walk]") {
    auto map = map_boundary{};
    auto walk = held_walk{};
    walk.in << hello << subscribe << walk.hold("UP", "screen:closed", "5")
            << walk.hold("bn:travel", {}, "6") << walk.hold("bn:nothing", {}, "7");
    CHECK_FALSE(walk.prompt());
    const auto out = walk.test.output.str();
    CHECK(contains(out, R"("id":5,"error")"));
    CHECK(contains(out, R"("kind":"stale_screen")"));
    CHECK(contains(out, R"("id":6,"error")"));
    CHECK(contains(out, R"("kind":"invalid_arguments")"));
    CHECK(contains(out, R"("id":7,"error")"));
    CHECK(contains(out, R"("kind":"unknown_affordance")"));
    CHECK(walk.steps == 0);
}

TEST_CASE("a new hello ends the walk", "[engine_client_server][held_walk]") {
    auto map = map_boundary{};
    auto walk = held_walk{};
    walk.in << hello << subscribe << walk.hold();
    REQUIRE(walk.prompt());
    walk.take_step();
    walk.in << hello;
    CHECK_FALSE(walk.prompt());
    CHECK(walk.test.queued.empty());
}

TEST_CASE("overmap cells are a passive read of any overmap level", "[engine_client_server]") {
    auto boundary = input_boundary{};
    auto test = fixture{};
    REQUIRE(test.authority.publish_boundary());
    const auto before = test.authority.at();
    const auto rng = rng_get_engine();
    const auto epoch = test.authority.epoch();
    // A `bn.overmap.cells` request that names the epoch `with`.
    const auto cells_in = [](const std::string& with) {
        return [with](const std::string& id, const std::string& min, const std::string& max) {
            return rpc("bn.overmap.cells",
                       R"({"epoch":")" + with + R"(","min":)" + min + R"(,"max":)" + max + "}", id);
        };
    };
    const auto cells = cells_in(epoch);
    const auto at = [](const int x, const int y, const int z = 0, const std::string& dim = {}) {
        return R"({"dim":")" + dim + R"(","x":)" + std::to_string(x) + R"(,"y":)"
             + std::to_string(y) + R"(,"z":)" + std::to_string(z) + "}";
    };
    test.pump(
        hello + cells("3", at(0, 0), at(3, 1)) + cells_in("epoch:old")("4", at(0, 0), at(3, 1))
        + cells("5", at(3, 0), at(0, 0)) + cells("6", at(0, 0, 0), at(1, 0, 1))
        + cells("7", at(0, 0), at(100, 100))
        + cells("8", at(0, 0, 0, "other"), at(1, 0, 0, "other"))
        + cells("9", at(0, 0, 500), at(1, 0, 500)) + cells("10", at(0, 0), at(1 << 25, 0))
        + cells("11", at(std::numeric_limits<int>::min(), 0), at(0, 0)));
    const auto out = test.output.str();
    CHECK(contains(out, R"("id":3,"result":{"origin":{"dim":"","x":0,"y":0,"z":0})"));
    CHECK(contains(out, R"("cols":4,"rows":2)"));
    CHECK(contains(out, R"("legend":[])"));
    // A stale epoch, an inverted box, a box across levels, an oversized one, another dimension and
    // squares beyond the world are refused.
    CHECK(contains(out, R"("kind":"stale_epoch")"));
    CHECK(contains(out, R"("kind":"resource_limit")"));
    for (const auto id : {"4", "5", "6", "7", "8", "9", "10", "11"}) {
        CHECK(contains(out, std::string(R"("id":)") + id + R"(,"error")"));
    }
    CHECK(count_of(out, R"("kind":"validation_failed")") == 6);
    CHECK(test.authority.at() == before);
    CHECK(rng_get_engine() == rng);
}

TEST_CASE("a contract recording that cannot be written is refused", "[engine_client_server]") {
    auto authority = session{};
    CHECK_THROWS_AS(
        authority.record_to("test_user_dir/no such directory/recording.jsonl"), std::runtime_error);
}

TEST_CASE("a registered action is submittable as a command", "[engine_client_server]") {
    auto boundary = input_boundary{};
    auto test = fixture{};
    REQUIRE(test.authority.publish_boundary());
    REQUIRE(
        test.pump(hello + subscribe + test.submit_text(R"({"kind":"action","action_id":"YES"})")));
    CHECK(contains(test.output.str(), R"("stage":"validated")"));
    REQUIRE(test.queued.size() == 1);
    CHECK(test.queued.front().action == "YES");
}

TEST_CASE(
    "an action that opens a prompt completes after the event that carries the prompt",
    "[engine_client_server]") {
    auto boundary = input_boundary{};
    auto test = fixture{};
    REQUIRE(test.authority.publish_boundary());
    REQUIRE(
        test.pump(hello + subscribe + test.submit_text(R"({"kind":"action","action_id":"YES"})")));
    test.run_native_input();
    // The action asks for text: the prompt is the next input boundary.
    auto prompt_context = input_context{"STRING_INPUT"};
    const auto prompt_input = game_client::input_context_scope{prompt_context, "STRING_INPUT"};
    const auto prompt = game_client::interaction_scope{
        prompt_context, [] {
            return game_client::interaction_snapshot{
                .kind = game_client::interaction_kind::field,
                .field = game_client::interaction_field{.id = "field:value"},
            };
        }};
    test.output.str("");
    CHECK_FALSE(test.pump(""));
    const auto out = test.output.str();
    const auto field = index_of(out, R"("field:value")");
    const auto completed = index_of(out, R"("stage":"completed")");
    REQUIRE(field != std::string::npos);
    REQUIRE(completed != std::string::npos);
    CHECK(field < completed);
}

TEST_CASE("a capture that drops the avatar resynchronizes subscribers", "[engine_client_server]") {
    auto boundary = input_boundary{};
    auto test = fixture{};
    REQUIRE(test.authority.publish_boundary());
    test.tap.take();
    with_avatar = false;
    test.next_boundary();
    const auto pushed = test.tap.take();
    REQUIRE(pushed.size() == 1);
    const auto* notice = std::get_if<resync_notice>(&pushed.front());
    REQUIRE(notice);
    CHECK(notice->reason == "state_removed");
    CHECK(test.authority.current()->value.world.avatar == std::nullopt);
}

TEST_CASE(
    "a command that finishes in a resyncing publication still reports completed",
    "[engine_client_server]") {
    auto boundary = input_boundary{};
    auto test = fixture{};
    REQUIRE(test.authority.publish_boundary());
    REQUIRE(test.pump(
        hello + subscribe + test.submit_text(R"({"kind":"choose","choice_id":"choice:yes"})")));
    test.run_native_input(); // executing, then the next native boundary
    test.output.str("");
    with_avatar = false;        // the change cannot be one event: subscribers start over
    CHECK_FALSE(test.pump("")); // the input boundary where the command ends
    const auto out = test.output.str();
    CHECK(contains(out, R"("method":"bn.resync")"));
    CHECK(contains(out, R"("stage":"completed")"));
}

TEST_CASE("shutdown flushes the stage changes it caused", "[engine_client_server]") {
    auto boundary = input_boundary{};
    auto test = fixture{};
    REQUIRE(test.authority.publish_boundary());
    REQUIRE(test.pump(
        hello + subscribe + test.submit_text(R"({"kind":"choose","choice_id":"choice:yes"})")));
    const auto native = game_client::resolve_input_command(test.queued.front(), point{80, 24});
    REQUIRE(native);
    test.authority.delivered(*native); // executing; the game now quits without another boundary
    test.output.str("");
    REQUIRE(test.server.finish(test.output));
    const auto out = test.output.str();
    const auto executing = index_of(out, R"("stage":"executing")");
    const auto interrupted =
        index_of(out, R"("stage":"interrupted","stage_text":"Interrupted.","error":"not_ready")");
    REQUIRE(executing != std::string::npos);
    REQUIRE(interrupted != std::string::npos);
    CHECK(executing < interrupted);
}

TEST_CASE("loading notifications reach only a client that said hello", "[engine_client_server]") {
    auto boundary = input_boundary{};
    auto test = fixture{};
    const auto progress = game_client::loading_progress{.title = "Loading", .entries = {"a"}};
    test.server.notify_loading(progress, test.output);
    CHECK(test.output.str().empty());

    REQUIRE(test.authority.publish_boundary());
    test.pump(hello);
    test.output.str("");
    test.server.notify_loading(progress, test.output);
    test.server.notify_loading({.done = true}, test.output);
    const auto out = test.output.str();
    CHECK(contains(out, R"("method":"bn.loading","params":{"epoch":")" + test.authority.epoch()));
    CHECK(contains(out, R"("title":"Loading","entries":["a"],"index":0})"));
    CHECK(index_of(out, R"("title":"Loading")") < index_of(out, R"("done":true)"));
}

/// Nothing locks the frames and the lists of a server, so a call from another thread is refused.
TEST_CASE("only the thread that made the server writes to its client", "[engine_client_server]") {
    auto boundary = input_boundary{};
    auto test = fixture{};
    REQUIRE(test.authority.publish_boundary());
    test.pump(hello);
    test.output.str("");
    const auto refused = [](const auto& call) {
        auto done = std::async(std::launch::async, call);
#ifdef __OPTIMIZE__
        CHECK_NOTHROW(done.get());
#else
        CHECK_THROWS_AS(done.get(), std::logic_error);
#endif
    };
    const auto progress = game_client::loading_progress{.title = "Loading", .entries = {"a"}};
    refused([&] { test.server.notify_loading(progress, test.output); });
    refused([&] { test.server.heartbeat(test.output); });
    refused([&] { test.server.open_panel(R"({"kind":"kills"})"); });
    refused([&] { static_cast<void>(test.server.publish_step(test.output)); });
    refused([&] { static_cast<void>(test.server.publish_activity(test.output)); });
    refused([&] { static_cast<void>(test.server.finish(test.output)); });
    CHECK(test.output.str().empty());
    // Nothing of the refused calls is left to be written later.
    test.server.notify_loading({.done = true}, test.output);
    CHECK_FALSE(contains(test.output.str(), "bn.panel.open"));
    CHECK_FALSE(test.server.failed());
}

TEST_CASE("an item kill panel reaches the controller without a command", "[engine_client_server]") {
    auto boundary = input_boundary{};
    auto test = fixture{};
    const auto panel = R"({"kind":"kills","screen_id":"panel:kills","role":"screen"})";
    test.server.open_panel(panel);
    REQUIRE(test.authority.publish_boundary());
    test.pump(hello);
    CHECK_FALSE(contains(test.output.str(), "bn.panel.open"));
    test.output.str("");
    test.server.open_panel(panel);
    test.server.heartbeat(test.output);
    const auto out = test.output.str();
    CHECK(
        contains(out, R"("method":"bn.panel.open","params":{"epoch":")" + test.authority.epoch()));
    CHECK(contains(out, R"("screen_id":"panel:kills")"));
    CHECK_FALSE(contains(out, "bn.command"));
}

TEST_CASE("a progress heartbeat reaches only a client that said hello", "[engine_client_server]") {
    auto boundary = input_boundary{};
    auto test = fixture{};
    test.server.heartbeat(test.output);
    CHECK(test.output.str().empty());

    REQUIRE(test.authority.publish_boundary());
    test.pump(hello);
    test.output.str("");
    test.server.heartbeat(test.output);
    const auto expected =
        R"({"jsonrpc":"2.0","method":"bn.progress","params":{"epoch":")" + test.authority.epoch()
        + "\"}}\n";
    CHECK(test.output.str() == expected);
}

namespace {
const auto initialized = rpc("initialize", "{}", "1") + rpc("notifications/initialized", "{}", "");
auto tool(const std::string& id, const std::string& name, const std::string& arguments = "{}")
    -> std::string {
    return rpc("tools/call", R"({"name":")" + name + R"(","arguments":)" + arguments + "}", id);
}
/// The response to request `id` in `output`; null when none was written.
auto answer(const std::string& output, const int id) -> nlohmann::json {
    auto lines = std::istringstream{output};
    for (auto line = std::string{}; std::getline(lines, line);) {
        const auto frame = nlohmann::json::parse(line);
        if (frame.value("id", nlohmann::json{}) == id) { return frame; }
    }
    return nullptr;
}
auto is_tool_error(const nlohmann::json& response) -> bool {
    return response.at("result").value("isError", false);
}
} // namespace

/// After `bn.hello`, `bn.press` gets application error 1000 and queues no key.
TEST_CASE("bn.press is refused for a client of the engine contract", "[mcp]") {
    auto boundary = input_boundary{};
    auto test = fixture{};
    CHECK_FALSE(
        test.pump(hello + initialized + tool("5", "bn.press", R"({"keys":[{"action":"YES"}]})")));
    CHECK(test.queued.empty());
    CHECK(answer(test.output.str(), 5).at("error").at("code") == 1000);
}

TEST_CASE("bn.interact invokes an affordance of the top screen", "[mcp]") {
    auto boundary = input_boundary{};
    const auto screen = screen_scope{boundary.context, "test"};
    auto test = fixture{};
    SECTION("the next top screen answers once the input is delivered") {
        REQUIRE(test.pump(
            initialized + tool("6", "bn.interaction")
            + tool("7", "bn.interact", R"({"affordance_id":"YES"})")));
        const auto top = answer(test.output.str(), 6).at("result").at("structuredContent");
        CHECK(top.at("screen_id").get<std::string>()
              == top_screen(*test.authority.boundary()).screen_id);
        CHECK(contains(top.at("affordances").dump(), R"("id":"YES")"));
        CHECK(answer(test.output.str(), 7).is_null());
        test.run_native_input();
        CHECK_FALSE(test.pump(""));
        const auto response = answer(test.output.str(), 7);
        CHECK_FALSE(is_tool_error(response));
        CHECK(response.at("result").at("structuredContent").contains("screen_id"));
    }
    SECTION("an affordance the screen does not offer is a tool error") {
        CHECK_FALSE(
            test.pump(initialized + tool("7", "bn.interact", R"({"affordance_id":"bn:nothing"})")));
        CHECK(test.queued.empty());
        CHECK(is_tool_error(answer(test.output.str(), 7)));
    }
    SECTION("a command interrupted before it executes is a tool error") {
        REQUIRE(test.pump(initialized + tool("7", "bn.interact", R"({"affordance_id":"YES"})")));
        // As `session::delivered` does when execution cannot start.
        test.queued.clear();
        test.authority.interrupt(error::not_ready);
        game_client::begin_input_boundary();
        CHECK_FALSE(test.pump(""));
        const auto response = answer(test.output.str(), 7);
        CHECK(is_tool_error(response));
        CHECK(response.at("result").at("structuredContent").contains("screen_id"));
    }
}

TEST_CASE("bn.state and bn://state return the published world", "[mcp]") {
    auto boundary = input_boundary{};
    auto test = fixture{};
    CHECK_FALSE(test.pump(
        initialized + tool("2", "bn.state") + tool("3", "bn.state", R"({"part":0})")
        + tool("4", "bn.state", R"({"part":1})")
        + rpc("resources/read", R"({"uri":"bn://state"})", "5") + rpc("tools/list", "{}", "6")));
    const auto out = test.output.str();
    const auto header = answer(out, 2).at("result").at("structuredContent");
    CHECK(header.at("parts") == 1);
    CHECK(header.at("avatar").at("name") == "Ada");
    CHECK(answer(out, 3).at("result").at("structuredContent").at("cells").size() == 2);
    CHECK(is_tool_error(answer(out, 4)));
    const auto content = answer(out, 5).at("result").at("contents").at(0);
    CHECK(nlohmann::json::parse(content.at("text").get<std::string>()) == header);
    // The tools of the MCP server come first, then the tools that read the engine contract.
    auto names = std::vector<std::string>{};
    for (const auto& listed : answer(out, 6).at("result").at("tools")) {
        names.push_back(listed.at("name"));
    }
    CHECK(names
          == std::vector<std::string>{
              "bn.observe", "bn.press", "bn.actions", "bn.state", "bn.interaction", "bn.interact"});
}

TEST_CASE("a hello without delivery pushes every step as before", "[engine_client_delivery]") {
    auto boundary = input_boundary{};
    auto test = fixture{};
    REQUIRE(test.authority.publish_boundary());
    test.poll(hello + subscribe);
    test.output.str("");
    for (auto step = 0; step < 5; ++step) { test.step(); }
    CHECK(count_of(test.output.str(), R"("method":"bn.events")") == 5);
    CHECK_FALSE(contains(test.output.str(), "bn.resync"));
    CHECK_FALSE(contains(test.output.str(), "delivery"));
}

TEST_CASE("hello declares the delivery bound it granted", "[engine_client_delivery]") {
    auto boundary = input_boundary{};
    auto test = fixture{};
    REQUIRE(test.authority.publish_boundary());
    test.poll(hello_with(R"({"credits":2})"));
    CHECK(contains(
        test.output.str(), R"("delivery":{"credits":2,"held_frames":256,"held_bytes":1048576})"));
}

TEST_CASE("a delivery window outside 1..256 is invalid params", "[engine_client_delivery]") {
    auto boundary = input_boundary{};
    auto test = fixture{};
    REQUIRE(test.authority.publish_boundary());
    for (const auto* window :
         {R"({"credits":0})", R"({"credits":257})", R"({"credits":"2"})", R"({})",
          R"({"credits":2,"extra":1})"}) {
        test.output.str("");
        test.poll(hello_with(window));
        CHECK(contains(test.output.str(), R"("code":-32602)"));
    }
}

TEST_CASE("hello echoes the frame rate the client capped", "[engine_client_delivery]") {
    auto boundary = input_boundary{};
    auto test = fixture{};
    REQUIRE(test.authority.publish_boundary());
    test.poll(hello_with(R"({"credits":2,"max_hz":30})"));
    CHECK(
        contains(test.output.str(),
                 R"("delivery":{"credits":2,"held_frames":256,"held_bytes":1048576,"max_hz":30})"));
}

TEST_CASE("a frame rate outside 1..240 is invalid params", "[engine_client_delivery]") {
    auto boundary = input_boundary{};
    auto test = fixture{};
    REQUIRE(test.authority.publish_boundary());
    for (const auto* window :
         {R"({"credits":2,"max_hz":0})", R"({"credits":2,"max_hz":241})",
          R"({"credits":2,"max_hz":"30"})", R"({"credits":2,"max_hz":1.5})", R"({"max_hz":30})"}) {
        test.output.str("");
        test.poll(hello_with(window));
        CHECK(contains(test.output.str(), R"("code":-32602)"));
    }
    for (const auto* window : {R"({"credits":2,"max_hz":1})", R"({"credits":2,"max_hz":240})"}) {
        test.output.str("");
        test.poll(hello_with(window));
        CHECK_FALSE(contains(test.output.str(), R"("code":-32602)"));
    }
}

TEST_CASE(
    "a client's frame rate caps activity publication by wall time and loses no turn",
    "[engine_client_delivery]") {
    auto boundary = input_boundary{};
    auto test = fixture{};
    // Publishing is free, so only the client's rate paces; each turn takes one millisecond.
    auto now = std::chrono::milliseconds{0};
    test.clock = [&now] { return std::chrono::steady_clock::time_point{} + now; };
    Messages::clear_messages();
    REQUIRE(test.authority.publish_boundary());
    test.poll(hello_with(R"({"credits":256,"max_hz":10})") + subscribe);
    test.output.str("");
    const auto turns = 250;
    for (auto turn = 0; turn < turns; ++turn, ++now) {
        Messages::add_msg("turn " + std::to_string(turn) + " passed.");
        known_cells.push_back(static_cast<int>(known_cells.size()) + 1);
        REQUIRE(test.server.publish_activity(test.output));
    }
    // At 0, 100 and 200 ms.
    CHECK(count_of(test.output.str(), R"("method":"bn.events")") == 3);
    // The boundary the activity ends at is published whatever the rate, with every turn in order.
    test.step();
    auto from = std::size_t{0};
    for (auto turn = 0; turn < turns; ++turn) {
        const auto at = test.output.str().find("turn " + std::to_string(turn) + " passed.", from);
        CHECK(at != std::string::npos);
        if (at != std::string::npos) { from = at; }
    }
}

TEST_CASE(
    "a client's frame rate does not outpace the fifth of the time publishing may take",
    "[engine_client_delivery]") {
    auto boundary = input_boundary{};
    auto test = fixture{};
    // Every look at the clock takes one millisecond: the cost cap is 5 ms, the rate's 1 ms.
    auto ticks = 0;
    test.clock = [&ticks] {
        return std::chrono::steady_clock::time_point{} + std::chrono::milliseconds{ticks++};
    };
    REQUIRE(test.authority.publish_boundary());
    test.poll(hello_with(R"({"credits":256,"max_hz":240})") + subscribe);
    test.output.str("");
    const auto turns = 40;
    for (auto turn = 0; turn < turns; ++turn) {
        known_cells.push_back(static_cast<int>(known_cells.size()) + 1);
        REQUIRE(test.server.publish_activity(test.output));
    }
    CHECK(count_of(test.output.str(), R"("method":"bn.events")") == turns / 4);
}

TEST_CASE("pushed frames wait for credits and then arrive in order", "[engine_client_delivery]") {
    auto boundary = input_boundary{};
    auto test = fixture{};
    REQUIRE(test.authority.publish_boundary());
    test.poll(hello_with(R"({"credits":2})") + subscribe);
    test.output.str("");
    for (auto step = 0; step < 5; ++step) { test.step(); }
    CHECK(count_of(test.output.str(), R"("method":"bn.events")") == 2);
    CHECK_FALSE(contains(test.output.str(), "bn.resync"));

    test.poll(rpc("bn.credit", R"({"frames":3})", "9"));
    const auto out = test.output.str();
    CHECK(count_of(out, R"("method":"bn.events")") == 5);
    CHECK(contains(out, R"("id":9,"result":{"credits":3})"));
    CHECK(index_of(out, R"("sequence":"1")") < index_of(out, R"("sequence":"5")"));
    CHECK(index_of(out, R"("id":9)") < index_of(out, R"("sequence":"3")"));
}

TEST_CASE(
    "credits are capped at the window and need a negotiated delivery", "[engine_client_delivery]") {
    auto boundary = input_boundary{};
    auto test = fixture{};
    REQUIRE(test.authority.publish_boundary());
    test.poll(hello + rpc("bn.credit", R"({"frames":1})", "9"));
    CHECK(contains(test.output.str(), R"("kind":"negotiation_failed")"));

    auto capped = fixture{};
    capped.poll(hello_with(R"({"credits":200})") + rpc("bn.credit", R"({"frames":100})", "9"));
    CHECK(contains(capped.output.str(), R"("id":9,"result":{"credits":256})"));
    capped.output.str("");
    capped.poll(rpc("bn.credit", R"({"frames":0})", "10"));
    CHECK(contains(capped.output.str(), R"("code":-32602)"));
}

TEST_CASE("a client that grants no credits is resynced, not buffered", "[engine_client_delivery]") {
    auto boundary = input_boundary{};
    auto test = fixture{};
    REQUIRE(test.authority.publish_boundary());
    test.poll(hello_with(R"({"credits":1})") + subscribe);
    test.output.str("");
    auto most_frames = std::size_t{0};
    auto most_bytes = std::size_t{0};
    for (auto step = 0; step < 300; ++step) {
        test.step();
        most_frames = std::max(most_frames, test.server.held_frames());
        most_bytes = std::max(most_bytes, test.server.held_bytes());
    }
    CHECK(most_frames == maximum_held_frames);
    CHECK(most_bytes <= maximum_held_bytes);
    CHECK(test.server.held_frames() == 0);
    const auto out = test.output.str();
    CHECK(count_of(out, R"("method":"bn.events")") == 1);
    REQUIRE(count_of(out, R"("method":"bn.resync")") == 1);
    CHECK(contains(out, R"("reason":"backpressure","lost_after":"1")"));
    // Its snapshot, not a replay, is the way back; credits keep their count.
    test.output.str("");
    test.poll(subscribe + rpc("bn.credit", R"({"frames":1})", "9"));
    CHECK(contains(test.output.str(), R"("method":"bn.snapshot.part")"));
    test.output.str("");
    test.step();
    CHECK(count_of(test.output.str(), R"("method":"bn.events")") == 1);
}

TEST_CASE(
    "a running activity is published only to a client with credits", "[engine_client_delivery]") {
    auto boundary = input_boundary{};
    auto test = fixture{};
    REQUIRE(test.authority.publish_boundary());
    test.poll(hello + subscribe);
    test.output.str("");
    known_cells.push_back(3);
    CHECK(test.server.publish_activity(test.output));
    CHECK(test.output.str().empty());
    CHECK(test.authority.at()->sequence == 0);

    auto credited = fixture{};
    REQUIRE(credited.authority.publish_boundary());
    credited.poll(hello_with(R"({"credits":2})") + subscribe);
    credited.output.str("");
    known_cells.push_back(4);
    CHECK(credited.server.publish_activity(credited.output));
    CHECK(count_of(credited.output.str(), R"("method":"bn.events")") == 1);
}

TEST_CASE(
    "a long activity is published at a pace of a fifth of its time and loses no turn",
    "[engine_client_delivery]") {
    auto boundary = input_boundary{};
    auto test = fixture{};
    // Every look at the clock takes one millisecond, publishing included.
    auto ticks = 0;
    test.clock = [&ticks] {
        return std::chrono::steady_clock::time_point{} + std::chrono::milliseconds{ticks++};
    };
    Messages::clear_messages();
    REQUIRE(test.authority.publish_boundary());
    test.poll(hello_with(R"({"credits":256})") + subscribe);
    test.output.str("");
    const auto turns = 40;
    for (auto turn = 0; turn < turns; ++turn) {
        Messages::add_msg("turn " + std::to_string(turn) + " passed.");
        known_cells.push_back(static_cast<int>(known_cells.size()) + 1);
        REQUIRE(test.server.publish_activity(test.output));
    }
    // One publication, then four times as long as it took without one.
    CHECK(count_of(test.output.str(), R"("method":"bn.events")") == turns / 4);
    // The boundary the activity ends at carries what the turns in between left unpublished.
    test.step();
    auto from = std::size_t{0};
    for (auto turn = 0; turn < turns; ++turn) {
        const auto at = test.output.str().find("turn " + std::to_string(turn) + " passed.", from);
        CHECK(at != std::string::npos);
        if (at != std::string::npos) { from = at; }
    }
    CHECK(contains(test.output.str(), "cells.seen"));
}

TEST_CASE(
    "a step of a running activity does not complete its command", "[engine_client_delivery]") {
    auto boundary = input_boundary{};
    auto test = fixture{};
    REQUIRE(test.authority.publish_boundary());
    REQUIRE(test.pump(
        hello_with(R"({"credits":8})") + subscribe
        + test.submit_text(R"({"kind":"choose","choice_id":"choice:yes"})")));
    test.run_native_input();
    known_cells.push_back(3);
    test.output.str("");
    CHECK(test.server.publish_activity(test.output));
    CHECK(contains(test.output.str(), R"("type":"cells.seen")"));
    CHECK_FALSE(contains(test.output.str(), R"("stage":"completed")"));
    known_cells.push_back(4);
    CHECK_FALSE(test.pump(""));
    CHECK(contains(test.output.str(), R"("stage":"completed")"));
}

TEST_CASE(
    "the game is identical with a pushing, a stalled and no client", "[engine_client_delivery]") {
    struct run {
        counter sequence;
        counter revision;
        cata_default_random_engine rng;
    };
    const auto play = [](const std::string& opening) {
        auto boundary = input_boundary{};
        auto test = fixture{};
        REQUIRE(test.authority.publish_boundary());
        if (!opening.empty()) { test.poll(opening); }
        for (auto step = 0; step < 300; ++step) { test.step(); }
        const auto at = test.authority.at();
        REQUIRE(at);
        return run{at->sequence, at->revision, rng_get_engine()};
    };
    const auto none = play("");
    const auto pushing = play(hello_with(R"({"credits":256})") + subscribe);
    const auto stalled = play(hello_with(R"({"credits":1})") + subscribe);
    CHECK(pushing.sequence == none.sequence);
    CHECK(pushing.revision == none.revision);
    CHECK(stalled.sequence == none.sequence);
    CHECK(stalled.revision == none.revision);
    CHECK(pushing.rng == none.rng);
    CHECK(stalled.rng == none.rng);
}

namespace {
/// The JSON-RPC error codes in `text`, in order.
auto error_codes(const std::string& text) -> std::vector<std::string> {
    auto codes = std::vector<std::string>{};
    for (auto at = text.find(R"("code":)"); at != std::string::npos;
         at = text.find(R"("code":)", at + 1)) {
        codes.push_back(text.substr(at + 7, text.find_first_of(",}", at) - at - 7));
    }
    return codes;
}
} // namespace

TEST_CASE(
    "a malformed frame gets its JSON-RPC error and changes nothing", "[engine_client_robustness]") {
    struct bad_frame {
        std::string line;
        std::string code; ///< empty when the engine owes no reply
    };
    const auto frames = std::vector<bad_frame>{
        {"{not json", "-32700"},
        {"", ""},
        {"[]", "-32600"},
        {"42", "-32600"},
        {"null", "-32600"},
        {R"({"jsonrpc":"2.0"})", "-32600"},
        {R"({"jsonrpc":"1.0","method":"bn.subscribe","id":4})", "-32600"},
        {R"({"jsonrpc":"2.0","method":5,"id":4})", "-32600"},
        {R"({"jsonrpc":"2.0","method":"bn.subscribe","id":{}})", "-32600"},
        {R"({"jsonrpc":"2.0","method":"bn.nope","params":{},"id":4})", "-32601"},
        {R"({"jsonrpc":"2.0","method":"nope","params":{},"id":4})", "-32601"},
        {R"({"jsonrpc":"2.0","method":"bn.credit","params":[],"id":4})", "-32602"},
        {R"({"jsonrpc":"2.0","method":"bn.credit","params":{"frames":"1"},"id":4})", "-32602"},
        {R"({"jsonrpc":"2.0","method":"bn.nope","params":{}})", ""},
        {R"({"jsonrpc":"2.0","method":"bn.credit","params":[]})", ""},
    };
    for (const auto* delivery : {"", R"({"credits":2})"}) {
        for (const auto activity : {false, true}) {
            auto boundary = input_boundary{};
            auto test = fixture{};
            REQUIRE(test.authority.publish_boundary());
            test.poll((std::string{delivery}.empty() ? hello : hello_with(delivery)) + subscribe);
            // An activity that is pushing: two credits are spent, the rest of its frames are held.
            if (activity) {
                for (auto step = 0; step < 6; ++step) { test.step(); }
            }
            const auto held = test.server.held_frames();
            const auto sequence = test.authority.at()->sequence;
            for (const auto& frame : frames) {
                CAPTURE(frame.line, delivery, activity);
                test.output.str("");
                test.poll(frame.line + "\n");
                const auto codes = error_codes(test.output.str());
                CHECK(
                    codes
                    == (frame.code.empty() ? std::vector<std::string>{} : std::vector{frame.code}));
                CHECK(test.server.held_frames() == held);
                CHECK_FALSE(test.server.failed());
            }
            CHECK(test.authority.at()->sequence == sequence);
            // The connection still serves a valid request, and the held frames follow it in order.
            test.output.str("");
            test.poll(rpc("bn.credit", R"({"frames":9})", "9"));
            CHECK(contains(test.output.str(), R"("id":9)"));
            if (activity && std::string{delivery}.size()) {
                CHECK(test.server.held_frames() == 0);
                CHECK(count_of(test.output.str(), R"("method":"bn.events")") == 4);
            }
        }
    }
}

TEST_CASE(
    "an oversized or unterminated frame closes the connection", "[engine_client_robustness]") {
    struct bad_input {
        std::string text;
        std::string reason;
    };
    const auto limit = bn::mcp::jsonrpc::maximum_frame_bytes;
    const auto inputs = std::vector<bad_input>{
        {std::string(limit + 1, 'x') + "\n", "exceeds"},
        {std::string(8 * limit, ' '), "exceeds"},
        {R"({"jsonrpc":"2.0","method":"bn.subscribe","id":2})", "unterminated"},
    };
    for (const auto* delivery : {"", R"({"credits":2})"}) {
        for (const auto& input : inputs) {
            auto boundary = input_boundary{};
            auto test = fixture{};
            REQUIRE(test.authority.publish_boundary());
            test.poll((std::string{delivery}.empty() ? hello : hello_with(delivery)) + subscribe);
            for (auto step = 0; step < 6; ++step) { test.step(); }
            test.output.str("");
            auto text = std::istringstream{input.text};
            CHECK_FALSE(test.server.poll_input(text, test.output, test.errors));
            CHECK(test.server.failed());
            CHECK(contains(test.errors.str(), input.reason));
            // Nothing was dispatched, and the frames the client had credits for were not lost.
            CHECK_FALSE(contains(test.output.str(), "result"));
            CHECK(test.server.held_bytes() <= maximum_held_bytes);
            // At most one frame's worth was read before giving up.
            text.clear();
            CHECK(static_cast<std::size_t>(text.tellg()) <= limit + 1);
        }
    }
}

TEST_CASE("a step of an auto-move does not complete its command", "[engine_client_delivery]") {
    auto boundary = input_boundary{};
    auto test = fixture{};
    REQUIRE(test.authority.publish_boundary());
    REQUIRE(test.pump(
        hello + subscribe + test.submit_text(R"({"kind":"choose","choice_id":"choice:yes"})")));
    test.run_native_input();
    known_cells.push_back(3);
    test.output.str("");
    CHECK(test.server.publish_step(test.output));
    CHECK(contains(test.output.str(), R"("type":"cells.seen")"));
    CHECK(contains(test.output.str(), R"("command":")"));
    CHECK_FALSE(contains(test.output.str(), R"("stage":"completed")"));
    known_cells.push_back(4);
    CHECK_FALSE(test.pump(""));
    CHECK(contains(test.output.str(), R"("stage":"completed")"));
}

TEST_CASE("bn.save hands the wish to save to the host", "[engine_client_server]") {
    const auto boundary = input_boundary{};
    auto authority = session{};
    REQUIRE(authority.publish_boundary());
    auto asked = std::vector<bool>{};
    auto options = bn::mcp::engine_options{.authority = &authority};
    auto server = bn::mcp::engine_server{
        {.submit = [](const auto&) { return true; },
         .has_input = [] { return false; },
         .save =
             [&](const bool close_prompts) {
                 asked.push_back(close_prompts);
                 return close_prompts;
             }},
        std::move(options)};
    auto in = std::istringstream{
        rpc("bn.save", "{}", "1") + hello + rpc("bn.save", "{}", "3")
        + rpc("bn.save", R"({"close_prompts":true})", "4")
        + rpc("bn.save", R"({"close_prompts":1})", "5")};
    auto out = std::ostringstream{};
    auto err = std::ostringstream{};
    server.pump_until_input({.in = in, .out = out, .err = err});

    // Not before the hello, and not with a value of the wrong type.
    CHECK(asked == std::vector<bool>{false, true});
    CHECK(contains(out.str(), R"("id":3,"result":{"saves":false})"));
    CHECK(contains(out.str(), R"("id":4,"result":{"saves":true})"));
    CHECK(contains(out.str(), "-32602"));
}

namespace {
/// A client with credits whose command has begun executing: the game now runs an activity.
struct running_activity {
    input_boundary boundary;
    fixture test;
    explicit running_activity(const std::string& opening = hello_with(R"({"credits":2})")) {
        REQUIRE(test.authority.publish_boundary());
        REQUIRE(test.pump(
            opening + subscribe
            + test.submit_text(R"({"kind":"choose","choice_id":"choice:yes"})")));
        test.run_native_input();
        test.output.str("");
    }
};
} // namespace

TEST_CASE(
    "requests that start work are refused while an activity runs", "[engine_client_robustness]") {
    auto run = running_activity{};
    auto& test = run.test;
    const auto at = test.authority.at();
    test.poll(
        test.submit_text(R"({"kind":"choose","choice_id":"choice:yes"})")
        + rpc("bn.interrupt", "{}", "5"));
    // Commands wait for an input boundary; an interrupt is the one control an activity accepts.
    CHECK(contains(test.output.str(), R"("kind":"not_ready")"));
    CHECK(test.queued.size() == 1);
    CHECK(test.queued.front().action == "pause");
    CHECK(test.authority.at() == at);
    CHECK_FALSE(contains(test.output.str(), R"("stage":"completed")"));
}

TEST_CASE("an interrupt of sleep is refused and queues no key", "[engine_client_robustness]") {
    auto run = running_activity{};
    auto& test = run.test;
    const auto sleep = efftype_id("sleep");
    const auto awake = on_out_of_scope([&]() { get_avatar().remove_effect(sleep); });
    get_avatar().add_effect(sleep, 1_hours);
    test.queued.clear();
    test.poll(rpc("bn.interrupt", "{}", "5"));
    CHECK(contains(test.output.str(), R"("message":"You can't interrupt sleep.")"));
    CHECK(test.queued.empty());
}

TEST_CASE("trying to fall asleep can still be interrupted", "[engine_client_robustness]") {
    auto run = running_activity{};
    auto& test = run.test;
    const auto awake = on_out_of_scope([&]() { get_avatar().cancel_activity(); });
    get_avatar().assign_activity(activity_id("ACT_TRY_SLEEP"), to_moves<int>(1_hours));
    test.queued.clear();
    test.poll(rpc("bn.interrupt", "{}", "5"));
    CHECK_FALSE(contains(test.output.str(), R"("error")"));
    REQUIRE(test.queued.size() == 1);
    CHECK(test.queued.front().action == "pause");
}

TEST_CASE(
    "reads and credits during an activity neither complete nor restart its command",
    "[engine_client_robustness]") {
    auto run = running_activity{hello_with(R"({"credits":256})")};
    auto& test = run.test;
    for (auto step = 0; step < 4; ++step) { test.step(); }
    const auto at = test.authority.at();
    test.output.str("");
    test.poll(
        rpc("bn.viewport", R"({"cols":40,"rows":20})", "4") + subscribe
        + rpc("bn.credit", R"({"frames":1})", "5"));
    CHECK_FALSE(contains(test.output.str(), R"("stage":"completed")"));
    CHECK(error_codes(test.output.str()).empty());
    CHECK(test.queued.empty());
    CHECK(test.authority.at()->sequence >= at->sequence);
    test.step();
    CHECK_FALSE(contains(test.output.str(), R"("stage":"completed")"));
    CHECK_FALSE(test.pump(""));
    CHECK(count_of(test.output.str(), R"("stage":"completed")") == 1);
}

TEST_CASE("a second hello starts over from a snapshot", "[engine_client_robustness]") {
    auto run = running_activity{};
    auto& test = run.test;
    for (auto step = 0; step < 4; ++step) { test.step(); }
    CHECK(test.server.held_frames() > 0);
    test.output.str("");
    test.poll(hello_with(R"({"credits":8})"));
    CHECK(test.server.held_frames() == 0);
    // The dropped frames are not followed by a stream with a hole in it.
    test.output.str("");
    test.step();
    CHECK(count_of(test.output.str(), R"("method":"bn.events")") == 0);
}

TEST_CASE("shutdown drops the frames that credits cannot pay for", "[engine_client_robustness]") {
    auto run = running_activity{};
    auto& test = run.test;
    for (auto step = 0; step < 6; ++step) { test.step(); }
    const auto held = test.server.held_frames();
    CHECK(held > 0);
    test.output.str("");
    CHECK(test.server.finish(test.output));
    // The interruption is told only if it can be paid for, and nothing blocks on the rest.
    CHECK(count_of(test.output.str(), R"("method":"bn.events")") == 0);
    CHECK(test.server.held_bytes() <= maximum_held_bytes);
    test.poll(rpc("bn.credit", R"({"frames":256})", "9"));
    CHECK(test.server.held_frames() == 0);
}

TEST_CASE(
    "a command's stages outlast the frames dropped for backpressure", "[engine_client_delivery]") {
    // Two credits pay for the validated and executing stages; every step after them is held.
    auto run = running_activity{};
    auto& test = run.test;
    SECTION("the command ends after a resync, before the client subscribes again") {
        for (auto step = 0; step < 300; ++step) { test.step(); }
        REQUIRE(contains(test.output.str(), R"("reason":"backpressure")"));
        test.output.str("");
        CHECK_FALSE(test.pump(rpc("bn.credit", R"({"frames":8})", "9")));
        CHECK(count_of(test.output.str(), R"("stage":"completed")") == 1);
        // The events stay stopped until the client subscribes.
        CHECK_FALSE(contains(test.output.str(), R"("method":"bn.events")"));
    }
    SECTION("the client subscribes again while the command's end waits for credits") {
        for (auto step = 0; step < 4; ++step) { test.step(); }
        test.output.str("");
        CHECK_FALSE(test.pump(subscribe + rpc("bn.credit", R"({"frames":8})", "9")));
        const auto out = test.output.str();
        REQUIRE(count_of(out, R"("stage":"completed")") == 1);
        // The snapshot replaces the held events, not the stage that follows it.
        CHECK(index_of(out, R"("method":"bn.snapshot.part")")
              < index_of(out, R"("stage":"completed")"));
        CHECK_FALSE(contains(out, R"("method":"bn.events")"));
    }
}

#if !defined(_WIN32)
namespace {
/// A hub on the controller fixture's session, with the test standing in for the game loop.
struct hub_rig {
    input_boundary boundary;
    fixture test;
    std::unique_ptr<bn::mcp::stdio_hub> hub;
    /// The engine's ends stay blocking, as a client's pipe is, and the test's ends do not wait.
    std::array<int, 2> to_engine{-1, -1};
    std::array<int, 2> from_engine{-1, -1};
    explicit hub_rig(const bn::mcp::stdio_options options = {}) {
        REQUIRE(test.authority.publish_boundary());
        auto server = std::make_unique<bn::mcp::engine_server>(
            bn::mcp::mcp_host{
                .submit = [this](const auto& input) { return test.queued = input, true; },
                .has_input = [this] { return !test.queued.empty(); },
            },
            bn::mcp::engine_options{.authority = &test.authority});
        REQUIRE(pipe(to_engine.data()) == 0);
        REQUIRE(pipe(from_engine.data()) == 0);
        REQUIRE(fcntl(to_engine[1], F_SETFL, O_NONBLOCK) == 0);
        REQUIRE(fcntl(from_engine[0], F_SETFL, O_NONBLOCK) == 0);
        hub = std::make_unique<
            bn::mcp::stdio_hub>(to_engine[0], from_engine[1], std::move(server), options);
        // A pipe this small fills at once, so the engine's output stalls without a big flood. The
        // hub asks for a larger one when it starts.
        REQUIRE(fcntl(from_engine[1], F_SETPIPE_SZ, 4096) == 4096);
    }
    ~hub_rig() {
        // The hub closes the engine's output end itself; the test's ends and the engine's input end
        // remain.
        for (const auto fd : {to_engine[0], to_engine[1], from_engine[0]}) {
            if (fd >= 0) { close(fd); }
        }
    }
    /// What the engine has written to the client since the last call.
    auto client_receive() -> std::string {
        auto text = std::string{};
        auto chunk = std::array<char, 65536>{};
        for (auto got = read(from_engine[0], chunk.data(), chunk.size()); got > 0;
             got = read(from_engine[0], chunk.data(), chunk.size())) {
            text.append(chunk.data(), static_cast<std::size_t>(got));
        }
        return text;
    }
    /// Sends all of `bytes` to the engine, which reads its input whenever the pipe is full.
    auto client_send(const std::string& bytes) -> void {
        for (auto sent = std::size_t{0}; sent < bytes.size();) {
            const auto wrote = write(to_engine[1], bytes.data() + sent, bytes.size() - sent);
            if (wrote > 0) { sent += static_cast<std::size_t>(wrote); }
            hub->service(0);
            hub->controller_ready();
        }
    }
    /// The game loop's turn: send what is pending.
    auto settle() -> void {
        for (auto round = 0; round < 3; ++round) { hub->service(20); }
    }
    /// Serve the client's whole frames the way a running activity does.
    auto poll_controller() -> void {
        while (hub->controller_ready()) {
            const auto leader = hub->controller();
            REQUIRE(leader);
            if (!leader->protocol.poll_input(leader->in, leader->out, test.errors)) { return; }
        }
    }
};
} // namespace

TEST_CASE(
    "stdio output that fills the pipe is delivered whole and in order once the client reads",
    "[engine_client_stdio]") {
    auto reference = fixture{};
    REQUIRE(reference.authority.publish_boundary());
    reference.poll(hello + subscribe);
    auto rig = hub_rig{{}};
    rig.client_send(hello + subscribe);
    rig.settle();
    rig.poll_controller();
    // The pipe holds 4 KiB, less than the snapshot: the rest waits in the hub, not in a blocked
    // write.
    auto received = std::string{};
    const auto lines = count_of(reference.output.str(), "\n");
    for (auto round = 0; round < 200 && count_of(received, "\n") < lines; ++round) {
        rig.hub->service(20);
        received += rig.client_receive();
    }
    CHECK(received.ends_with("\n"));
    CHECK(count_of(received, "\n") == lines);
    CHECK(count_of(received, R"("method":"bn.snapshot.part")")
          == count_of(reference.output.str(), R"("method":"bn.snapshot.part")"));
    CHECK(index_of(received, R"("id":1)") < index_of(received, R"("id":2)"));
    // The pipe the client handed over is not switched to non-blocking for whoever shares it.
    CHECK((fcntl(rig.from_engine[1], F_GETFL) & O_NONBLOCK) == 0);
}

TEST_CASE(
    "a stdio frame larger than the pipe reaches a reading client when it is flushed",
    "[engine_client_stdio]") {
    auto rig = hub_rig{{}};
    const auto leader = rig.hub->controller();
    REQUIRE(leader);
    // Four times the pipe, so a flush that writes only what the pipe takes leaves most of it.
    const auto frame =
        R"({"jsonrpc":"2.0","method":"bn.events","params":")" + std::string(16 * 1024, 'x')
        + R"("})";
    // The client reads as it does, on its own thread; the game computes its next step meanwhile and
    // serves the hub only at its next frame.
    const auto arrives_when_flushed = [&] {
        auto received = std::string{};
        auto reading = std::atomic<bool>{false};
        auto reader = std::thread([&] {
            reading = true;
            const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(100);
            while (!received.ends_with("\n") && std::chrono::steady_clock::now() < until) {
                received += rig.client_receive();
            }
        });
        while (!reading) { std::this_thread::yield(); }
        leader->out << frame << '\n' << std::flush;
        reader.join();
        const auto at_once = received.ends_with("\n");
        for (auto round = 0; round < 200 && !received.ends_with("\n"); ++round) {
            rig.hub->service(20);
            received += rig.client_receive();
        }
        CHECK(received == frame + "\n");
        return at_once;
    };
    // A busy machine can keep the client's thread from running for longer than a flush waits.
    auto arrived = false;
    for (auto attempt = 0; attempt < 50 && !arrived; ++attempt) {
        arrived = arrives_when_flushed();
    }
    CHECK(arrived);
}

TEST_CASE(
    "a stdio client that reads nothing holds up one frame for a moment, not every frame",
    "[engine_client_stdio]") {
    auto rig = hub_rig{{}};
    const auto leader = rig.hub->controller();
    REQUIRE(leader);
    const auto frame =
        R"({"jsonrpc":"2.0","method":"bn.events","params":")" + std::string(16 * 1024, 'x')
        + R"("})";
    const auto flush_time = [&] {
        const auto began = std::chrono::steady_clock::now();
        leader->out << frame << '\n' << std::flush;
        return std::chrono::steady_clock::now() - began;
    };
    const auto first = flush_time();
    CHECK(first >= std::chrono::milliseconds(5));
    CHECK(first < std::chrono::seconds(1));
    CHECK(flush_time() < std::chrono::milliseconds(5));
    // Once the client reads, both frames arrive whole and in order, and the next one is waited for
    // again.
    auto received = std::string{};
    for (auto round = 0; round < 200 && count_of(received, "\n") < 2; ++round) {
        rig.hub->service(20);
        received += rig.client_receive();
    }
    CHECK(received == frame + "\n" + frame + "\n");
    CHECK(flush_time() >= std::chrono::milliseconds(5));
}

TEST_CASE(
    "stdio requests are read while the client leaves the engine's output unread",
    "[engine_client_stdio]") {
    auto rig = hub_rig{{}};
    rig.client_send(hello + subscribe);
    rig.settle();
    rig.poll_controller();
    // The client reads nothing from here; the engine must still see what it sends.
    rig.client_send(rpc("bn.release", "{}", "8"));
    CHECK(rig.hub->wait_controller_ready(1000));
    const auto leader = rig.hub->controller();
    REQUIRE(leader);
    CHECK(leader->protocol.poll_input(leader->in, leader->out, rig.test.errors));
    auto received = rig.client_receive();
    for (auto round = 0; round < 50 && !contains(received, R"("id":8)"); ++round) {
        rig.hub->service(20);
        received += rig.client_receive();
    }
    CHECK(contains(received, R"("id":8,"result":{})"));
    // An oversized frame reaches the engine the same way, and ends the session.
    rig.client_send(rpc("bn.subscribe", "{}", "9"));
    rig.settle();
    rig.client_send(std::string(bn::mcp::jsonrpc::maximum_frame_bytes + 2, ' '));
    CHECK(rig.hub->wait_controller_ready(1000));
    // The subscribe sent first is served; the frame past the limit ends the session.
    while (leader->protocol.poll_input(leader->in, leader->out, rig.test.errors)) {}
    CHECK(leader->protocol.failed());
}

TEST_CASE(
    "stdio output unread past the bound ends the session with a reason", "[engine_client_stdio]") {
    auto rig = hub_rig{{.output_bound = 32 * 1024}};
    rig.client_send(hello + subscribe);
    rig.settle();
    rig.poll_controller();
    const auto leader = rig.hub->controller();
    REQUIRE(leader);
    for (auto step = 0; step < 5000 && !leader->protocol.failed(); ++step) {
        known_cells.push_back(static_cast<int>(known_cells.size()) + 1);
        static_cast<void>(leader->protocol.publish_step(leader->out));
    }
    CHECK(leader->protocol.failed());
    CHECK(contains(leader->protocol.end_reason(), "unwritable"));
    // A reader that fell behind, not one that left: the session keeps the game it ends.
    CHECK(rig.hub->controller_fell_behind());
}

TEST_CASE(
    "stdio whose reader left fails the stream instead of ending the process",
    "[engine_client_stdio]") {
    std::signal(SIGPIPE, SIG_IGN);
    auto rig = hub_rig{{}};
    close(rig.from_engine[0]);
    rig.from_engine[0] = -1;
    const auto leader = rig.hub->controller();
    REQUIRE(leader);
    rig.client_send(hello);
    CHECK(rig.hub->wait_controller_ready(1000));
    CHECK_FALSE(leader->protocol.poll_input(leader->in, leader->out, rig.test.errors));
    CHECK(leader->protocol.failed());
    CHECK_FALSE(rig.hub->controller_fell_behind());
}
#endif

/// Before a game is loaded the avatar is not one a panel can describe.
TEST_CASE("bn.panel.view waits for a game", "[mcp]") {
    const auto cleanup = on_out_of_scope([was = game_session::running()] {
        game_session::set_running(was);
    });
    game_session::set_running(false);
    auto boundary = input_boundary{};
    auto test = fixture{};

    CHECK_FALSE(test.pump(
        hello
        + rpc("bn.panel.view",
              R"({"epoch":")" + test.authority.epoch() + R"(","panel":"character"})", "4")));

    CHECK(contains(answer(test.output.str(), 4).at("error").dump(), "not_ready"));
}

namespace {

/// A square near the player with no note, and none left at the end. The server keeps notes that are
/// not saved while the world is open.
struct noted_square {
    tripoint_abs_omt at = get_avatar().abs_omt_pos() + tripoint(3, 2, 0);
    noted_square() { clear(); }
    ~noted_square() { clear(); }
    auto clear() const -> void { ACTIVE_OVERMAP_BUFFER.delete_note(at); }
    auto note() const -> std::string { return ACTIVE_OVERMAP_BUFFER.note(at); }
};

auto note_frame(
    const std::string& epoch, const tripoint_abs_omt& at, const nlohmann::json& change,
    const int id, const std::string& dim = {}) -> std::string {
    const auto params = nlohmann::json{
        {"epoch", epoch},
        {"at", {{"dim", dim}, {"x", at.x()}, {"y", at.y()}, {"z", at.z()}}},
        {"change", change}};
    return rpc("exp.overmap.note", params.dump(), std::to_string(id));
}

auto reason_of(const std::string& output, const int id) -> std::string {
    return answer(output, id).at("error").at("message").get<std::string>();
}

} // namespace

/// The settings window covers the same entries, in the same order, as the profile the engine saves.
/// Opening it during a question never authorizes an edit.
TEST_CASE("exp.options.profile describes saved choices without a menu", "[mcp][game_options]") {
    auto test = fixture{};
    const auto epoch = test.authority.epoch();
    const auto frame = [](const nlohmann::json& params, const int id) {
        return rpc("exp.options.profile", params.dump(), std::to_string(id));
    };
    const auto query = frame({{"epoch", epoch}}, 2);
    const auto turn = calendar::turn;
    const auto saved = [] {
        auto output = std::ostringstream{};
        auto writer = JsonOut(output);
        get_options().serialize(writer);
        return nlohmann::json::parse(output.str());
    };
    const auto before = saved();
    REQUIRE_FALSE(before.empty());
    SECTION("a question") {
        auto boundary = input_boundary{};
        test.pump(
            hello + query
            + frame({{"epoch", epoch}, {"id", "AUTOSAVE"}, {"was", "true"}, {"value", "false"}}, 3));
        const auto out = test.output.str();
        const auto rows = answer(out, 2).at("result").at("options");
        REQUIRE(rows.size() == before.size());
        for (const auto& row : rows) {
            CHECK_FALSE(row.contains("set"));
            CHECK(row.contains("refusal"));
        }
        CHECK(contains(answer(out, 3).at("error").dump(), "not_ready"));
    }
    SECTION("the map") {
        const auto boundary = map_boundary{};
        test.pump(
            hello + query + frame({{"epoch", "old"}}, 3)
            + frame({{"epoch", epoch}, {"value", "true"}}, 4)
            + frame({{"epoch", epoch}, {"id", "AUTOSAVE"}, {"was", true}, {"value", false}}, 5)
            + frame(
                {{"epoch", epoch},
                 {"id", "AUTOSAVE"},
                 {"was", "true"},
                 {"value", "false"},
                 {"path", "x"}},
                6));
        const auto out = test.output.str();
        const auto rows = answer(out, 2).at("result").at("options");
        REQUIRE(rows.size() == before.size());
        const auto available =
            answer(out, 1).at("result").at("capabilities").contains("game_options");
        for (auto i = std::size_t{}; i < rows.size(); ++i) {
            const auto& row = rows.at(i);
            const auto id = row.at("id").get<std::string>();
            CAPTURE(id);
            CHECK(row.at("id") == before.at(i).at("name"));
            if (!get_options().external_overrides.contains(id)) {
                CHECK(row.at("value") == before.at(i).at("value"));
            }
            CHECK(row.contains("set") != row.contains("refusal"));
            if (id == "COMPUTE_ACCELERATION" || id == "WORLD_END") {
                CHECK_FALSE(row.contains("set"));
            }
            if (id == "AUTOSAVE") { CHECK(row.contains("set") == available); }
            if (row.contains("set")) {
                CHECK(row.at("set").at("was") == row.at("value"));
                CHECK(row.at("set").at("id") == row.at("id"));
                CHECK(row.at("set").at("epoch").get<std::string>() == epoch);
            }
        }
        CHECK(contains(answer(out, 3).at("error").dump(), "stale_epoch"));
        for (const auto id : {4, 5, 6}) { CHECK(reason_of(out, id) == "Invalid params"); }
    }
    CHECK(saved() == before);
    CHECK(calendar::turn == turn);
    CHECK(test.queued.empty());
}

/// A client sees the actual profile choice but cannot write through a prompt or send a stale edit.
/// None of the rejected requests may reach the profile writer or spend a turn.
TEST_CASE("exp.options.autosave checks the offered choice at the boundary", "[mcp][autosave]") {
    const auto& option = get_options().get_option("AUTOSAVE");
    const auto enabled = option.value_as<bool>();
    const auto turn = calendar::turn;
    auto test = fixture{};
    const auto query = nlohmann::json{{"epoch", test.authority.epoch()}};
    const auto set =
        nlohmann::json{{"epoch", test.authority.epoch()}, {"was", enabled}, {"value", !enabled}};
    const auto frame = [](const nlohmann::json& args, const int id) {
        return rpc("exp.options.autosave", args.dump(), std::to_string(id));
    };
    SECTION("a prompt keeps the profile read-only") {
        auto boundary = input_boundary{};
        test.pump(hello + frame(query, 2) + frame(set, 3));
        const auto result = answer(test.output.str(), 2).at("result");
        CHECK(result.at("enabled") == enabled);
        CHECK(result.at("title").get<std::string>() == option.getMenuText());
        CHECK(result.at("tooltip").get<std::string>() == option.getTooltip());
        CHECK_FALSE(result.contains("set"));
        CHECK(contains(answer(test.output.str(), 3).at("error").dump(), "not_ready"));
    }
    SECTION("an activity is no input boundary") {
        const auto boundary = map_boundary{};
        REQUIRE(test.authority.publish_boundary());
        test.poll(hello + frame(query, 2) + frame(set, 3));
        CHECK_FALSE(answer(test.output.str(), 2).at("result").contains("set"));
        CHECK(contains(answer(test.output.str(), 3).at("error").dump(), "not_ready"));
    }
    SECTION("the client must return an offered change of this session") {
        const auto boundary = map_boundary{};
        auto stale = set;
        stale["was"] = !enabled;
        stale["value"] = enabled;
        auto text = set;
        text["value"] = "true";
        auto extra = set;
        extra["file"] = "elsewhere";
        auto partial = query;
        partial["value"] = !enabled;
        test.pump(
            hello + frame(query, 2) + frame(stale, 3) + frame({{"epoch", "old"}}, 4)
            + frame(text, 5) + frame(extra, 6) + frame(partial, 7));
        const auto out = test.output.str();
        if (answer(out, 1).at("result").at("capabilities").contains("game_autosave")) {
            CHECK(answer(out, 2).at("result").at("set") == set);
            CHECK(contains(answer(out, 3).at("error").dump(), "stale_revision"));
        } else {
            CHECK_FALSE(answer(out, 2).at("result").contains("set"));
            CHECK(contains(answer(out, 3).at("error").dump(), "not_ready"));
        }
        CHECK(contains(answer(out, 4).at("error").dump(), "stale_epoch"));
        for (const auto id : {5, 6, 7}) { CHECK(reason_of(out, id) == "Invalid params"); }
    }
    CHECK(get_option<bool>("AUTOSAVE") == enabled);
    CHECK(calendar::turn == turn);
    CHECK(test.queued.empty());
}

namespace {

/// A mark that `exp.overmap.` and its name reads and sets, as the game itself reads and sets it.
struct map_mark {
    std::string name;

    auto is_set(const tripoint_abs_omt& at) const -> bool {
        auto& buffer = ACTIVE_OVERMAP_BUFFER;
        return name == "path" ? buffer.is_path(at) : buffer.is_explored(at);
    }
    auto toggle(const tripoint_abs_omt& at) const -> void {
        auto& buffer = ACTIVE_OVERMAP_BUFFER;
        name == "path" ? buffer.toggle_path(at) : buffer.toggle_explored(at);
    }
};

} // namespace

/// A client may retry a lost response. Repeating a set or reading the mark leaves the revision
/// alone. The overmap screen and the client both see the same mark without spending a turn.
TEST_CASE(
    "exp.overmap.explored and exp.overmap.path read and set a mark once",
    "[mcp][overmap][notes][path]") {
    const auto mark = map_mark{.name = GENERATE(as<std::string>(), "explored", "path")};
    CAPTURE(mark.name);
    const auto boundary = map_boundary{};
    auto test = fixture{};
    REQUIRE(test.authority.publish_boundary());
    const auto at = get_avatar().abs_omt_pos();
    ACTIVE_OVERMAP_BUFFER.get_om_global(at);
    const auto initial = mark.is_set(at);
    const auto cleanup = on_out_of_scope([&] {
        if (mark.is_set(at) != initial) { mark.toggle(at); }
    });
    const auto turn = calendar::turn;
    const auto moves = get_avatar().get_moves();
    const auto position = nlohmann::json{{"dim", ""}, {"x", at.x()}, {"y", at.y()}, {"z", at.z()}};
    const auto read = nlohmann::json{{"epoch", test.authority.epoch()}, {"at", position}};
    auto set = read;
    set[mark.name] = !initial;
    const auto send = [&](const nlohmann::json& params, const int id) {
        test.poll(rpc("exp.overmap." + mark.name, params.dump(), std::to_string(id)));
        return answer(test.output.str(), id);
    };

    test.poll(hello);
    const auto capabilities = answer(test.output.str(), 1).at("result").at("capabilities");
    CHECK(capabilities.at("map_" + mark.name) == true);
    CHECK(send(read, 2).at("result").at(mark.name) == initial);
    const auto result = send(set, 3).at("result");
    CHECK(result.at("at") == position);
    CHECK(result.at(mark.name) == !initial);
    CHECK(mark.is_set(at) != initial);
    const auto after = test.authority.at();
    CHECK(send(set, 4).at("result") == result);
    CHECK(send(read, 5).at("result") == result);
    CHECK(test.authority.at() == after);

    set[mark.name] = initial;
    {
        g->get_active_world()->start_save_tx();
        const auto rollback = on_out_of_scope([] { g->get_active_world()->rollback_save_tx(); });
        CHECK(send(set, 6).contains("error"));
    }
    CHECK(mark.is_set(at) != initial);
    CHECK(send(set, 7).at("result").at(mark.name) == initial);
    CHECK(mark.is_set(at) == initial);
    CHECK(calendar::turn == turn);
    CHECK(get_avatar().get_moves() == moves);
    CHECK(test.queued.empty());
}

/// A stale window, an invalid target and an ambiguous edit must not touch a mark or create terrain.
TEST_CASE(
    "exp.overmap.explored and exp.overmap.path refuse invalid targets and edits",
    "[mcp][overmap][notes][path]") {
    const auto mark = map_mark{.name = GENERATE(as<std::string>(), "explored", "path")};
    CAPTURE(mark.name);
    const auto boundary = map_boundary{};
    auto test = fixture{};
    REQUIRE(test.authority.publish_boundary());
    const auto at = get_avatar().abs_omt_pos();
    auto& buffer = ACTIVE_OVERMAP_BUFFER;
    buffer.get_om_global(at);
    const auto initial = mark.is_set(at);
    const auto set = nlohmann::json{
        {"epoch", test.authority.epoch()},
        {"at", {{"dim", ""}, {"x", at.x()}, {"y", at.y()}, {"z", at.z()}}},
        {mark.name, !initial}};
    test.poll(hello);
    const auto refused = [&](const nlohmann::json& params, const int id) {
        test.poll(rpc("exp.overmap." + mark.name, params.dump(), std::to_string(id)));
        return answer(test.output.str(), id).at("error");
    };
    auto invalid = set;
    invalid["epoch"] = "epoch:old";
    CHECK(contains(refused(invalid, 2).dump(), "stale_epoch"));
    invalid = set;
    invalid[mark.name] = 1;
    CHECK(refused(invalid, 3).at("code") == -32602);
    invalid = set;
    // Each method knows its own mark only.
    invalid[mark.name == "path" ? "explored" : "path"] = true;
    CHECK(refused(invalid, 4).at("code") == -32602);
    invalid = set;
    invalid["at"]["z"] = OVERMAP_HEIGHT + 1;
    CHECK(refused(invalid, 5).at("code") == -32602);
    invalid = set;
    invalid["at"]["dim"] = "other";
    CHECK(refused(invalid, 6).at("message") == "That square is in another dimension.");
    invalid = set;
    invalid["at"]["x"] = 1 << 23;
    const auto count = buffer.loaded_overmaps().size();
    CHECK(refused(invalid, 7).contains("message"));
    invalid.erase(mark.name);
    CHECK(refused(invalid, 8).contains("message"));
    CHECK(buffer.loaded_overmaps().size() == count);
    invalid = set;
    invalid["at"]["x"] = std::numeric_limits<unsigned long long>::max();
    CHECK(refused(invalid, 10).at("code") == -32602);
    invalid = set;
    invalid["at"]["extra"] = 1;
    CHECK(refused(invalid, 11).at("code") == -32602);
    CHECK(mark.is_set(at) == initial);
    game_session::set_running(false);
    REQUIRE(test.authority.publish_boundary());
    auto menu = set;
    menu["epoch"] = test.authority.epoch();
    CHECK(contains(refused(menu, 9).dump(), "not_ready"));
}

/// A client window changes notes while the game goes on: no screen opens, no time passes and the
/// character spends no moves, also in the middle of a turn.
TEST_CASE("exp.overmap.note changes a note in the middle of a turn", "[mcp][overmap][notes]") {
    const auto boundary = map_boundary{};
    const auto square = noted_square{};
    auto test = fixture{};
    REQUIRE(test.authority.publish_boundary());
    const auto turn = calendar::turn;
    const auto moves = get_avatar().get_moves();
    const auto screen = engine_client::top_screen(*test.authority.boundary()).screen_id;
    const auto epoch = test.authority.epoch();
    const auto set = [&](const std::string& text, const int id) {
        return note_frame(epoch, square.at, {{"set", text}}, id);
    };

    // poll() serves a request while an activity runs.
    test.poll(hello);
    test.poll(set("S:R;cache", 3));
    CHECK(answer(test.output.str(), 3).at("result") == nlohmann::json::object());
    CHECK(square.note() == "S:R;cache");

    test.poll(note_frame(epoch, square.at, {{"danger", {{"on", true}, {"radius", 2}}}}, 4));
    CHECK(ACTIVE_OVERMAP_BUFFER.is_marked_dangerous(square.at));

    // `was` is the server's to check.
    auto edit = nlohmann::json::parse(set("edited", 5));
    edit["params"]["was"] = "not what the game has";
    test.poll(edit.dump() + "\n");
    CHECK(square.note() == "edited");

    test.poll(note_frame(epoch, square.at, "delete", 6));
    CHECK(answer(test.output.str(), 6).at("result") == nlohmann::json::object());
    CHECK(square.note().empty());

    CHECK(calendar::turn == turn);
    CHECK(get_avatar().get_moves() == moves);
    CHECK(engine_client::top_screen(*test.authority.boundary()).screen_id == screen);
}

/// The reason of a refusal goes to the client, and the game shows nothing of its own.
TEST_CASE("exp.overmap.note refuses with a reason and changes nothing", "[mcp][overmap][notes]") {
    const auto boundary = map_boundary{};
    const auto square = noted_square{};
    auto test = fixture{};
    REQUIRE(test.authority.publish_boundary());
    ACTIVE_OVERMAP_BUFFER.add_note(square.at, "kept");
    const auto epoch = test.authority.epoch();
    const auto frame = [&](const nlohmann::json& change, const int id) {
        return note_frame(epoch, square.at, change, id);
    };
    const auto elsewhere = square.at + tripoint_east;
    test.poll(hello);

    {
        g->get_active_world()->start_save_tx();
        const auto end_save = on_out_of_scope([] { g->get_active_world()->rollback_save_tx(); });
        test.poll(frame({{"set", "lost"}}, 3));
    }
    CHECK_FALSE(reason_of(test.output.str(), 3).empty());
    CHECK(reason_of(test.output.str(), 3) != "Engine contract error");
    test.poll(note_frame(epoch, elsewhere, "delete", 4));
    CHECK(reason_of(test.output.str(), 4) == "There is no note on this square.");
    test.poll(note_frame(epoch, square.at, {{"set", "lost"}}, 5, "other"));
    CHECK(reason_of(test.output.str(), 5) == "That square is in another dimension.");
    test.poll(note_frame("epoch:old", square.at, "delete", 6));
    CHECK(contains(answer(test.output.str(), 6).at("error").dump(), "stale_epoch"));

    auto above = square.at;
    above.z() = OVERMAP_HEIGHT + 1;
    test.poll(note_frame(epoch, above, "delete", 7));
    auto unknown = nlohmann::json::parse(frame("delete", 8));
    unknown["params"]["selected"] = true;
    test.poll(unknown.dump() + "\n");
    test.poll(frame({{"set", ""}}, 9));
    test.poll(frame({{"set", "x"}, {"danger", {{"on", true}, {"radius", 1}}}}, 10));
    test.poll(frame({{"danger", {{"on", true}}}}, 11));
    test.poll(frame({{"danger", {{"on", true}, {"radius", -1}}}}, 12));
    test.poll(frame("erase", 13));
    for (const auto id : {7, 8, 9, 10, 11, 12, 13}) {
        CAPTURE(id);
        CHECK(reason_of(test.output.str(), id) == "Invalid params");
    }

    // No game is loaded.
    game_session::set_running(false);
    REQUIRE(test.authority.publish_boundary());
    test.poll(note_frame(test.authority.epoch(), square.at, "delete", 14));
    CHECK(contains(answer(test.output.str(), 14).at("error").dump(), "not_ready"));

    CHECK(square.note() == "kept");
    CHECK_FALSE(ACTIVE_OVERMAP_BUFFER.is_marked_dangerous(square.at));
}

/// A request between two steps of a held walk is served, and the walk goes on.
TEST_CASE("a held walk goes on while a note changes", "[mcp][overmap][notes]") {
    const auto boundary = map_boundary{};
    const auto square = noted_square{};
    avatar_x = 0;
    auto walk = held_walk{};
    REQUIRE(walk.test.authority.publish_boundary());
    walk.in << hello << walk.hold();
    REQUIRE(walk.prompt());
    walk.take_step();

    walk.in << note_frame(walk.test.authority.epoch(), square.at, {{"set", "on the way"}}, 7);
    REQUIRE(walk.prompt());
    CHECK(square.note() == "on the way");
    CHECK(answer(walk.test.output.str(), 7).at("result") == nlohmann::json::object());
    walk.take_step();
    REQUIRE(walk.prompt());
    walk.take_step();
    CHECK(walk.steps == 3);
}
