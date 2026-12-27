#include "engine_client/calculation.h"
#include "game/temperatures.h"

#include <map>

#if defined(__unix__) || defined(__APPLE__)
#    include "activity_handlers.h"
#    include "avatar.h"
#    include "cached_options.h"
#    include "calendar.h"
#    include "cata_utility.h"
#    include "catacharset.h"
#    include "catch/catch.hpp"
#    include "client_screen_support.h"
#    include "debug.h"
#    include "debug_log_capture.h"
#    include "distribution_grid.h"
#    include "engine_client/engine_client_component.h"
#    include "engine_client/engine_client_session.h"
#    include "engine_client/game_session.h"
#    include "engine_client/server_screen.h"
#    include "event/records.h"
#    include "filesystem.h"
#    include "forked_process.h"
#    include "fresh_world.h"
#    include "game.h"
#    include "game/creation.h"
#    include "game_client/loading_ui_client.h"
#    include "game_constants.h"
#    include "item.h"
#    include "json.h"
#    include "map/map.h"
#    include "map/mapbuffer.h"
#    include "map/mapbuffer_registry.h"
#    include "map/mapdata.h"
#    include "map/submap.h"
#    include "map_helpers.h"
#    include "map_iterator.h"
#    include "mapgen/map_extras.h"
#    include "mapgen/mapgen.h"
#    include "mapgen/mapgen_constructor.h"
#    include "mapgen/mapgen_server.h"
#    include "mcp/mcp_engine_server.h"
#    include "morale.h"
#    include "newcharacter.h"
#    include "overmap/discovery.h"
#    include "overmap/exploration.h"
#    include "overmap/overmap.h"
#    include "overmap/overmap_notes.h"
#    include "overmap/overmap_place.h"
#    include "overmap/overmap_special.h"
#    include "overmap/overmap_walk.h"
#    include "overmap/overmapbuffer.h"
#    include "overmap/overmapbuffer_registry.h"
#    include "overmap/simple_pathfinding.h"
#    include "player_activity.h"
#    include "rot.h"
#    include "scenario.h"
#    include "state_helpers.h"
#    include "thread_pool.h"
#    include "trap.h"
#    include "type_id.h"
#    include "vehicle/vehicle.h"
#    include "vehicle/vpart_position.h"
#    include "weather/weather_gen.h"
#    include "world.h"

#    include <algorithm>
#    include <atomic>
#    include <chrono>
#    include <csignal>
#    include <fcntl.h>
#    include <functional>
#    include <future>
#    include <memory>
#    include <netinet/in.h>
#    include <optional>
#    include <poll.h>
#    include <sstream>
#    include <string>
#    include <sys/socket.h>
#    include <sys/wait.h>
#    include <thread>
#    include <unistd.h>
#    include <utility>
#    include <vector>

