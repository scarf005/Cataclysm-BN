#include "engine_client/calculation.h"

#if defined(__unix__) || defined(__APPLE__)
#    include "calendar.h"
#    include "cata_utility.h"
#    include "catch/catch.hpp"
#    include "debug.h"
#    include "debug_log_capture.h"
#    include "map/mapbuffer_registry.h"
#    include "map/mapdata.h"
#    include "mapgen/map_extras.h"
#    include "mapgen/mapgen_constructor.h"
#    include "overmap/overmapbuffer.h"
#    include "state_helpers.h"
#    include "thread_pool.h"
#    include "trap.h"
#    include "type_id.h"

#    include <algorithm>
#    include <atomic>
#    include <chrono>
#    include <functional>
#    include <netinet/in.h>
#    include <poll.h>
#    include <string>
#    include <sys/socket.h>
#    include <thread>
#    include <unistd.h>
#    include <vector>

namespace {
using nlohmann::json;

/// Returns the line to send back for one request. An empty line closes the connection.
using script = std::function<auto(const json& request)->std::string>;

auto line_of(const json& request, const json& rest) -> std::string {
    auto reply = json{{"jsonrpc", "2.0"}, {"id", request.at("id")}};
    reply.update(rest);
    return reply.dump() + "\n";
}

/// A server that greets with any token and answers calculations from a script, one connection at a
/// time. The configured server returns when it is destroyed.
struct scripted_server {
    explicit scripted_server(script answer) {
        listener = socket(AF_INET, SOCK_STREAM, 0);
        auto address = sockaddr_in{};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        auto size = socklen_t{sizeof(address)};
        REQUIRE(bind(listener, reinterpret_cast<const sockaddr*>(&address), size) == 0);
        REQUIRE(listen(listener, 8) == 0);
        REQUIRE(getsockname(listener, reinterpret_cast<sockaddr*>(&address), &size) == 0);
        calculation::use_server({.port = ntohs(address.sin_port), .token = "secret"});
        thread = std::jthread([this, answer = std::move(answer)](const std::stop_token& stop) {
            while (wait_for(listener, stop)) {
                serve(accept(listener, nullptr, nullptr), answer, stop);
            }
        });
    }
    scripted_server(const scripted_server&) = delete;
    auto operator=(const scripted_server&) -> scripted_server& = delete;
    ~scripted_server() {
        thread.request_stop();
        thread.join();
        close(listener);
        calculation::use_server(calculation::configured_server());
    }

    /// The connections accepted so far. Read it after an answer has arrived.
    int connections = 0;

private:
    static auto wait_for(int handle, const std::stop_token& stop) -> bool {
        while (!stop.stop_requested()) {
            auto ready = pollfd{.fd = handle, .events = POLLIN, .revents = 0};
            if (poll(&ready, 1, 20) > 0) { return true; }
        }
        return false;
    }

    auto serve(int peer, const script& answer, const std::stop_token& stop) -> void {
        ++connections;
        const auto cleanup = on_out_of_scope([peer] { close(peer); });
        auto line = std::string{};
        auto c = char{};
        while (wait_for(peer, stop) && recv(peer, &c, 1, 0) == 1) {
            if (c != '\n') {
                line += c;
                continue;
            }
            const auto request = json::parse(line);
            line.clear();
            const auto reply =
                request.at("method") == "exp.calc.hello"
                    ? line_of(request, {{"result", {{"version", 1}}}})
                    : answer(request);
            if (reply.empty()) { return; }
            send(peer, reply.data(), reply.size(), 0);
        }
    }

    int listener = -1;
    std::jthread thread;
};

/// A square of grass with an oak, a later pine, a shrub and a young tree.
struct planted_tile {
    planted_tile(): ground(MAPBUFFER_REGISTRY.get(mapbuffer_registry::primary_dimension_id())) {
        ground.reset_scratch_omt(omt, ter_id("t_grass"), f_null, tr_null);
        ACTIVE_OVERMAP_BUFFER.delete_extra(omt);
        ground.ter_set(point_omt_ms(0, 23), ter_id("t_tree"));
        ground.ter_set(point_omt_ms(1, 0), ter_id("t_tree_pine"));
        ground.ter_set(point_omt_ms(4, 4), ter_id("t_shrub"));
        ground.ter_set(point_omt_ms(5, 5), ter_id("t_tree_young"));
    }

    auto terrains() const -> std::vector<ter_id> {
        auto found = std::vector<ter_id>{};
        for (auto x = 0; x < 24; ++x) {
            for (auto y = 0; y < 24; ++y) { found.push_back(ground.ter(point_omt_ms(x, y))); }
        }
        return found;
    }

    auto grow() -> void { MapExtras::apply_function("mx_grove", ground, omt); }
    auto recorded() const -> bool { return ACTIVE_OVERMAP_BUFFER.has_extra(omt); }

    tripoint_abs_omt omt{90, 90, 0};
    mapgen_constructor ground;
};
} // namespace

/// Grows a grove through the public name of the map extra, as map generation and mods do.
/// Started by `exp-server --calculate-for`, this asks the real server. Otherwise a script gives the
/// answer that the real one gives. Either way the last tree in column order must win, the grass
/// must stay, and the overmap must record the extra. A young tree stays, because no terrain gets
/// TFLAG_YOUNG.
TEST_CASE("mx_grove turns trees and shrubs into the last tree", "[calculation][map_extra]") {
    clear_all_state();
    auto script_server = std::optional<scripted_server>{};
    if (calculation::configured_server().port == 0) {
        script_server.emplace([](const json& request) {
            const auto& input = request.at("params");
            CHECK(request.at("method") == "mapgen.grove/1");
            CHECK(input.at("cells").size() == 576);
            CHECK(input.at("kinds").at(input.at("cells").at(24).get<int>()).at("tree") == true);
            CHECK(input.at("kinds").at(input.at("cells").at(100).get<int>()).at("shrub") == true);
            const auto grove = json{{"kind", input.at("cells").at(24)}, {"cells", {23, 24, 100}}};
            return line_of(request, {{"result", grove}});
        });
    }
    auto tile = planted_tile{};
    auto expected = tile.terrains();
    for (const auto square : {23, 24, 100}) { expected.at(square) = ter_id("t_tree_pine"); }
    tile.grow();
    CHECK(tile.terrains() == expected);
    CHECK(tile.recorded());
}

/// Without a tree there is no grove: the ground stays and the overmap records nothing.
/// This is an ordinary answer, so nobody hears of a failure.
TEST_CASE("mx_grove without a tree changes and records nothing", "[calculation][map_extra]") {
    clear_all_state();
    auto script_server = std::optional<scripted_server>{};
    if (calculation::configured_server().port == 0) {
        script_server.emplace([](const json& request) {
            return line_of(request, {{"result", nullptr}});
        });
    }
    auto tile = planted_tile{};
    tile.ground.ter_set(point_omt_ms(0, 23), ter_id("t_grass"));
    tile.ground.ter_set(point_omt_ms(1, 0), ter_id("t_grass"));
    const auto before = tile.terrains();
    CHECK(capture_debugmsg_during([&] { tile.grow(); }).empty());
    CHECK(tile.terrains() == before);
    CHECK_FALSE(tile.recorded());
}