namespace {
using nlohmann::json;

/// Returns the line to send back for one request. An empty line closes the connection.
using script = std::function<auto(const json& request)->std::string>;
/// The same, and `tell` sends a line before that.
using telling_script = std::function<
    auto(const json& request, const std::function<auto(const std::string&)->void>& tell)
        ->std::string>;

auto line_of(const json& request, const json& rest) -> std::string {
    auto reply = json{{"jsonrpc", "2.0"}, {"id", request.at("id")}};
    reply.update(rest);
    return reply.dump() + "\n";
}

const auto no_notes = std::vector<json>(OVERMAP_LAYERS, json::array());
const auto no_marks =
    std::vector<json>(OVERMAP_LAYERS, json::array({json::array({false, OMAPX * OMAPY})}));

/// Agrees to a discovery, as exp-server does.
auto agree_to_discovery(const json& request) -> std::string {
    const auto& params = request.at("params");
    auto count = 0;
    for (const auto& run : params.at("runs")) { count += run.at(1).get<int>(); }
    return line_of(request, {{"result", {{"value", params.at("value")}, {"count", count}}}});
}
/// Answers the discoveries of every scripted server. Change it only while there is none.
auto on_discover = script(agree_to_discovery);

/// A server that greets with any token and answers calculations from a script, one connection at a
/// time. The configured server returns when it is destroyed.
struct scripted_server {
    using duration = std::chrono::milliseconds;
    explicit scripted_server(script answer, duration patience = std::chrono::seconds(60))
        : scripted_server(
              telling_script([answer = std::move(answer)](const json& request, const auto&) {
                  return answer(request);
              }),
              patience) {}
    explicit scripted_server(telling_script answer, duration patience = std::chrono::seconds(60)) {
        listener = socket(AF_INET, SOCK_STREAM, 0);
        auto address = sockaddr_in{};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        auto size = socklen_t{sizeof(address)};
        REQUIRE(bind(listener, reinterpret_cast<const sockaddr*>(&address), size) == 0);
        REQUIRE(listen(listener, 8) == 0);
        REQUIRE(getsockname(listener, reinterpret_cast<sockaddr*>(&address), &size) == 0);
        // The first event of a process sends the definitions, which no script expects.
        records::check_definitions();
        calculation::use_server(
            {.port = ntohs(address.sin_port), .token = "secret", .patience = patience});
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

    auto serve(int peer, const telling_script& answer, const std::stop_token& stop) -> void {
        ++connections;
        const auto cleanup = on_out_of_scope([peer] { close(peer); });
        const auto tell = [peer](const std::string& text) {
#    if defined(MSG_NOSIGNAL)
            send(peer, text.data(), text.size(), MSG_NOSIGNAL);
#    else
            send(peer, text.data(), text.size(), 0);
#    endif
        };
        auto line = std::string{};
        auto c = char{};
        while (wait_for(peer, stop) && recv(peer, &c, 1, 0) == 1) {
            if (c != '\n') {
                line += c;
                continue;
            }
            const auto request = json::parse(line);
            line.clear();
            if (request.contains("bytes")) {
                auto left = request.at("bytes").get<size_t>();
                while (left > 0 && wait_for(peer, stop)) {
                    auto sink = std::array<char, 4096>{};
                    const auto got = recv(peer, sink.data(), std::min(sink.size(), left), 0);
                    if (got <= 0) { return; }
                    left -= static_cast<size_t>(got);
                }
            }
            const auto method = request.at("method").get<std::string>();
            // Every overmap that opens asks for its notes and registers with the store, and the
            // game shows land by itself. The scripts are about other requests.
            const auto reply =
                method == "exp.calc.hello" ? line_of(request, {{"result", {{"version", 1}}}})
                : method == "notes.read"
                    ? line_of(request,
                              {{"result",
                                {{"levels", no_notes},
                                 {"extras", no_notes},
                                 {"explored", no_marks},
                                 {"visible", no_marks},
                                 {"path", no_marks}}}})
                : method == "notes.discover" ? on_discover(request)
                : method.starts_with("overmaps.")
                    ? line_of(request, {{"result", json::object()}})
                    : answer(request, tell);
            if (reply.empty()) { return; }
            tell(reply);
        }
    }

    int listener = -1;
    std::jthread thread;
};

/// Answers every weather request: each air sample has its own number of m°C above 10 °C, and the
/// first weather type fits everywhere.
auto fake_weather(const json& request) -> std::string {
    const auto& input = request.at("params");
    auto count = 0;
    for (const auto& track : input.at("tracks")) { count += track.at("count").get<int>(); }
    const auto want = input.at("want").get<std::string>();
    auto samples = json::array();
    for (auto i = 0; i < count; ++i) {
        const auto air = json{
            {"temperature_mc", 10'000 + i}, {"humidity", 50.0},
            {"pressure", 1000.0},           {"wind_kmh", 7.0},
            {"wind_direction", 90},         {"acidic", false}};
        samples.push_back(want == "point" ? json{air, 0} : json(10'000 + i));
    }
    const auto result =
        want == "point" ? json{{"points", samples}}
        : want == "kind"
            ? json{{"kinds", {{count, 0}}}}
            : json{{"temperature_mc", samples}};
    return line_of(request, {{"result", result}});
}

} // namespace

/// Roll a profession with fewer tabs while on Overview. The player must still see
/// Overview and be able to cancel rather than starting a game without confirming.
TEST_CASE("a reroll with fewer tabs stays on overview", "[new_character][creation_choices]") {
    using namespace client_screen_test;
    clear_all_state();
    // Restore the name before clearing the map. Without a save id the name owns the notes.
    const auto cleanup = on_out_of_scope([] { clear_all_state(); });
    auto& you = get_avatar();
    const auto restore = restore_on_out_of_scope<const scenario*>(g->scen);
    const auto restore_name = restore_on_out_of_scope<std::string>(you.name);
    const auto restore_prof = restore_on_out_of_scope<profession_id>(you.prof);
    const auto restore_male = restore_on_out_of_scope<bool>(you.male);
    // The definition cache outlives the scripted connection. Register on the real server first.
    auto points = points_left{};
    REQUIRE(creation::change(you, points, "custom"));
    const auto guard = screen_guard{};
    const auto server = scripted_server([](const json& request) {
        if (request.at("method") == "creation.define/1") {
            return line_of(request, {{"result", {{"warnings", json::array()}}}});
        }
        if (request.at("method") != "creation.act/1") { return std::string{}; }
        const auto& params = request.at("params");
        auto result = params.at("template");
        const auto shorter = params.at("act").at("roll").at("any_scenario") == false;
        result[1]["profession"] = shorter ? "test_choice_no_bionics" : "unemployed";
        result[1]["scenario"] = "test_shared_trait";
        result[1]["name"] = "Ada";
        return line_of(request, {{"result", result}});
    });
    auto stage = 0;
    auto made = true;
    open_stack([&] { made = you.create(character_type::RANDOM); },
               [&](const snapshot_t& snapshot, const screen_view& screen) {
                   if (snapshot.context == "YESNO") { return choose(snapshot, "option:0"); }
                   REQUIRE(screen.root);
                   REQUIRE(engine_client::find_component(*screen.root, "newchar:overview"));
                   const auto* tabs = engine_client::find_component(*screen.root, "newchar:tabs");
                   REQUIRE(tabs);
                   const auto& list = std::get<engine_client::tabs_body>(tabs->body).tabs;
                   const auto bionics = std::ranges::any_of(list, [](const auto& tab) {
                       return tab.id == "bionics";
                   });
                   REQUIRE(stage < 2);
                   CHECK(bionics == (stage == 0));
                   return run_action(stage++ == 0 ? "REROLL_CHARACTER" : "QUIT");
               });
    CHECK(stage == 2);
    CHECK_FALSE(made);
}

/// A bad answer must leave the previous character playable. Send an incomplete template or
/// fail partway through the points header, after one field has already changed.
TEST_CASE("a malformed character answer preserves the draft", "[calculation][new_character]") {
    clear_all_state();
    const auto restore = restore_on_out_of_scope<const scenario*>(g->scen);
    g->scen = scenario::generic();
    auto ch = avatar{};
    ch.name = "Bea";
    ch.str_max = 11;
    auto points = points_left{};
    points.stat_points = 7;
    const auto incomplete = GENERATE(false, true);
    const auto server = scripted_server([&](const json& request) {
        if (request.at("method") == "creation.define/1") {
            return line_of(request, {{"result", {{"warnings", json::array()}}}});
        }
        if (request.at("method") != "creation.act/1") { return std::string{}; }
        auto result = request.at("params").at("template");
        result[0]["stat_points"] = 42;
        if (incomplete) {
            result.erase(1);
        } else {
            result[0]["trait_points"] = "broken";
        }
        return line_of(request, {{"result", result}});
    });
    CHECK_FALSE(creation::change(ch, points, "person"));
    CHECK(ch.name == "Bea");
    CHECK(ch.str_max == 11);
    CHECK(points.stat_points == 7);
    CHECK(g->scen == scenario::generic());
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

/// A computer that sleeps, or a frozen server, takes longer than the patience. The game must go on
/// after that, with the answer that came late or with a new one.
TEST_CASE("a calculation survives a server that was frozen", "[calculation]") {
    constexpr auto patience = std::chrono::milliseconds(1000);
    auto asked = 0;
    auto freeze = std::function<auto()->void>{};
    const auto server = scripted_server(
        [&](const json& request) {
            if (++asked == 2) { freeze(); }
            return line_of(request, {{"result", asked}});
        },
        patience);
    CHECK(calculation::ask("test/1", nullptr) == json(1));
    SECTION("without the game") {
        freeze = [&] { std::this_thread::sleep_for(patience * 3 / 2); };
        CHECK(calculation::ask("test/1", nullptr) == json(3));
        CHECK(server.connections == 2);
    }
    SECTION("together with the game") {
        // The child stops this whole program. After that the answer comes within a moment, or on a
        // busy machine after a repeat.
        freeze = [&] {
            const auto parent = getpid();
            if (fork() == 0) {
                kill(parent, SIGSTOP);
                usleep(1'500'000);
                kill(parent, SIGCONT);
                _exit(0);
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
        };
        CHECK(calculation::ask("test/1", nullptr).has_value());
        CHECK_NOFAIL(server.connections == 1);
        wait(nullptr);
    }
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
/// wait for that, and only 5 of its 60 seconds. The later ones try for a moment, so that the game
/// notices when the port takes connections again.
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
        waiting.push_back(socket(AF_INET, SOCK_STREAM, 0));
        fcntl(waiting.back(), F_SETFL, O_NONBLOCK);
        connect(waiting.back(), reinterpret_cast<const sockaddr*>(&address), size);
    }
    calculation::use_server({.port = ntohs(address.sin_port), .token = "secret"});
    const auto start = std::chrono::steady_clock::now();
    CHECK(calculation::ask("test/1", nullptr).error() == "could not connect to the server");
    const auto again = std::chrono::steady_clock::now();
    CHECK(again - start < std::chrono::seconds(7));
    CHECK(calculation::ask("test/1", nullptr).error() == "could not connect to the server");
    CHECK(std::chrono::steady_clock::now() - again < std::chrono::seconds(1));
}

/// An overmap can be longer than any other answer. Each name has its own limit.
TEST_CASE("only an overmap may be longer than 4 MiB", "[calculation][overmap]") {
    const auto length = GENERATE(size_t{5} << 20, size_t{17} << 20);
    const auto server = scripted_server([&](const json& request) {
        return line_of(request, {{"result", std::string(length, 'x')}});
    });
    CHECK_FALSE(calculation::ask("test/1", nullptr).has_value());
    const auto answer = calculation::ask("overmap.generate/1", nullptr);
    CHECK(answer.has_value() == (length < size_t{16} << 20));
}

/// The wait for an overmap goes on while the server says that it works, and ends with the server.
TEST_CASE("the wait for an overmap is long and ends with the server", "[calculation][overmap]") {
    static auto shown = std::vector<game_client::loading_progress>{};
    shown.clear();
    game_client::set_loading_observer([](const auto& progress) { shown.push_back(progress); });
    const auto cleanup = on_out_of_scope([] { game_client::set_loading_observer(nullptr); });
    const auto start = std::chrono::steady_clock::now();
    const auto waited = [&] { return std::chrono::steady_clock::now() - start; };

    SECTION("a slow answer arrives, and the client sees that the game loads") {
        const auto server = scripted_server([&](const json& request) {
            std::this_thread::sleep_for(std::chrono::seconds(6));
            return line_of(request, {{"result", 1}});
        });
        CHECK(calculation::ask("overmap.generate/1", nullptr) == json(1));
        CHECK(waited() >= std::chrono::seconds(6));
        REQUIRE(shown.size() >= 3);
        CHECK_FALSE(shown.front().done);
        CHECK_FALSE(shown.front().title.empty());
        CHECK(shown.back().done);
    }
    SECTION("the server dies") {
        const auto server = scripted_server([&](const json&) {
            std::this_thread::sleep_for(std::chrono::milliseconds(300));
            return std::string{};
        });
        CHECK_FALSE(calculation::ask("overmap.generate/1", nullptr).has_value());
        CHECK(waited() < std::chrono::seconds(3));
        CHECK(shown.empty());
    }
}

/// The check of the maps runs beside the load of the game, on a thread of its own, and its wait is
/// long enough to tell the client. Only the game thread may write to the client.
TEST_CASE(
    "a slow map check tells the client nothing from its own thread", "[calculation][mapgen]") {
    static auto game_thread = std::thread::id{};
    static auto from_others = std::atomic<int>{0};
    static auto from_game = 0;
    game_thread = std::this_thread::get_id();
    from_others = 0;
    from_game = 0;
    game_client::set_loading_observer([](const auto&) {
        if (std::this_thread::get_id() != game_thread) {
            ++from_others;
        } else {
            ++from_game;
        }
    });
    const auto cleanup = on_out_of_scope([] { game_client::set_loading_observer(nullptr); });
    const auto server = scripted_server([&](const json& request) {
        std::this_thread::sleep_for(std::chrono::seconds(1));
        return line_of(request, {{"result", json::object()}});
    });
    auto check = mapgen_server::start_check({});
    REQUIRE(check.valid());
    CHECK(mapgen_server::await_check(std::move(check)) == json::object());
    CHECK(from_others == 0);
    // The wait is long, so the game thread tells the client, and at its end that it is over.
    CHECK(from_game >= 2);
}

/// Each line that says that the work goes on renews the time. Together they take longer than
/// the patience, and the last one may share a packet with the answer.
TEST_CASE("a calculation goes on while the server says that it works", "[calculation]") {
    const auto working = std::string("{\"jsonrpc\":\"2.0\",\"method\":\"exp.calc.working\"}\n");
    const auto start = std::chrono::steady_clock::now();
    const auto waited = [&] { return std::chrono::steady_clock::now() - start; };
    SECTION("until the answer") {
        const auto server = scripted_server(
            telling_script([&](const json& request, const auto& tell) {
                for (auto i = 0; i < 2; ++i) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(1200));
                    tell(working);
                }
                return working + line_of(request, {{"result", 1}});
            }),
            std::chrono::seconds(2));
        CHECK(calculation::ask("test/1", nullptr) == json(1));
        CHECK(waited() >= std::chrono::milliseconds(2400));
        CHECK(calculation::ask("test/1", nullptr) == json(1));
        CHECK(server.connections == 1);
    }
    SECTION("until the server falls silent") {
        const auto server = scripted_server(
            telling_script([&](const json&, const auto& tell) {
                tell(working);
                std::this_thread::sleep_for(std::chrono::seconds(4));
                return std::string{};
            }),
            std::chrono::seconds(2));
        CHECK(calculation::ask("test/1", nullptr).error() == "the server did not answer");
        CHECK(waited() >= std::chrono::seconds(2));
        CHECK(waited() < std::chrono::seconds(4));
    }
}

/// Data that would stop generation must not wait until somebody walks to a new overmap.
TEST_CASE("the data for overmaps is checked when a world loads", "[calculation][overmap]") {
    auto result = json{{"skipped", {"no such tower"}}, {"refused", json::array()}};
    const auto server = scripted_server([&](const json& request) {
        CHECK(request.at("method") == "overmap.check/1");
        CHECK(request.at("params").at("content").at(0).at("id") == "bn");
        return line_of(request, {{"result", result}});
    });
    const auto check = [] { check_overmap_generation({mod_id("bn")}); };
    CHECK(capture_debugmsg_during(check).contains("no such tower"));
    result = {{"skipped", json::array()}, {"refused", {"no such road"}}};
    CHECK_THROWS_WITH(check(), Catch::Contains("no such road"));
}

/// The data has no faults.
const auto no_findings = json{
    {"skipped", json::array()},
    {"without_map", json::array()},
    {"beside_lua", json::object()},
    {"special_params", json::object()}};

/// Let the configured server open the world, because a scripted one cannot. Its script answers
/// every request for the world with `no_overmap`.
auto open_world() -> void { g->get_active_world()->file_exist("none"); }
const auto no_overmap = json{{"result", {{"found", false}}}};
auto is_for_world(const json& request) -> bool {
    return request.at("method").get<std::string>().starts_with("world.");
}

/// Travel costs read the cached path mark, so it may change only when exp-server says that it did.
/// Answers a change with another value, without one, with no boolean and with a refusal.
TEST_CASE("a path mark needs an answer that confirms it", "[calculation][overmap][notes][path]") {
    clear_all_state();
    auto& buffer = ACTIVE_OVERMAP_BUFFER;
    const auto at = get_avatar().abs_omt_pos();
    buffer.get_om_global(at);
    const auto before = buffer.is_path(at);
    const auto answers = std::vector<json>{
        json{{"result", {{"path", before}}}}, json{{"result", json::object()}},
        json{{"result", {{"path", 1}}}},
        json{{"error", {{"code", -32603}, {"message", "refused"}}}}};
    const auto& answer = answers.at(GENERATE(0, 1, 2, 3));
    CAPTURE(answer.dump());
    open_world();
    auto asked = std::vector<json>{};
    {
        const auto server = scripted_server([&](const json& request) {
            if (is_for_world(request)) { return line_of(request, no_overmap); }
            asked.push_back(request);
            return line_of(request, answer);
        });
        const auto result = overmap_notes::mark_path({.dimension = {}, .at = at, .value = !before});
        CHECK_FALSE(result.has_value());
    }
    CHECK(buffer.is_path(at) == before);
    REQUIRE(asked.size() == 1);
    CHECK(asked.front().at("method") == "notes.path");
    const auto& params = asked.front().at("params");
    CHECK(params.at("path") == !before);
    CHECK(params.at("at") == json::array({at.x(), at.y(), at.z()}));
}

/// The answer replaces the extras of a whole level, so the copy may change only when all of it is
/// right. Answers a new extra with no level, with levels that lack the extra or have another one or
/// a broken entry, and with a refusal. The extra of the copy must stay, and a later try with the
/// real server must work.
TEST_CASE("a map extra needs an answer that confirms it", "[calculation][overmap][notes][extras]") {
    clear_all_state();
    const auto dim = dimension_id("extra_" + get_pid_string());
    const auto cleanup = on_out_of_scope([&] {
        unload_overmapbuffer_dimension(dim);
        g->get_active_world()->delete_dimension_data(dim.str());
    });
    auto& buffer = get_overmapbuffer(dim);
    constexpr auto kept = tripoint_abs_omt(5, 6, 0);
    constexpr auto at = tripoint_abs_omt(3, 4, 0);
    const auto extra = string_id<map_extra>("mx_test_path_cost");
    REQUIRE(buffer.add_extra(kept, extra));
    const auto wrong_levels = std::vector<json>{
        json::array(),
        json::parse(R"([[3,4,"mx_other"],[3,4,"mx_test_path_cost"]])"),
        json::parse(R"([[4,3,"mx_test_path_cost"]])"),
        json::parse(R"([[3,4,"mx_test_path_cost"],[5,6]])"),
        json::parse(R"([[3,4,"mx_test_path_cost"],[5.5,6,"mx_other"]])"),
        json::parse(R"([[3,4,"mx_test_path_cost"],[4294967301,6,"mx_other"]])"),
        json::parse(R"([[3,4,"mx_test_path_cost"],[5,6,null]])"),
        json("none")};
    auto answers = std::vector<
        json>{json{{"result", json::object()}},
              json{{"error", {{"code", -32603}, {"message", "refused"}}}}};
    for (const auto& level : wrong_levels) {
        auto result = json::object();
        result["extras"] = level;
        answers.push_back(json{{"result", result}});
    }
    open_world();
    for (const auto& answer : answers) {
        CAPTURE(answer.dump());
        auto asked = std::vector<json>{};
        {
            const auto server = scripted_server([&](const json& request) {
                if (is_for_world(request)) { return line_of(request, no_overmap); }
                asked.push_back(request);
                return line_of(request, answer);
            });
            CHECK_FALSE(buffer.add_extra(at, extra));
        }
        CHECK_FALSE(buffer.has_extra(at));
        CHECK(buffer.extra(kept) == extra);
        REQUIRE(asked.size() == 1);
        CHECK(asked.front().at("method") == "notes.extra");
        auto params = asked.front().at("params");
        params.erase("world");
        auto wanted =
            json{{"player", base64_encode(get_avatar().get_save_id())}, {"dimension", dim.str()}};
        wanted["at"] = json::array({3, 4, 0});
        wanted["id"] = "mx_test_path_cost";
        CHECK(params == wanted);
    }

    REQUIRE(buffer.add_extra(at, extra));
    CHECK(buffer.extra(at) == extra);
    CHECK(buffer.extra(kept) == extra);
}

/// The player must not hear of an extra on a square that was given up. Makes a square with an
/// extra. In one case its ground is missing, so the square cannot go on the map, and then the
/// server must not be asked. In the other it is asked once, after the square is there.
TEST_CASE("a map extra waits until its square is on the map", "[calculation][mapgen][extras]") {
    clear_all_state();
    const auto restore_mapgen = restore_on_out_of_scope(disable_mapgen);
    disable_mapgen = false;
    const auto is_kept = GENERATE(false, true);
    CAPTURE(is_kept);
    auto& buffer = MAPBUFFER;
    auto& overmaps = get_overmapbuffer(buffer.get_dimension_id());
    const auto omt = project_to<coords::omt>(get_avatar().abs_pos()) + tripoint_rel_omt(50, 58, 0);
    const auto old_terrain = overmaps.ter(omt);
    const auto had_extra = overmaps.has_extra(omt);
    open_world();
    auto asked = 0;
    {
        const auto server = scripted_server([&](const json& request) {
            if (is_for_world(request)) { return line_of(request, no_overmap); }
            if (request.at("method") == "notes.extra") {
                ++asked;
                return line_of(request, {{"error", {{"code", -32603}, {"message", "refused"}}}});
            }
            auto submaps = json::array();
            for (auto i = 0; i < 4; ++i) {
                const auto* const ground = is_kept || i != 3 ? "t_grass" : "t_null";
                auto save = json::object();
                save["terrain"] = json::array({json::array({ground, SEEX * SEEY})});
                save["furniture"] = json::array();
                submaps.push_back(save);
            }
            auto effect = json{{"effect", "extra"}, {"id", "mx_test_path_cost"}};
            effect["at"] = json::array({0, 0});
            auto made = json{{"submaps", submaps}, {"args", nullptr}};
            made["effects"] = json::array({effect});
            auto result = json::object();
            result["squares"] = json::array({made});
            return line_of(request, {{"result", result}});
        });
        mapgen_server::use(no_findings);
        const auto cleanup = on_out_of_scope([&] {
            buffer.unload_omt(omt, false);
            overmaps.ter_set(omt, old_terrain);
        });
        overmaps.ter_set(omt, oter_id("test_random_map"));
        CHECK(buffer.generate_omt(omt, {}).is_generated() == is_kept);
    }
    CHECK(asked == (is_kept ? 1 : 0));
    // The server refused it, so nothing looks placed either way.
    CHECK(overmaps.has_extra(omt) == had_extra);
}

/// Land may show only when exp-server says that it recorded all of it. Answers a discovery with
/// another value, another count, parts missing or of a wrong type, and a refusal. The square must
/// stay hidden, the game must tell the player once and not at every step, and a later try with the
/// real server must work.
TEST_CASE("a discovery needs an answer that confirms it", "[calculation][overmap][notes][seen]") {
    clear_all_state();
    auto& buffer = ACTIVE_OVERMAP_BUFFER;
    const auto at = get_avatar().abs_omt_pos();
    const auto before = buffer.seen(at);
    const auto cleanup = on_out_of_scope([&] { buffer.set_seen(at, before); });
    // One of these is a change, and after a change that worked the next refusal is news.
    buffer.set_seen(at, true);
    buffer.set_seen(at, false);
    REQUIRE_FALSE(buffer.seen(at));
    const auto answers = std::vector<json>{
        json{{"result", {{"value", false}, {"count", 1}}}},
        json{{"result", {{"value", true}, {"count", 2}}}},
        json{{"result", {{"value", true}, {"count", -1}}}},
        json{{"result", {{"value", true}, {"count", "1"}}}},
        json{{"result", {{"value", 1}, {"count", 1}}}},
        json{{"result", {{"value", true}}}},
        json{{"result", json::object()}},
        json{{"error", {{"code", -32603}, {"message", "refused"}}}}};
    const auto& answer = answers.at(GENERATE(0, 1, 2, 3, 4, 5, 6, 7));
    CAPTURE(answer.dump());
    open_world();
    auto asked = std::vector<json>{};
    auto told = std::vector<std::string>{};
    {
        const auto restore = restore_on_out_of_scope<script>(on_discover);
        on_discover = [&](const json& request) {
            asked.push_back(request);
            return line_of(request, answer);
        };
        calculation::watch_messages([&](const std::string& text) { told.push_back(text); });
        const auto unwatch = on_out_of_scope([] { calculation::watch_messages({}); });
        const auto server = scripted_server([](const json& request) {
            return line_of(request, no_overmap);
        });
        buffer.set_seen(at, true);
        CHECK_FALSE(buffer.seen(at));
        CHECK_FALSE(buffer.reveal(at, 0));
        CHECK_FALSE(buffer.seen(at));
    }
    REQUIRE(asked.size() == 2);
    CHECK(told.size() == 1);
    const auto place = project_remain<coords::om>(at);
    const auto& local = place.remainder_tripoint;
    const auto index = (local.z() + 10) * 32400 + local.y() * 180 + local.x();
    for (const auto& request : asked) {
        auto params = request.at("params");
        params.erase("world");
        CHECK(
            params
            == json{{"player", base64_encode(get_avatar().get_save_id())},
                    {"dimension", ""},
                    {"overmap", json::array({place.quotient.x(), place.quotient.y()})},
                    {"value", true},
                    {"runs", json::array({json::array({index, 1})})}});
    }

    buffer.set_seen(at, true);
    CHECK(buffer.seen(at));
}

/// One step can show many squares, on both sides of a border. Marks squares that follow each other
/// over a row and over a level, one on the next overmap, one to hide and one that is seen already.
/// The server must get sorted runs, one request for each overmap and value, and nothing twice. If
/// it refuses one overmap, the other one still changes.
TEST_CASE("a step asks once for each overmap", "[calculation][overmap][notes][seen]") {
    clear_all_state();
    const auto dim = dimension_id("discover_" + get_pid_string());
    const auto cleanup = on_out_of_scope([&] {
        unload_overmapbuffer_dimension(dim);
        g->get_active_world()->delete_dimension_data(dim.str());
    });
    auto& buffer = get_overmapbuffer(dim);
    constexpr auto level_end = tripoint_abs_omt(OMAPX - 1, OMAPY - 1, -1);
    constexpr auto level_start = tripoint_abs_omt(0, 0, 0);
    constexpr auto row_end = tripoint_abs_omt(OMAPX - 1, 20, 0);
    constexpr auto row_start = tripoint_abs_omt(0, 21, 0);
    constexpr auto beyond = tripoint_abs_omt(OMAPX, 20, 0);
    constexpr auto hidden = tripoint_abs_omt(5, 5, 0);
    constexpr auto known = tripoint_abs_omt(7, 7, 0);
    buffer.get_om_global(beyond);
    buffer.set_seen(hidden, true);
    buffer.set_seen(known, true);
    const auto refuses = GENERATE(false, true);
    CAPTURE(refuses);
    open_world();
    auto asked = std::vector<json>{};
    auto result = overmap_notes::discovered{};
    {
        const auto restore = restore_on_out_of_scope<script>(on_discover);
        on_discover = [&](const json& request) {
            const auto& params = request.at("params");
            asked.push_back(
                json::array({params.at("overmap"), params.at("value"), params.at("runs")}));
            if (refuses && params.at("overmap") == json::array({0, 0})) {
                return line_of(request, {{"error", {{"code", -32603}, {"message", "refused"}}}});
            }
            return agree_to_discovery(request);
        };
        const auto server = scripted_server([](const json& request) {
            return line_of(request, no_overmap);
        });
        auto found = overmap_notes::discovery(buffer);
        for (const auto& at : {row_start, beyond, level_start, known, row_end, level_end}) {
            found.mark(at, true);
        }
        found.mark(hidden, false);
        CHECK(found.seen(row_start));
        CHECK_FALSE(found.seen(hidden));
        // Nothing changes before the server has agreed.
        CHECK_FALSE(buffer.seen(row_start));
        CHECK(buffer.seen(hidden));
        CHECK(asked.empty());
        result = found.commit();
    }
    const auto ground = 10 * OMAPX * OMAPY;
    const auto shown = json::array(
        {json::array({0, 0}), true,
         json::array({json::array({ground - 1, 2}), json::array({ground + 20 * 180 + 179, 2})})});
    const auto hid = json::array(
        {json::array({0, 0}), false, json::array({json::array({ground + 5 * 180 + 5, 1})})});
    const auto next = json::array(
        {json::array({1, 0}), true, json::array({json::array({ground + 20 * 180, 1})})});
    CHECK(
        asked == (refuses ? std::vector<json>{shown, next} : std::vector<json>{shown, hid, next}));
    CHECK(result.refused == refuses);
    CHECK(result.count == (refuses ? 1 : 6));
    for (const auto& at : {row_start, level_start, row_end, level_end}) {
        CAPTURE(at);
        CHECK(buffer.seen(at) == !refuses);
    }
    CHECK(buffer.seen(hidden) == refuses);
    CHECK(buffer.seen(known));
    CHECK(buffer.seen(beyond));
}

/// An overmap without contents must never replace anything in a save.
TEST_CASE("an overmap that exp-server refuses is not saved", "[calculation][overmap]") {
    clear_all_state();
    const auto wrong = GENERATE(as<std::string>{}, "refused", "not an overmap", "half an overmap");
    auto world_requests = std::vector<std::string>{};
    open_world();
    const auto server = scripted_server([&](const json& request) {
        if (is_for_world(request)) {
            world_requests.push_back(request.at("method"));
            return line_of(request, no_overmap);
        }
        if (request.at("method") != "overmap.generate/1") { return std::string{}; }
        if (wrong == "refused") {
            return line_of(request, {{"error", {{"code", -32602}, {"message", "no such mod"}}}});
        }
        // The second one has terrain, but not what comes after it.
        auto result = json::object();
        if (wrong == "half an overmap") {
            result["unique_specials"] = json::array();
            for (auto z = 0; z < OVERMAP_LAYERS; ++z) {
                const auto run = json::array({"field", OMAPX * OMAPY});
                result["layers"].push_back(json::array({run}));
            }
        }
        return line_of(request, {{"result", result}});
    });
    const auto pos = point_abs_om(41, 41);
    const auto dim = dimension_id("overmap_refused_" + get_pid_string());
    const auto om = std::make_unique<overmap>(pos, dim);
    const auto message = capture_debugmsg_during([&]() { om->populate(dim); });
    CHECK(message.contains("overmap.generate/1 failed"));
    if (wrong == "refused") { CHECK(message.contains("no such mod")); }
    if (wrong == "half an overmap") { CHECK(message.contains("faults")); }
    om->save(dim);
    CHECK_FALSE(std::ranges::contains(world_requests, "world.put"));
}

/// exp-server makes this map. What only the game can do comes after it.
TEST_CASE("a map from exp-server comes with all its parts", "[calculation][mapgen]") {
    clear_all_state();
    const auto restore_mapgen = restore_on_out_of_scope(disable_mapgen);
    disable_mapgen = false;
    const auto refused = GENERATE(false, true);
    const auto has_part = GENERATE(false, true);
    auto requests = 0;
    open_world();
    const auto server = scripted_server([&](const json& request) {
        if (is_for_world(request)) { return line_of(request, no_overmap); }
        ++requests;
        CHECK(request.at("method") == "mapgen.generate/1");
        const auto& square = request.at("params").at("squares").at(0);
        CHECK(square.at("terrain") == "test_random_map");
        CHECK(square.at("around").at("north").is_string());
        CHECK(square.at("draw").is_number_integer());
        CHECK(request.at("params").at("options").at("ITEM_SPAWNRATE").is_number());
        if (refused) {
            const auto answer = json::array({{{"refused", "no such chunk"}}});
            return line_of(request, {{"result", {{"squares", answer}}}});
        }
        auto submaps = json::array();
        for (const auto* const ground : {"t_grass", "t_dirt", "t_floor", "t_rock"}) {
            const auto terrain = json::array({json::array({ground, SEEX * SEEY})});
            const auto furniture = json::array(
                {json::array({3, 4, "f_table"}), json::array({1, 2, "f_sign"}),
                 json::array({6, 6, "f_test_battery"})});
            const auto battery = json{{"last_updated", 0}, {"stored", 7}, {"max_stored", 100}};
            submaps.push_back(
                {{"terrain", terrain},
                 {"furniture", furniture},
                 {"active_furniture",
                  json::array({json::array({6, 6}), json::array({"battery", battery})})}});
        }
        const auto sign =
            json{{"at", {13, 2}}, {"effect", "sign"}, {"text", "Closed"}, {"snippet", ""}};
        const auto made = json{
            {"submaps", submaps},
            {"args", nullptr},
            {"effects", {sign}},
            {"faults",
             {{{"cause", "no such rock"}, {"text", "the first map has no such rock"}},
              {{"cause", "no such rock"}, {"text", "the next map has no such rock"}}}}};
        return line_of(request, {{"result", {{"squares", json::array({made})}}}});
    });
    auto& buffer = MAPBUFFER;
    auto& overmaps = get_overmapbuffer(buffer.get_dimension_id());
    const auto omt = project_to<coords::omt>(get_avatar().abs_pos()) + tripoint_rel_omt(50, 58, 0);
    const auto old_terrain = overmaps.ter(omt);
    mapgen_server::use(no_findings);
    const auto cleanup = on_out_of_scope([&] {
        buffer.unload_omt(omt, false);
        overmaps.ter_set(omt, old_terrain);
    });
    overmaps.ter_set(omt, oter_id("test_random_map"));
    const auto corner = project_to<coords::sm>(omt);
    if (has_part) {
        auto part = std::make_unique<submap>(corner + point_east, buffer.get_dimension_id());
        part->set_all_ter(ter_id("t_sand"));
        REQUIRE(buffer.add_submap(corner + point_east, part));
    }
    const auto message = capture_debugmsg_during([&] {
        CHECK(buffer.generate_omt(omt, {}).is_generated());
    });
    CHECK(requests == 1);
    CHECK(message.contains("no such chunk") == refused);
    if (refused) { return; }
    CHECK(message.contains("the first map"));
    CHECK_FALSE(message.contains("the next map"));
    const auto at = [&](const point& offset) {
        return buffer.lookup_submap_in_memory(corner + offset);
    };
    CHECK(at(point_zero)->get_ter({0, 0}) == ter_id("t_grass"));
    CHECK(at(point_east)->get_ter({11, 11}) == ter_id(has_part ? "t_sand" : "t_dirt"));
    CHECK(at(point_south)->get_ter({0, 0}) == ter_id("t_floor"));
    CHECK(at(point_south_east)->get_furn({3, 4}) == furn_id("f_table"));
    // The grid of the building finds the batteries, and can take their power.
    auto& grid = get_distribution_grid_tracker().grid_at(
        project_to<coords::ms>(corner + point_south_east) + point(6, 6));
    const auto stored = has_part ? 21 : 28;
    CHECK(grid.get_resource() == stored);
    CHECK(grid.mod_resource(-3) == 0);
    CHECK(grid.get_resource() == stored - 3);
    CHECK(at(point_east)->get_signage({1, 2}) == (has_part ? "" : "Closed"));
}

/// The main thread can want a square that a worker makes at that moment. It has to wait and to take
/// the same map, because a second one would bring its monsters and people again.
TEST_CASE("two threads do not make the same square", "[calculation][mapgen]") {
    clear_all_state();
    const auto restore_mapgen = restore_on_out_of_scope(disable_mapgen);
    disable_mapgen = false;
    auto requests = std::atomic<int>{0};
    auto is_asked = std::promise<void>{};
    open_world();
    auto& buffer = MAPBUFFER;
    auto& overmaps = get_overmapbuffer(buffer.get_dimension_id());
    const auto omt = project_to<coords::omt>(get_avatar().abs_pos()) + tripoint_rel_omt(50, 58, 0);
    const auto old_terrain = overmaps.ter(omt);
    const auto cleanup = on_out_of_scope([&] {
        buffer.unload_omt(omt, false);
        overmaps.ter_set(omt, old_terrain);
    });
    overmaps.ter_set(omt, oter_id("test_random_map"));
    const auto server = scripted_server([&](const json& request) {
        if (is_for_world(request)) { return line_of(request, no_overmap); }
        if (++requests == 1) {
            is_asked.set_value();
            // Time for the main thread to come to the same square.
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
        }
        const auto ground = json::array({json::array({"t_grass", SEEX * SEEY})});
        const auto part = json{{"terrain", ground}, {"furniture", json::array()}};
        const auto made = json{
            {"args", nullptr},
            {"faults", json::array()},
            {"effects", json::array()},
            {"submaps", json::array({part, part, part, part})}};
        return line_of(request, {{"result", {{"squares", json::array({made})}}}});
    });
    mapgen_server::use(no_findings);
    // The scripted server talks to one thread at a time, so this one has to end, unlike a worker.
    auto worker = std::async(std::launch::async, [&] {
        return buffer.generate_omt(omt, {.defer_postprocess_hooks = true, .worker_safe = true})
            .is_generated();
    });
    is_asked.get_future().wait();
    CHECK_FALSE(buffer.generate_omt(omt, {}).is_generated());
    CHECK(buffer.lookup_submap_in_memory(project_to<coords::sm>(omt)) != nullptr);
    CHECK(worker.get());
    CHECK(requests == 1);
}

/// A shift of the map asks for all of its new squares at once. Each square takes its own answer.
/// One whose surroundings changed after the question asks again, or it would not fit its
/// neighbours. When one line cannot hold all answers, each square asks alone.
TEST_CASE("squares that are planned together come with one request", "[calculation][mapgen]") {
    clear_all_state();
    const auto restore_mapgen = restore_on_out_of_scope(disable_mapgen);
    disable_mapgen = false;
    const auto has_changed = GENERATE(false, true);
    const auto is_too_long = GENERATE(false, true);
    auto asked = std::vector<size_t>{};
    open_world();
    const auto server = scripted_server([&](const json& request) {
        if (is_for_world(request)) { return line_of(request, no_overmap); }
        const auto& squares = request.at("params").at("squares");
        asked.push_back(squares.size());
        if (is_too_long && squares.size() > 1) {
            return line_of(
                request, {{"error", {{"code", -32603}, {"message", "the answer is too long"}}}});
        }
        auto made = json::array();
        for (const auto& square : squares) {
            const auto is_west = square.at("position").at(0).get<int>() % 2 == 0;
            const auto ground = json::array(
                {json::array({is_west ? "t_grass" : "t_dirt", SEEX * SEEY})});
            const auto part = json{{"terrain", ground}, {"furniture", json::array()}};
            made.push_back(
                {{"args", nullptr},
                 {"faults", json::array()},
                 {"effects", json::array()},
                 {"submaps", json::array({part, part, part, part})}});
        }
        return line_of(request, {{"result", {{"squares", made}}}});
    });
    auto& buffer = MAPBUFFER;
    auto& overmaps = get_overmapbuffer(buffer.get_dimension_id());
    const auto near = project_to<coords::omt>(get_avatar().abs_pos()) + tripoint_rel_omt(50, 58, 0);
    const auto west = tripoint_abs_omt(near.x() / 2 * 2, near.y(), near.z());
    const auto places = std::vector{west, west + point_east};
    const auto beyond = west + tripoint_rel_omt(2, 0, 0);
    auto old_terrain = std::vector<oter_id>{};
    for (const auto& pos : {places[0], places[1], beyond}) {
        old_terrain.push_back(overmaps.ter(pos));
        overmaps.ter_set(pos, oter_id("test_random_map"));
    }
    const auto cleanup = on_out_of_scope([&] {
        for (const auto& pos : places) { buffer.unload_omt(pos, false); }
        overmaps.ter_set(places[0], old_terrain[0]);
        overmaps.ter_set(places[1], old_terrain[1]);
        overmaps.ter_set(beyond, old_terrain[2]);
    });
    mapgen_server::use(no_findings);
    mapgen::plan(buffer.get_dimension_id(), places);
    CHECK(asked == std::vector<size_t>{2});
    if (has_changed) { overmaps.ter_set(beyond, oter_id("open_air")); }
    for (const auto& pos : places) { CHECK(buffer.generate_omt(pos, {}).is_generated()); }
    const auto alone = is_too_long ? size_t{2} : has_changed ? size_t{1} : size_t{0};
    auto expected = std::vector<size_t>{2};
    expected.resize(1 + alone, 1);
    CHECK(asked == expected);
    const auto ground = [&](const tripoint_abs_omt& pos) {
        return buffer.lookup_submap_in_memory(project_to<coords::sm>(pos))->get_ter({0, 0});
    };
    CHECK(ground(places[0]) == ter_id("t_grass"));
    CHECK(ground(places[1]) == ter_id("t_dirt"));
}

/// A vehicle of an answer is on the map at once: it has an owner, and the next change finds it.
TEST_CASE("a vehicle from exp-server can be found and wrecked", "[calculation][mapgen][vehicle]") {
    clear_all_state();
    const auto restore_mapgen = restore_on_out_of_scope(disable_mapgen);
    disable_mapgen = false;
    const auto save_of = [](const std::string& name) {
        auto car = vehicle(vproto_id("car"), 0, 0);
        car.name = name;
        car.sm_ms_pos = point_sm_ms(6, 6);
        auto text = std::ostringstream{};
        auto jsout = JsonOut(text);
        jsout.write(car);
        return json::parse(text.str());
    };
    const auto owner = [](const std::string& faction) {
        return json{{"effect", "owner"}, {"at", {12, 12}}, {"to", {23, 23}}, {"faction", faction}};
    };
    open_world();
    const auto server = scripted_server([&](const json& request) {
        if (is_for_world(request)) { return line_of(request, no_overmap); }
        const auto& square = request.at("params").at("squares").at(0);
        CHECK(request.at("params").at("clock").at("now") == to_turn<int>(calendar::turn));
        auto made = json{{"args", nullptr}, {"faults", json::array()}};
        if (square.contains("task")) {
            CHECK(square.at("base").at(3).at("vehicles").size() == 1);
            const auto wreck = json::array({3, save_of("Wreckage")});
            made["effects"] = json::array({owner("test_other_owner")});
            made["changes"] =
                {{"gone", json::array({json::array({3, 0})})}, {"vehicles", json::array({wreck})}};
        } else {
            const auto ground = json::array({json::array({"t_grass", SEEX * SEEY})});
            const auto empty = json{{"terrain", ground}, {"furniture", json::array()}};
            made["submaps"] = json::array({empty, empty, empty, empty});
            made["submaps"][3]["vehicles"] = json::array({save_of("Car")});
            made["effects"] = json::array({owner("test_owner")});
        }
        return line_of(request, {{"result", {{"squares", json::array({made})}}}});
    });
    auto& buffer = MAPBUFFER;
    auto& overmaps = get_overmapbuffer(buffer.get_dimension_id());
    // The map around the player has more to keep in step than one that is further away.
    const auto is_near = GENERATE(false, true);
    const auto offset = is_near ? tripoint_rel_omt(1, 1, 0) : tripoint_rel_omt(50, 58, 0);
    const auto omt = project_to<coords::omt>(get_avatar().abs_pos()) + offset;
    const auto old_terrain = overmaps.ter(omt);
    const auto cleanup = on_out_of_scope([&] {
        overmaps.ter_set(omt, old_terrain);
        clear_all_state();
    });
    const auto corner = project_to<coords::sm>(omt) + point_south_east;
    const auto place = project_to<coords::ms>(corner) + point(6, 6);
    const auto found = [&] { return veh_pointer_or_null(buffer.veh_at(place)); };
    auto m = mapgen_constructor(buffer);
    if (is_near) {
        // It is there already, so only a change can bring a car.
        REQUIRE(m.load(omt));
        auto car = std::make_unique<vehicle>(vproto_id("car"), 0, 0);
        car->sm_ms_pos = point_sm_ms(6, 6);
        car->abs_sm_pos = corner;
        car->attach();
        car->refresh_position();
        auto& sm = *buffer.lookup_submap_in_memory(corner);
        sm.vehicles.push_back(std::move(car));
        buffer.register_vehicle(sm.vehicles.back().get());
        get_map().update_vehicle_list(&sm, omt.z());
        get_map().add_vehicle_to_cache(sm.vehicles.back().get());
    } else {
        overmaps.ter_set(omt, oter_id("test_random_map"));
        CHECK(buffer.generate_omt(omt, {}).is_generated());
        REQUIRE(found() != nullptr);
        CHECK(found()->get_owner() == faction_id("test_owner"));
        REQUIRE(m.load(omt));
    }
    MapExtras::apply_function(string_id<map_extra>("mx_test_path_cost"), m);
    const auto& vehicles = buffer.lookup_submap_in_memory(corner)->vehicles;
    REQUIRE(vehicles.size() == 1);
    CHECK(vehicles.front()->name == "Wreckage");
    CHECK(found() == vehicles.front().get());
    CHECK(vehicles.front()->get_owner() == faction_id("test_other_owner"));
    if (is_near) {
        const auto seen = get_map().veh_at(abs_to_map_local(get_map(), place));
        CHECK(veh_pointer_or_null(seen) == vehicles.front().get());
    }
}

/// A search makes several overmaps at the same time, so another thread can place a unique special
/// while exp-server places the same one.
TEST_CASE("overmaps of several threads do not share a unique special", "[calculation][overmap]") {
    clear_all_state();
    const auto& specials = overmap_specials::get_all();
    const auto unique = std::ranges::find_if(specials, [](const auto& special) {
        return special.has_flag("GLOBALLY_UNIQUE");
    });
    REQUIRE(unique != specials.end());
    const auto dim = dimension_id("overmap_unique_" + get_pid_string());
    auto& buffer = get_overmapbuffer(dim);
    auto taken = std::vector<json>{};
    open_world();
    const auto server = scripted_server([&](const json& request) {
        if (is_for_world(request)) { return line_of(request, no_overmap); }
        taken.push_back(request.at("params").at("unique_specials"));
        const auto is_first = taken.size() == 1;
        if (is_first) { buffer.claim_unique_specials({unique->id}); }
        auto result = json{{"unique_specials", json::array()}, {"faults", json::array()}};
        if (is_first) { result["unique_specials"].push_back(unique->id.str()); }
        for (auto z = 0; z < OVERMAP_LAYERS; ++z) {
            const auto run = json::array({is_first ? "forest" : "field", OMAPX * OMAPY});
            result["layers"].push_back(json::array({run}));
        }
        return line_of(request, {{"result", result}});
    });
    const auto om = std::make_unique<overmap>(point_abs_om(42, 42), dim);
    CHECK(capture_debugmsg_during([&]() { om->populate(dim); }) == "");
    REQUIRE(taken.size() == 2);
    CHECK(taken.at(0).empty());
    CHECK(taken.at(1) == json{unique->id.str()});
    CHECK(om->ter({0, 0, 0}) == oter_id("field"));
    buffer.clear();
}

/// A completely mapped overmap still fits a request. Invalid coverage must never be mistaken for
/// empty land, as that could allow a new special to stand on a saved square.
TEST_CASE("special placement needs valid map coverage", "[calculation][overmap]") {
    clear_all_state();
    const auto dim = dimension_id("overmap_coverage_" + get_pid_string());
    auto& buffer = get_overmapbuffer(dim);
    const auto pos = point_abs_om(-12, -6);
    const auto place = project_combine(pos, tripoint_om_omt(10, 20, 0));
    buffer.get(pos);
    const auto cleanup = on_out_of_scope([&] { unload_overmapbuffer_dimension(dim); });
    const auto kind = GENERATE(as<std::string>{}, "dense", "short", "not hex");
    const auto dense = std::string(OMAPX * OMAPY * OVERMAP_LAYERS / 4, 'f');
    auto squares = dense;
    if (kind == "short") { squares.pop_back(); }
    if (kind == "not hex") { squares.back() = 'g'; }
    auto asked = std::atomic<bool>{false};
    const auto server = scripted_server([&](const json& request) {
        if (is_for_world(request)) {
            return line_of(request, {{"result", {{"squares", squares}}}});
        }
        asked = request.at("params").at("overmaps").at(0).at("mapped").get<std::string>() == dense;
        return line_of(
            request,
            {{"result", {{"special", nullptr}, {"at", nullptr}, {"overmaps", json::array()}}}});
    });
    const auto errors = capture_debugmsg_during([&] {
        CHECK_FALSE(buffer.place_special_at(
            {.special = overmap_special_id("test_special_args"), .places = {place}}));
    });
    CHECK(asked.load() == (kind == "dense"));
    CHECK(errors.empty() == (kind == "dense"));
}

/// An answer about two overmaps whose last part makes no sense. Nothing of the first part may stay.
TEST_CASE("a wrong answer about a special changes nothing", "[calculation][overmap]") {
    clear_all_state();
    const auto dim = dimension_id("overmap_wrong_" + get_pid_string());
    auto& buffer = get_overmapbuffer(dim);
    const auto spot = special_spot{
        .special = overmap_special_id("test_special_args"),
        .places = {tripoint_abs_omt::zero(), tripoint_abs_omt(OMAPX, 0, 0)}};
    const auto saves = [&] {
        auto out = std::ostringstream{};
        for (const auto& place : spot.places) { buffer.get_om_global(place).om->serialize(out); }
        return out.str();
    };
    // Making the second overmap can add monster groups to the first, so make both before comparing.
    saves();
    auto before = saves();
    const auto cases = std::vector<std::pair<std::string, json>>{
        {"tiles", {{{0, 0, 0}, "no such terrain"}}},
        {"mapgen_arg_index", {{{0, 0, 0}, 1}}},
        {"mapgen_arg_index", {{{OMAPX, 0, 0}, 0}}},
        {"arguments", -1},
        {"arguments", 1ULL << 32},
        {"position", {0, 0}},
        {"unique_specials", {"no such special"}},
        {"mapgen_arg_storage", json::array()},
        {"mapgen_arg_index", {{{1ULL << 32, 0, 0}, 0}}},
        {"fluid_grid_connections", "no grid"},
        {"monster_groups", "no group"}};
    for (const auto& wrong : cases) {
        const auto unique = buffer.unique_specials();
        CAPTURE(wrong.first);
        const auto server = scripted_server([&](const json& request) {
            if (is_for_world(request)) { return line_of(request, {{"result", {{"squares", ""}}}}); }
            auto part = json{
                {"position", {0, 0}},
                {"tiles", {{{0, 0, 0}, "test_special_args_a"}}},
                {"arguments", 1},
                {"mapgen_arg_index", {{{0, 0, 0}, 0}}},
                {"connections_out", json::object()},
                {"unique_specials", json::array()},
                {"faults", json::array()},
            };
            for (const auto* const name :
                 {"monster_groups", "overmap_special_placements", "electric_grid_connections",
                  "fluid_grid_connections", "joins_used"}) {
                part[name] = json::array();
            }
            auto other = part;
            other["position"] = {1, 0};
            other[wrong.first] = wrong.second;
            if (wrong.first == "arguments") { other["mapgen_arg_index"] = json::array(); }
            const auto result =
                json{{"special", spot.special.str()}, {"at", nullptr}, {"overmaps", {part, other}}};
            return line_of(request, {{"result", result}});
        });
        const auto errors = capture_debugmsg_during([&] {
            CHECK_FALSE(buffer.place_special_at(spot));
        });
        CHECK(errors.contains("wrong answer"));
        auto after = saves();
        const auto unchanged = after == before;
        CHECK(unchanged);
        // So a change by one answer does not fail the next ones too.
        before = std::move(after);
        CHECK(buffer.unique_specials() == unique);
    }
    unload_overmapbuffer_dimension(dim);
}

/// The server decides which squares of the overmap the player sees. The request must hold the costs
/// row by row, the marks must be those of the answer, and a wrong answer must mark nothing but the
/// square of the player. A different terrain on two squares shows a mix-up of the axes.
TEST_CASE("the server decides what is seen of the overmap", "[calculation][overmap]") {
    clear_all_state();
    const auto restore_trigdist = restore_on_out_of_scope<bool>(trigdist);
    trigdist = true;
    set_time(calendar::turn_zero + 12_hours);
    auto& you = get_avatar();
    auto& overmaps = get_overmapbuffer(dimension_id());
    const auto home = you.abs_pos();
    const auto center = tripoint_abs_omt(OMAPX / 2, OMAPY / 2, 0);
    // Not avatar::setpos(), which would move the map too.
    const auto go_home = on_out_of_scope([&] { you.Character::setpos(home); });
    you.Character::setpos(project_to<coords::ms>(center));
    const auto range = you.overmap_sight_range(g->light_level(0));
    REQUIRE(range >= 3);
    REQUIRE(range <= 32);
    const auto area = points_in_radius(center, range);
    auto old_terrain = std::vector<oter_id>{};
    auto old_seen = std::vector<bool>{};
    const auto hide_all = [&] {
        auto hidden = overmap_notes::discovery(overmaps);
        for (const auto& p : area) { hidden.mark(p, false); }
        hidden.commit();
    };
    for (const auto& p : area) {
        old_terrain.push_back(overmaps.ter(p));
        old_seen.push_back(overmaps.seen(p));
        overmaps.ter_set(p, oter_id("field"));
    }
    hide_all();
    const auto cleanup = on_out_of_scope([&] {
        // The real server never heard of what the scripted one agreed to.
        hide_all();
        auto restored = overmap_notes::discovery(overmaps);
        auto i = size_t{0};
        for (const auto& p : area) {
            restored.mark(p, old_seen[i]);
            overmaps.ter_set(p, old_terrain[i++]);
        }
        restored.commit();
    });
    open_world();
    overmaps.ter_set(center + point(2, 0), oter_id("forest"));
    overmaps.ter_set(center + point(0, -1), oter_id("forest"));
    REQUIRE(oter_id("forest")->get_see_cost() != oter_id("field")->get_see_cost());

    const auto width = 2 * range + 1;
    const auto middle = width * width / 2;
    auto costs = std::vector<int>{};
    for (auto y = -range; y <= range; ++y) {
        for (auto x = -range; x <= range; ++x) {
            costs.push_back(overmaps.ter(center + point(x, y))->get_see_cost());
        }
    }
    auto visible = json{middle - width, middle, middle + 1};
    auto requests = 0;
    const auto server = scripted_server([&](const json& request) {
        ++requests;
        CHECK(request.at("method") == "overmap.sight/1");
        CHECK(request.at("params") == json{{"range", range}, {"costs", costs}});
        return line_of(request, {{"result", {{"visible", visible}}}});
    });
    const auto seen = [&] {
        auto found = std::vector<point>{};
        for (const auto& p : area) {
            if (overmaps.seen(p)) { found.push_back((p - center).xy().raw()); }
        }
        return found;
    };
    SECTION("a right answer") {
        g->update_overmap_seen();
        CHECK(seen() == std::vector<point>{point_north, point_zero, point_east});
        CHECK(requests == 1);
    }
    SECTION("a wrong answer") {
        const auto wrong = std::vector<json>{
            nullptr, middle, json::array(), json::array({middle + 1}),
            json::array({middle, middle}), json::array({middle, middle - 1}),
            json::array({-1, middle}), json::array({middle, width * width}),
            // The corner is outside the circle.
            json::array({0, middle}), json::array({middle, middle + 1.5})};
        for (const auto& value : wrong) {
            visible = value;
            CAPTURE(visible.dump());
            CHECK_THROWS_WITH(g->update_overmap_seen(), Catch::Contains("overmap.sight/1"));
            CHECK(seen() == std::vector<point>{point_zero});
        }
        CHECK(requests == static_cast<int>(wrong.size()));
    }
    SECTION("square distances stay in the game") {
        trigdist = false;
        g->update_overmap_seen();
        CHECK(requests == 0);
        CHECK(seen().size() > 3);
    }
}

/// Search only the costs the client sent. An unresolved neighbor must defer the decision to the
/// game.
auto walking_answer(const json& params) -> json {
    const auto point_of = [](const json& p) {
        return tripoint_abs_omt(p.at(0).get<int>(), p.at(1).get<int>(), p.at(2).get<int>());
    };
    const auto start = point_of(params.at("start"));
    const auto dest = point_of(params.at("destination"));
    const auto& area = params.at("area");
    const auto width = area.at("width").get<int>();
    const auto& squares = area.at("squares").get_ref<const std::string&>();
    const auto& costs = area.at("costs");
    const auto west = area.at("west").get<int>();
    const auto north = area.at("north").get<int>();
    if (width <= 0 || squares.size() > 65536 || squares.size() % width != 0
        || costs.size() != squares.size()) {
        return {{"status", "invalid area"}};
    }
    const auto origin = (start.y() - north) * width + start.x() - west;
    for (auto i = 0; i < std::ssize(squares); ++i) {
        if ((costs.at(i).get<int>() > 0) != (i != origin && squares[i] == '.')) {
            return {{"status", "invalid cost"}};
        }
    }
    auto unresolved = false;
    const auto score = [&](const tripoint_abs_omt& p) {
        const auto x = p.x() - west;
        const auto y = p.y() - north;
        const auto i = y * width + x;
        if (x < 0 || x >= width || y < 0 || i >= std::ssize(squares) || squares[i] == '!') {
            unresolved = true;
            return pf::omt_score::rejected;
        }
        return squares[i] == '.' ? pf::omt_score(costs.at(i).get<int>()) : pf::omt_score::rejected;
    };
    const auto path = pf::find_overmap_path(start, dest, 4 * OMAPX, score);
    if (unresolved) { return {{"status", "unsupported"}}; }
    if (path.points.empty()) { return {{"status", "clear"}}; }
    auto route = json::array();
    for (const auto& p : path.points) { route.push_back({p.x(), p.y(), p.z()}); }
    return {{"status", "selected"}, {"route", route}, {"confirm", route == params.at("previous")}};
}

/// Compare a search of the serialized area with the engine's search of the same overmap. Check
/// individual costs too, since two different costs can lead to the same choice.
TEST_CASE("the server chooses weighted walks on the overmap", "[calculation][overmap]") {
    clear_all_state();
    auto& overmaps = get_overmapbuffer(dimension_id());
    const auto start = tripoint_abs_omt(OMAPX / 2, OMAPY / 2, 0);
    auto& ground = overmaps.get_om_global(start).om->notes_copy().layers[OVERMAP_DEPTH];
    const auto restore = std::make_unique<restore_on_out_of_scope<map_layer>>(ground);
    ground.notes.clear();
    ground.extras.clear();
    for (const auto& p : points_in_radius(start, 24)) {
        ground.visible[p.x()][p.y()] = true;
        ground.path[p.x()][p.y()] = false;
        overmaps.ter_set(p, oter_id("field"));
    }
    // Even an unseen, impassable start can be left.
    ground.visible[start.x()][start.y()] = false;
    overmaps.ter_set(start, oter_id("empty_rock"));
    open_world();

    const auto at = [&](const int x, const int y) { return json{start.x() + x, start.y() + y, 0}; };
    const auto east = start + point(4, 0);
    const auto middle = start + point(2, 0);
    auto previous = std::vector<tripoint_abs_omt>{};
    auto swimming = false;
    auto reply = std::optional<json>{};
    auto asked = std::vector<json>{};
    const auto server = scripted_server([&](const json& request) {
        if (is_for_world(request)) { return line_of(request, no_overmap); }
        asked.push_back(request);
        return line_of(request, {{"result", reply ? *reply : walking_answer(request.at("params"))}});
    });
    const auto walk_to = [&](const tripoint_abs_omt& destination) {
        const auto params = overmap_walk::params_for(overmaps.ter_existing(destination), swimming);
        return overmap_walk::ask(
            overmaps,
            {.start = start, .destination = destination, .previous = previous, .params = params});
    };
    const auto compare = [&](const tripoint_abs_omt& destination) {
        const auto count = asked.size();
        const auto actual = walk_to(destination);
        REQUIRE(asked.size() == count + 1);
        CHECK(asked.back().at("method") == "overmap.walk/1");
        const auto& input = asked.back().at("params");
        CHECK(input.at("start") == at(0, 0));
        CHECK(input.at("destination") == json{destination.x(), destination.y(), 0});
        auto sent_previous = json::array();
        for (const auto& p : previous) { sent_previous.push_back({p.x(), p.y(), p.z()}); }
        CHECK(input.at("previous") == sent_previous);
        const auto params = overmap_walk::params_for(overmaps.ter_existing(destination), swimming);
        const auto expected = overmaps.get_travel_path(start, destination, params);
        REQUIRE(actual.has_value());
        CHECK(*actual == expected);
        return expected;
    };
    const auto square = [&](const tripoint_abs_omt& p) {
        const auto& area = asked.back().at("params").at("area");
        const auto i =
            (p.y() - area.at("north").get<int>()) * area.at("width").get<int>() + p.x()
            - area.at("west").get<int>();
        return json{area.at("squares").get_ref<const std::string&>().substr(i, 1),
                    area.at("costs").at(i)};
    };
    SECTION("one through eight steps in all four directions") {
        for (const auto dir : {point(1, 0), point(-1, 0), point(0, 1), point(0, -1)}) {
            for (auto length = 1; length <= 8; ++length) {
                CAPTURE(dir, length);
                const auto route = compare(start + dir * length);
                REQUIRE(std::ssize(route) == length + 1);
                CHECK(square(start) == json{".", 0});
                CHECK(square(route.front()) == json{".", 15});
            }
        }
    }
    SECTION("a parallel road pays off from six steps onward") {
        for (auto x = 0; x <= 8; ++x) {
            overmaps.ter_set(start + point(x, -1), oter_id("road_ew"));
            if (x < 3) { continue; }
            CAPTURE(x);
            const auto route = compare(start + point(x, 0));
            CHECK(std::ssize(route) == x + (x < 6 ? 1 : 3));
            previous = route;
            CHECK(compare(start + point(x, 0)) == route);
        }
    }
    SECTION("a diagonal tie on roads turns south after the first eastward step") {
        for (auto x = 0; x <= 2; ++x) {
            for (auto y = 0; y <= 2; ++y) {
                overmaps.ter_set(start + point(x, y), oter_id("road_ew"));
            }
        }
        const auto dest = start + point(2, 2);
        CHECK(compare(dest)
              == std::vector<tripoint_abs_omt>{
                  dest, start + point(2, 1), start + point(1, 1), start + point(1, 0), start});
    }
    SECTION("terrain and water allowance") {
        for (const auto& [id, cost] : std::map<std::string, int>{
                 {"forest", 30},
                 {"forest_water", 100},
                 {"shelter_west", 30},
                 {"forest_trail_ew", 18},
                 {"lake_shore", 20},
                 {"bridge_north", 10},
                 {"bridge_road_north", 10},
                 {"river_center", 0},
                 {"lake_surface", 0},
                 {"bridge_under_north", 0}}) {
            CAPTURE(id);
            overmaps.ter_set(middle, oter_id(id));
            compare(east);
            CHECK(square(middle) == json{cost ? "." : "#", cost});
        }
        overmaps.ter_set(middle, oter_id("river_center"));
        swimming = true;
        compare(east);
        CHECK(square(middle) == json{".", 100});
        swimming = false;
        for (const auto& [id, cost] : std::map<std::string, int>{
                 {"lake_shore", 20}, {"lake_surface", 100}, {"river_center", 100}}) {
            CAPTURE(id);
            overmaps.ter_set(east, oter_id(id));
            compare(east);
            CHECK(square(middle) == json{".", 100});
            CHECK(square(east) == json{".", cost});
        }
    }
    SECTION("travel marks open rock and water but extras still apply") {
        ground.path[middle.x()][middle.y()] = true;
        for (const auto* id : {"empty_rock", "river_center", "forest"}) {
            overmaps.ter_set(middle, oter_id(id));
            compare(east);
            CHECK(square(middle) == json{".", 10});
        }
        for (const auto& [id, cost] :
             std::map<std::string, int>{{"mx_crater", 20}, {"mx_minefield", -1}}) {
            CAPTURE(id);
            const auto extra = string_id<map_extra>(id);
            ground.extras =
                {{.id = extra, .p = point_om_omt(middle.x(), middle.y())},
                 {.id = extra, .p = point_om_omt(east.x(), east.y())}};
            for (const auto marked : {false, true}) {
                ground.path[middle.x()][middle.y()] = marked;
                compare(east);
                CHECK(square(middle)
                      == json{cost < 0 ? "#" : ".", cost < 0 ? 0 : cost + (marked ? 10 : 30)});
                CHECK(square(east) == json{".", 15});
            }
        }
    }
    SECTION("danger blocks intermediate squares and clears a dangerous destination") {
        ground.notes.push_back(
            {.text = "danger", .p = point_om_omt(middle.x(), middle.y()), .dangerous = true});
        CHECK(compare(east).size() == 7);
        CHECK(square(middle) == json{"#", 0});
        CHECK(compare(middle).empty());
        CHECK(square(middle) == json{"#", 0});
    }
    SECTION("blocked and undiscovered destinations clear an existing selection") {
        previous = compare(east);
        overmaps.ter_set(east, oter_id("empty_rock"));
        CHECK(compare(east).empty());
        CHECK(square(east) == json{"#", 0});
        overmaps.ter_set(east, oter_id("field"));
        ground.visible[east.x()][east.y()] = false;
        CHECK(compare(east).empty());
        CHECK(square(east) == json{"?", 0});
    }
    SECTION("an isolated start clears a passable destination") {
        for (const auto dir : {point(1, 0), point(-1, 0), point(0, 1), point(0, -1)}) {
            overmaps.ter_set(start + dir, oter_id("empty_rock"));
        }
        CHECK(compare(east).empty());
        CHECK(square(east) == json{".", 15});
    }
    SECTION("unresolved ramps and ineligible requests stay local") {
        CHECK_FALSE(walk_to(start));
        CHECK_FALSE(walk_to(east + tripoint(0, 0, 1)));
        CHECK_FALSE(walk_to(start + point(256, 256)));
        overmaps.ter_set(start, oter_id("bridgehead_ground_north"));
        CHECK_FALSE(walk_to(east));
        CHECK(asked.empty());
        overmaps.ter_set(start, oter_id("field"));
        overmaps.ter_set(middle, oter_id("bridgehead_ground_north"));
        CHECK_FALSE(walk_to(east));
        REQUIRE(asked.size() == 1);
        CHECK(square(middle) == json{"!", 0});
    }
    SECTION("malformed replies identify the calculation") {
        const auto route = json{at(4, 0), at(3, 0), at(2, 0), at(1, 0), at(0, 0)};
        const auto wrong = std::vector<json>{
            nullptr,
            {{"status", "other"}},
            {{"status", "selected"}, {"route", json::array()}, {"confirm", false}},
            {{"status", "selected"}, {"route", route}},
            {{"status", "selected"}, {"route", route}, {"confirm", true}},
            {{"status", "selected"},
             {"route", {at(3, 0), at(2, 0), at(1, 0), at(0, 0)}},
             {"confirm", false}},
            {{"status", "selected"}, {"route", {at(4, 0), at(3, 0)}}, {"confirm", false}},
            {{"status", "selected"},
             {"route", {at(4, 0), at(3, 1), at(2, 0), at(1, 0), at(0, 0)}},
             {"confirm", false}},
            {{"status", "selected"},
             {"route", {at(4, 0), at(3, 0), at(1, 0), at(0, 0)}},
             {"confirm", false}},
            {{"status", "selected"},
             {"route", {at(4, 0), at(3, 0), {start.x() + 2, start.y(), 1}, at(1, 0), at(0, 0)}},
             {"confirm", false}},
        };
        for (const auto& value : wrong) {
            reply = value;
            CAPTURE(value.dump());
            CHECK_THROWS_WITH(walk_to(east), Catch::Contains("overmap.walk/1"));
        }
        CHECK(asked.size() == wrong.size());
    }
}

/// Auto-travel delegates leg advancement and waypoint calculation to exp-server
/// (`overmap.travel/1`).
TEST_CASE("the server advances overmap travel legs", "[calculation][overmap][walk]") {
    clear_all_state();
    auto route = std::vector<tripoint_abs_omt>{
        tripoint_abs_omt(-287, 214, 0), tripoint_abs_omt(-288, 214, 0),
        tripoint_abs_omt(-289, 214, 0)};

    // First leg from start OMT targets the near edge of the intermediate OMT.
    const auto first = overmap_walk::advance_travel({
        .position = tripoint_abs_ms(-6926, 5148, 0),
        .route = route,
        .interrupted = false,
        .leg_done = true,
    });
    REQUIRE(first.has_value());
    CHECK_FALSE(first->arrived);
    REQUIRE(first->target.has_value());
    CHECK(*first->target == tripoint_abs_ms(-6912, 5148, 0));
    CHECK(route
          == std::vector<
              tripoint_abs_omt>{tripoint_abs_omt(-287, 214, 0), tripoint_abs_omt(-288, 214, 0)});

    // Second leg from the intermediate edge targets the centre of the final OMT.
    const auto second = overmap_walk::advance_travel({
        .position = tripoint_abs_ms(-6912, 5148, 0),
        .route = route,
        .interrupted = false,
        .leg_done = true,
    });
    REQUIRE(second.has_value());
    CHECK_FALSE(second->arrived);
    REQUIRE(second->target.has_value());
    CHECK(*second->target == tripoint_abs_ms(-6876, 5148, 0));
    CHECK(route == std::vector<tripoint_abs_omt>{tripoint_abs_omt(-287, 214, 0)});

    // Finishing the final leg beside an obstructed centre still counts as arrived when leg_done.
    const auto done = overmap_walk::advance_travel({
        .position = tripoint_abs_ms(-6875, 5148, 0),
        .route = route,
        .interrupted = false,
        .leg_done = true,
    });
    REQUIRE(done.has_value());
    CHECK(done->arrived);
    CHECK_FALSE(done->target.has_value());
    CHECK(route.empty());
}

namespace {
/// The avatar in the middle of a square, with a route of two more squares and a wall on the tile
/// where it would enter the next one. It then walks to the first free tile around the wall, which
/// is still in its own square.
struct blocked_entry {
    explicit blocked_entry(const point& direction) {
        clear_all_state();
        auto& you = get_avatar();
        home = you.abs_omt_pos();
        you.setpos(abs_to_bub(midpoint(project_bounds<coords::ms>(home))));
        next = home + direction;
        final = next + direction;
        you.omt_path = {final, next, home};
        const auto entry = clamp(you.abs_pos(), project_bounds<coords::ms>(next));
        REQUIRE(get_map().ter_set(abs_to_bub(entry), ter_id("t_wall")));
    }
    static auto start_leg() -> void {
        auto travel = player_activity(activity_id("ACT_TRAVELLING"));
        activity_handlers::travel_do_turn(&travel, &get_avatar());
    }
    static auto walk_leg() -> void {
        auto& you = get_avatar();
        REQUIRE_FALSE(you.get_auto_move_route().empty());
        you.setpos(you.get_auto_move_route().back());
        you.clear_destination();
    }
    tripoint_abs_omt home;
    tripoint_abs_omt next;
    tripoint_abs_omt final;
};
} // namespace

/// The first leg ends on the free tile in the own square. The next request must say that the leg is
/// done, as the place alone does not tell the server so.
TEST_CASE("a leg that ends beside a blocked entry is done", "[calculation][overmap][walk]") {
    const auto direction = GENERATE(point_east, point_south);
    CAPTURE(direction);
    const auto way = blocked_entry(direction);
    auto& you = get_avatar();
    way.start_leg();
    way.walk_leg();
    REQUIRE(you.abs_omt_pos() == way.home);
    const auto end = you.abs_pos();

    auto asked = std::vector<json>{};
    {
        const auto server = scripted_server([&](const json& request) {
            if (request.at("method") == "overmap.travel/1") {
                asked.push_back(request.at("params"));
            }
            return line_of(request, {{"result", {{"status", "arrived"}, {"route", json::array()}}}});
        });
        way.start_leg();
    }
    REQUIRE(asked.size() == 1);
    CHECK(asked.front().at("position") == json{end.x(), end.y(), end.z()});
    CHECK(asked.front().at("leg_done") == true);
    CHECK(asked.front().at("route").size() == 2);
}

/// exp-server sends the avatar on to the last square, and not back to the wall.
TEST_CASE("travel passes a blocked entry", "[calculation][overmap][walk]") {
    const auto direction = GENERATE(point_east, point_south);
    CAPTURE(direction);
    const auto way = blocked_entry(direction);
    auto& you = get_avatar();
    way.start_leg();
    REQUIRE(you.omt_path == std::vector<tripoint_abs_omt>{way.final, way.next});
    way.walk_leg();
    REQUIRE(you.abs_omt_pos() == way.home);
    way.start_leg();
    REQUIRE(you.omt_path == std::vector<tripoint_abs_omt>{way.final});
    way.walk_leg();
    CHECK(you.abs_omt_pos() == way.final);
}

/// Someone who comes back after years tells a change of morale for each half hour away. All went in
/// one request, which was longer than the longest one, and the game ended when it loaded them.
TEST_CASE("the morale of a long absence goes in several requests", "[calculation][morale]") {
    // This script does not know the moods of exp-server, nor the other way round.
    forked_process::forget_moods();
    const auto forget = on_out_of_scope([] { forked_process::forget_moods(); });
    auto requests = 0;
    auto told = size_t{0};
    auto largest = size_t{0};
    const auto server = scripted_server([&](const json& request) {
        if (request.at("method") == "morale.open/1") {
            const auto opened =
                json{{"session", 1}, {"traits", json::array()}, {"effects", json::array()}};
            return line_of(request, {{"result", opened}});
        }
        ++requests;
        const auto changes = request.at("params").at("changes").size();
        told += changes;
        largest = std::max(largest, changes);
        const auto mood =
            json{{"level", 0}, {"values", json::array()}, {"problems", json::array()}};
        return line_of(request, {{"result", {{"mood", mood}}}});
    });
    auto mood = player_morale{};
    // A small part of what fits into one, so that the case is quick.
    for (auto n = 0; n < 2500; ++n) { mood.decay(30_minutes); }

    CHECK(mood.get_level() == 0);
    CHECK(requests > 1);
    CHECK(told == 2500);
    CHECK(largest <= 1000);
}

/// Mods name weather types and patterns, and nothing checks that these names are UTF-8.
TEST_CASE("a name that is not UTF-8 arrives with a mark in its place", "[calculation]") {
    const auto server = scripted_server([&](const json& request) {
        return line_of(request, {{"result", request.at("params")}});
    });
    CHECK(calculation::ask("test/1", json{{"id", "a\xff"}}) == json{{"id", "a\uFFFD"}});
}

/// The player may have typed a page of the diary that the server then does not take.
TEST_CASE("a text that the server refused is offered again", "[calculation][text_screens]") {
    using namespace client_screen_test;
    namespace ec = engine_client;
    const auto guard = screen_guard{};
    auto asked = json{
        {"game", 1},
        {"context", "DEFAULTMODE"},
        {"actions", json::array()},
        {"ask", {{"edit", "old"}}},
        {"screen",
         {{"kind", "test"},
          {"title", "Test"},
          {"root", {{"id", "test:text"}, {"kind", "text"}, {"markup", ""}}},
          {"affordances", json::array()}}}};
    auto acts = 0;
    const auto server = scripted_server([&](const json& request) {
        if (request.at("method") == "test.start/1") {
            return line_of(request, {{"result", asked}});
        }
        ++acts;
        return line_of(request, {{"error", {{"message", "no"}}}});
    });
    auto shown = std::vector<std::string>{};
    auto answers = std::vector<std::string>{"YES", "NO", "NO", "NO"};
    const auto edit = [&](const std::string& typed) {
        open_stack([] { CHECK_FALSE(server_screen::run("test", json::object()).has_value()); },
                   [&](const snapshot_t&, const ec::screen_view& screen) {
                       const auto* const editor =
                           screen.root ? ec::find_component(*screen.root, "editor") : nullptr;
                       if (!editor) {
                           REQUIRE_FALSE(answers.empty());
                           const auto answer = answers.front();
                           answers.erase(answers.begin());
                           return run_action(answer);
                       }
                       shown.push_back(std::get<ec::form_body>(editor->body).fields.at(0).value);
                       return invoke_event(screen, "editor:submit", {.text = typed});
                   });
    };
    asked["screen"]["focus"] = {"test:text", "monday"};
    edit("typed");
    CHECK(acts == 2);
    // Another page does not get the text, and the first one still has it.
    asked["screen"]["focus"] = {"test:text", "tuesday"};
    edit("old");
    asked["screen"]["focus"] = {"test:text", "monday"};
    edit("old");
    CHECK(shown == std::vector<std::string>{"old", "old", "old\ntyped"});
    CHECK(answers.empty());
}

/// The request must hold what the mods say, and one query must become as few requests as fit into a
/// line. 20,000 full samples need three, and every sample has to come back once and in order.
TEST_CASE(
    "weather asks with the data of the mods and splits long queries", "[calculation][weather]") {
    auto requests = std::vector<json>{};
    const auto server = scripted_server([&](const json& request) {
        requests.push_back(request.at("params"));
        return fake_weather(request);
    });
    const auto& wgen = base_weathers::get(base_weather_id("test_weather_base"));
    const auto tracks = std::vector<weather_track>{
        {.pos = {5, -7}, .start = calendar::turn_zero + 1_hours, .step = 1_minutes, .count = 9000},
        {.pos = {6, -7}, .count = 0},
        {.pos = {7, -7}, .count = 11'000}};
    CHECK(wgen.points({.tracks = tracks, .seed = 42}).size() == 20'000);
    REQUIRE(requests.size() == 3);
    const auto& climate = requests.at(0).at("climate");
    CHECK(climate.at("seed") == 42);
    CHECK(climate.at("kinds").size() == wgen.weather_types.size());
    CHECK(climate.at("kinds").at(1).at("requirements").at("required_weather_patterns")
          == json{{"test_weather_front", 1.0}, {"test_weather_secondary", 2.0}});
    // No limit that a type leaves open.
    CHECK_FALSE(climate.at("kinds").at(0).at("requirements").contains("wind_max_mps"));
    // Each part of a track is only in daylight or only in the dark, at its own time.
    auto samples = std::map<int, int>{};
    for (const auto& track : requests.at(1).at("tracks")) {
        const auto x = track.at("x").get<int>();
        const auto step = track.at("step").get<int>();
        CHECK(
            track.at("start") == (x == 5 ? 3600 + (8000 + samples[x]) * step : samples[x] * step));
        const auto start = calendar::turn_zero + track.at("start").get<int>() * 1_turns;
        const auto count = track.at("count").get<int>();
        CHECK(track.at("day") == is_day(start));
        CHECK(track.at("day") == is_day(start + (count - 1) * step * 1_turns));
        samples[x] += count;
    }
    CHECK(samples == std::map<int, int>{{5, 1000}, {7, 7000}});
    CHECK(requests.at(1).at("tracks").size() > 2);

    requests.clear();
    const auto air = wgen.temperatures({.tracks = tracks, .seed = 42});
    CHECK(requests.size() == 1);
    CHECK(air.size() == 20'000);
    CHECK(air.back() == units::from_millidegree_celsius(29'999));
}

/// A wrong temperature would spoil food without a sign, so there is no value after a failure.
TEST_CASE("weather without an answer gives no value", "[calculation][weather]") {
    const auto& wgen = base_weathers::get(base_weather_id("default"));
    const auto query = weather_query{.tracks = {{.count = 2}}};
    for (const auto& result : std::vector<json>{
             nullptr,
             {{"temperature_mc", {1}}},
             {{"temperature_mc", {1, "2"}}},
             {{"points", {1, 2}}}}) {
        CAPTURE(result.dump());
        const auto server = scripted_server([&](const json& request) {
            return line_of(request, {{"result", result}});
        });
        CHECK_THROWS_WITH(wgen.temperatures(query), Catch::Contains("weather.sample/1"));
    }
}

/// Food in two submaps that were away for days asks once, and rots as it does when each item asks
/// for itself. A second item with the same past needs no samples of its own.
TEST_CASE("food of several submaps asks for its weather once", "[calculation][weather][rot]") {
    clear_all_state();
    auto& here = get_map();
    auto& buffer = MAPBUFFER_REGISTRY.get(here.get_bound_dimension());
    const auto places = std::vector<tripoint_bub_ms>{{60, 60, 0}, {60, 60, 0}, {75, 60, 0}};
    auto submaps = std::vector<tripoint_abs_sm>{};
    for (const auto& pos : places) { submaps.push_back(project_to<coords::sm>(bub_to_abs(pos))); }
    REQUIRE(submaps.at(0) != submaps.at(2));
    // Runs after the turn is back. A submap from the future does not age in the tests that follow.
    const auto restore_submaps = on_out_of_scope([&]() {
        for (const auto& pos : submaps) {
            buffer.lookup_submap_in_memory(pos)->last_touched = calendar::turn;
        }
    });
    const auto restore_turn = restore_on_out_of_scope(calendar::turn);
    const auto away = [&](const bool together) {
        auto samples = std::vector<int>{};
        const auto server = scripted_server([&](const json& request) {
            const auto& input = request.at("params");
            auto count = 0;
            for (const auto& track : input.at("tracks")) { count += track.at("count").get<int>(); }
            if (input.at("want") == "temperature") { samples.push_back(count); }
            // The same weather for every place, so that the split does not matter.
            return line_of(
                request, {{"result", {{"temperature_mc", std::vector<int>(count, 21'000)}}}});
        });
        calendar::turn = calendar::start_of_cataclysm + 91_days;
        for (const auto& pos : places) {
            here.i_clear(pos);
            here.add_item(pos, item::spawn("test_auto_consume_food_soon", calendar::turn));
            here.add_item(pos, item::spawn("test_auto_consume_food_soon", calendar::turn));
        }
        calendar::turn += 30_hours + 30_minutes;
        for (const auto& pos : submaps) {
            buffer.lookup_submap_in_memory(pos)->last_touched = calendar::turn - 1_turns;
        }
        {
            const auto batch =
                together ? std::optional<rot::weather_batch>(std::in_place, buffer, submaps)
                         : std::nullopt;
            for (const auto& pos : submaps) { buffer.actualize_submap(pos); }
        }
        auto rot = std::vector<time_duration>{};
        for (const auto& pos : places) {
            for (const auto* const it : here.i_at(pos)) { rot.push_back(it->get_rot()); }
        }
        return std::pair{samples, rot};
    };
    const auto [once, rot] = away(true);
    // 29 full hours and the half hour up to an hour ago, at two places.
    CHECK(once == std::vector{60});
    const auto [each, same_rot] = away(false);
    CHECK(each == std::vector{30, 30});
    CHECK(rot == same_rot);
    CHECK_FALSE(rot.empty());
    CHECK(std::ranges::all_of(rot, [](const auto& value) { return value > 0_turns; }));
}

/// A corpse that rots away leaves pieces as old as itself and without a place, while its submap is
/// brought up to date. They must share one request instead of asking for each piece.
TEST_CASE("pieces of the same age ask for their weather once", "[calculation][weather][rot]") {
    clear_all_state();
    const auto restore_turn = restore_on_out_of_scope(calendar::turn);
    calendar::turn = calendar::start_of_cataclysm + 91_days;
    const auto birthday = calendar::turn - 30_hours;
    auto asked = 0;
    const auto server = scripted_server([&](const json& request) {
        ++asked;
        return fake_weather(request);
    });
    const auto batch =
        rot::weather_batch(MAPBUFFER_REGISTRY.get(get_map().get_bound_dimension()), {});
    const auto first = item::spawn("test_auto_consume_food_soon", birthday);
    const auto second = item::spawn("test_auto_consume_food_soon", birthday);
    CHECK(first->get_relative_rot() > 0);
    CHECK(second->get_relative_rot() == first->get_relative_rot());
    CHECK(asked == 1);
}

/// A list of vehicle cargo asks for each item. Items of one place and age share the answer until
/// the turn ends.
TEST_CASE("food without a batch asks once in a turn", "[calculation][weather][rot]") {
    clear_all_state();
    const auto restore_turn = restore_on_out_of_scope(calendar::turn);
    calendar::turn = calendar::start_of_cataclysm + 93_days;
    auto asked = 0;
    const auto server = scripted_server([&](const json& request) {
        ++asked;
        return fake_weather(request);
    });
    const auto rot_of = [](const time_duration& age) {
        const auto food = item::spawn("test_auto_consume_food_soon", calendar::turn - age);
        return food->get_relative_rot();
    };
    const auto first = rot_of(30_hours);
    CHECK(first > 0);
    CHECK(rot_of(30_hours) == first);
    CHECK(asked == 1);
    CHECK(rot_of(20_hours) < first);
    CHECK(asked == 2);
    calendar::turn += 1_turns;
    CHECK(rot_of(30_hours) > 0);
    CHECK(asked == 3);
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
/// exp-server gives a client the notes of whoever it was last told of, so the game tells it at the
/// boundary after every change of the character or the dimension, and only then.
TEST_CASE("the server hears who plays and where", "[calculation][overmap][notes]") {
    clear_all_state();
    auto& you = get_avatar();
    const auto was_running = game_session::running();
    const auto name = you.get_save_id();
    const auto origin = player_reality_bubble_origin();
    const auto pocket = dimension_id("notes_at_" + get_pid_string());
    const auto cleanup = on_out_of_scope([&] {
        g->travel_to_dimension(dimension_id(), world_type_id(), std::nullopt, origin);
        g->delete_dimension(pocket);
        switch_character(name);
        game_session::set_running(was_running);
        clear_all_state();
    });
    game_session::set_running(true);

    auto told = std::vector<json>{};
    const auto listen = [&](const json& request) {
        if (request.at("method") == "notes.at") {
            auto params = request.at("params");
            params.erase("world");
            told.push_back(params);
        }
        return line_of(request, {{"result", json::object()}});
    };
    // The boundary that every request of a client waits for.
    const auto boundary = [] {
        auto session = engine_client::session{};
        auto server = bn::mcp::engine_server{
            {.submit = [](const auto&) { return true; }, .has_input = [] { return false; }},
            {.authority = &session}};
        auto in = std::istringstream{};
        auto out = std::ostringstream{};
        auto err = std::ostringstream{};
        server.pump_until_input({.in = in, .out = out, .err = err});
    };
    const auto who = [](const std::string& player, const std::string& dimension) {
        return json{{"player", base64_encode(player)}, {"dimension", dimension}};
    };

    switch_character("First");
    {
        const auto server = scripted_server(listen);
        boundary();
        boundary();
        you.set_save_id("Second");
        boundary();
    }
    CHECK(told == std::vector<json>{who("First", ""), who("Second", "")});

    auto data = pocket_dimension_data{};
    const auto target = you.abs_omt_pos();
    data.entry_point = project_combine(target, point_omt_ms(SEEX, SEEY));
    data.bounds = dimension_bounds{
        .min_bound = project_to<coords::sm>(target),
        .max_bound = project_to<coords::sm>(target) + point_rel_sm::south_east(),
        .boundary_terrain = ter_str_id("t_pd_border"),
        .boundary_overmap_terrain = oter_str_id("pd_border"),
    };
    REQUIRE(g->travel_to_dimension(
        pocket, world_type_id("pocket_dimension"), data,
        project_to<coords::sm>(data.entry_point)
            - tripoint_rel_sm(g_half_mapsize, g_half_mapsize, 0)));
    told.clear();
    {
        const auto server = scripted_server(listen);
        boundary();
        game_session::set_running(false);
        boundary();
        boundary();
    }
    CHECK(
        told
        == std::vector<
            json>{who("Second", pocket.str()), json{{"player", nullptr}, {"dimension", nullptr}}});
}

#endif