/// Every wrong answer must leave all 576 squares and the overmap alone and reach the player as an
/// error. The last answers are right except for one square, which would show a half-written grove.
TEST_CASE("a failed grove leaves the forest whole and is reported", "[calculation][map_extra]") {
    clear_all_state();
    const auto result = [](json value) -> script {
        return [value = std::move(value)](const json& request) {
            return line_of(request, {{"result", value}});
        };
    };
    const auto text = [](std::string line) -> script {
        return [line = std::move(line)](const json&) { return line; };
    };
    const auto answers = std::vector<script>{
        text(""),
        text("not json\n"),
        text("{\"jsonrpc\":\"2.0\",\"id\":0,\"result\":null}\n"),
        text("[]\n"),
        [](const json& request) { return line_of(request, json::object()); },
        [](const json& request) {
            return line_of(request, {{"error", {{"code", -32601}, {"message", "unknown"}}}});
        },
        [](const json& request) { return line_of(request, {{"result", nullptr}}) + "more\n"; },
        result(7),
        result({{"kind", 1}}),
        result({{"kind", 99}, {"cells", {1}}}),
        result({{"kind", -1}, {"cells", {1}}}),
        result({{"kind", 1}, {"cells", {1, 576}}}),
        result({{"kind", 1}, {"cells", {1, -1}}}),
        result({{"kind", 1}, {"cells", {1, "2"}}}),
    };
    for (auto i = size_t{0}; i < answers.size(); ++i) {
        CAPTURE(i);
        const auto server = scripted_server(answers.at(i));
        auto tile = planted_tile{};
        const auto before = tile.terrains();
        const auto message = capture_debugmsg_during([&] { tile.grow(); });
        CHECK(message.find("mapgen.grove/1") != std::string::npos);
        CHECK(message.find("secret") == std::string::npos);
        CHECK(tile.terrains() == before);
        CHECK_FALSE(tile.recorded());
    }
}

/// Map generation runs on worker threads, which cannot show a message. Their report must reach the
/// player on the main thread, and only once.
TEST_CASE("a failure on a worker thread is shown on the main thread", "[calculation]") {
    const auto server = scripted_server([](const json&) { return std::string{}; });
    const auto fail = [] {
        calculation::report("test.worker/1", "first");
        calculation::report("test.worker/1", "second");
    };
    auto& pool = get_thread_pool();
    REQUIRE(pool.num_workers() > 0);
    const auto logged = capture_debug_errors_during([&] { pool.submit_returning(fail).get(); });
    CHECK(logged.find("first") != std::string::npos);
    CHECK(logged.find("second") != std::string::npos);
    const auto shown = capture_debugmsg_during([] { calculation::show_worker_reports(); });
    CHECK(shown.find("first") != std::string::npos);
    CHECK(shown.find("second") == std::string::npos);
    CHECK(capture_debugmsg_during([] { calculation::show_worker_reports(); }).empty());
}

/// A connection stays open between calculations. If the server closed it, the engine asks once more
/// on a new one, because a calculation may run twice.
TEST_CASE("a calculation survives the loss of an idle connection", "[calculation]") {
    auto asked = 0;
    auto ids = std::vector<json>{};
    const auto server = scripted_server([&](const json& request) {
        ids.push_back(request.at("id"));
        return ++asked == 3 ? std::string{} : line_of(request, {{"result", asked}});
    });
    CHECK(calculation::ask("test/1", nullptr) == json(1));
    CHECK(calculation::ask("test/1", nullptr) == json(2));
    CHECK(server.connections == 1);
    CHECK(calculation::ask("test/1", nullptr) == json(4));
    CHECK(server.connections == 2);
    // The repeat names the same request.
    REQUIRE(ids.size() == 4);
    CHECK(ids.at(1) != ids.at(2));
    CHECK(ids.at(2) == ids.at(3));
}

/// The port of a session that ended refuses connections. The wait must be short, and later requests
/// must not try again.
TEST_CASE("a calculation fails at once when the server is gone", "[calculation]") {
    const auto restore = on_out_of_scope([] {
        calculation::use_server(calculation::configured_server());
    });
    // A socket that is bound but does not listen keeps the port and refuses.
    const auto holder = socket(AF_INET, SOCK_STREAM, 0);
    const auto cleanup = on_out_of_scope([holder] { close(holder); });
    auto address = sockaddr_in{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    auto size = socklen_t{sizeof(address)};
    REQUIRE(bind(holder, reinterpret_cast<const sockaddr*>(&address), size) == 0);
    REQUIRE(getsockname(holder, reinterpret_cast<sockaddr*>(&address), &size) == 0);
    calculation::use_server({.port = ntohs(address.sin_port), .token = "secret"});
    const auto start = std::chrono::steady_clock::now();
    CHECK(calculation::ask("test/1", nullptr).error() == "could not connect to the server");
    CHECK(calculation::ask("test/1", nullptr).error() == "the server is gone");
    CHECK(std::chrono::steady_clock::now() - start < std::chrono::seconds(4));
}

/// A security program can drop connections instead of refusing them. Only the first calculation may
/// wait for that: at most its 5 seconds, and nothing for the later ones.
TEST_CASE("a calculation does not wait twice for a server that takes nobody", "[calculation]") {
    const auto restore = on_out_of_scope([] {
        calculation::use_server(calculation::configured_server());
    });
    const auto listener = socket(AF_INET, SOCK_STREAM, 0);
    auto address = sockaddr_in{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    auto size = socklen_t{sizeof(address)};
    REQUIRE(bind(listener, reinterpret_cast<const sockaddr*>(&address), size) == 0);
    REQUIRE(listen(listener, 0) == 0);
    REQUIRE(getsockname(listener, reinterpret_cast<sockaddr*>(&address), &size) == 0);
    // Nobody accepts, so after a few of these the system drops every new connection.
    auto waiting = std::vector<int>{listener};
    const auto cleanup = on_out_of_scope([&] { std::ranges::for_each(waiting, close); });
    for (auto i = 0; i < 4; ++i) {
        waiting.push_back(socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK, 0));
        connect(waiting.back(), reinterpret_cast<const sockaddr*>(&address), size);
    }
    calculation::use_server({.port = ntohs(address.sin_port), .token = "secret"});
    const auto start = std::chrono::steady_clock::now();
    CHECK_FALSE(calculation::ask("test/1", nullptr).has_value());
    CHECK(calculation::ask("test/1", nullptr).error() == "the server is gone");
    CHECK(std::chrono::steady_clock::now() - start < std::chrono::seconds(8));
}

/// Mods name weather types and patterns, and nothing checks that these names are UTF-8.
TEST_CASE("a name that is not UTF-8 is an error and no exception", "[calculation]") {
    auto asked = 0;
    const auto server = scripted_server([&](const json& request) {
        ++asked;
        return line_of(request, {{"result", 1}});
    });
    const auto answer = calculation::ask("test/1", json{{"id", "\xff"}});
    REQUIRE_FALSE(answer.has_value());
    CHECK(answer.error().contains("cannot be written"));
    CHECK(calculation::ask("test/1", nullptr) == json(1));
    CHECK(asked == 1);
}

/// Measures the wait of map generation for the real server, alone and with eight threads at once.
/// Run it with `exp-server --calculate-for cata_test-mcp "[calculation_latency]"`.
TEST_CASE("calculation latency", "[.][calculation_latency]") {
    REQUIRE(calculation::configured_server().port != 0);
    const auto plant = [](bool tree) {
        return json{{"tree", tree}, {"shrub", false}, {"young", false}};
    };
    auto cells = std::vector<int>(576);
    cells.at(300) = 1;
    const auto input = json{{"kinds", {plant(false), plant(true)}}, {"cells", cells}};
    const auto expected = json{{"kind", 1}, {"cells", {300}}};
    for (const auto thread_count : {1, 8}) {
        constexpr auto requests = 2000;
        auto times = std::vector<std::vector<double>>(thread_count);
        auto wrong = std::atomic<int>{0};
        {
            auto threads = std::vector<std::jthread>{};
            for (auto& own : times) {
                threads.emplace_back([&] {
                    for (auto i = 0; i < requests; ++i) {
                        const auto start = std::chrono::steady_clock::now();
                        if (calculation::ask("mapgen.grove/1", input) != expected) { ++wrong; }
                        const auto end = std::chrono::steady_clock::now();
                        own.push_back(
                            std::chrono::duration<double, std::micro>(end - start).count());
                    }
                });
            }
        }
        CHECK(wrong == 0);
        auto all = std::vector<double>{};
        for (const auto& own : times) { all.insert(all.end(), own.begin(), own.end()); }
        std::ranges::sort(all);
        const auto at = [&](double part) { return all.at(static_cast<size_t>(part * all.size())); };
        cata_printf("%d threads: p50 %.0f us, p95 %.0f us, p99 %.0f us, max %.0f us\n",
                    thread_count, at(0.5), at(0.95), at(0.99), all.back());
    }
}
#endif
