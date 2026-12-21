#include "engine_client/turn_offload.h"

#if defined(__unix__) || defined(__APPLE__)
#    include "avatar.h"
#    include "cata_utility.h"
#    include "catch/catch.hpp"
#    include "game.h"
#    include "map/map.h"
#    include "map_helpers.h"
#    include "monster.h"
#    include "overmap/overmap.h"
#    include "overmap/overmapbuffer.h"
#    include "rng.h"
#    include "scent_map.h"
#    include "sounds.h"
#    include "state_helpers.h"
#    include "weather/weather.h"

#    include <cstring>
#    include <nlohmann/json.hpp>
#    include <poll.h>
#    include <sys/socket.h>
#    include <sys/un.h>
#    include <thread>
#    include <unistd.h>

namespace {
using nlohmann::json;

/// Scripted single-client worker for machines without exp-replay and for invalid replies.
struct worker {
    char directory[32] = "/tmp/bn-turn-XXXXXX";
    int listener = -1;
    std::jthread server;
    std::vector<json> requests;

    auto start(std::vector<json> replies) -> void {
        REQUIRE(mkdtemp(directory) != nullptr);
        turn_offload::socket_path = std::string(directory) + "/sock";
        auto address = sockaddr_un{};
        address.sun_family = AF_UNIX;
        std::memcpy(address.sun_path, turn_offload::socket_path.c_str(),
                    turn_offload::socket_path.size() + 1);
        listener = socket(AF_UNIX, SOCK_STREAM, 0);
        REQUIRE(listener >= 0);
        REQUIRE(bind(listener, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) == 0);
        REQUIRE(listen(listener, 1) == 0);
        server = std::jthread([this, replies = std::move(replies)] {
            auto ready = pollfd{.fd = listener, .events = POLLIN, .revents = 0};
            if (poll(&ready, 1, 2000) <= 0) { return; }
            const auto peer = accept(listener, nullptr, nullptr);
            if (peer < 0) { return; }
            const auto cleanup = on_out_of_scope([peer] { close(peer); });
            ready.fd = peer;
            for (const auto& result : replies) {
                auto line = std::string{};
                auto c = char{};
                while (poll(&ready, 1, 2000) > 0 && recv(peer, &c, 1, 0) == 1 && c != '\n') {
                    line += c;
                }
                auto message = json::parse(line, nullptr, false);
                if (message.is_discarded()) { return; }
                requests.push_back(message);
                if (result.is_null()) { return; }
                auto response =
                    json{{"jsonrpc", "2.0"}, {"id", message.at("id")}, {"result", result}};
                if (result == "wrong id") {
                    response["id"] = 0;
                    response["result"] = {{"step", "hourly_rot"}, {"points", {123}}, {"rng", 42}};
                }
                if (result == "error") {
                    response.erase("result");
                    response["error"] = {{"code", -32602}, {"message", "bad arguments"}};
                }
                const auto wire = response.dump() + "\n";
#    ifdef MSG_NOSIGNAL
                send(peer, wire.data(), wire.size(), MSG_NOSIGNAL);
#    else
                const auto on = 1;
                setsockopt(peer, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof(on));
                send(peer, wire.data(), wire.size(), 0);
#    endif
            }
        });
    }
    ~worker() {
        if (server.joinable()) { server.join(); }
        if (listener >= 0) {
            close(listener);
            unlink((std::string(directory) + "/sock").c_str());
            rmdir(directory);
        }
    }
};

const auto hello = json{
    {"version", "0.1"},
    {"capabilities",
     {"turn_hourly_rot", "turn_sound_reach", "turn_horde_decay", "turn_scent_decay",
      "turn_footsteps", "turn_batch"}}};
} // namespace

/// With EXP_TURN_OFFLOAD_SOCKET set, require real replies for every step. Otherwise replay
/// protocol examples over a private socket. A local fallback cannot satisfy these assertions.
TEST_CASE("turn worker matches BN and consumes only the description draw", "[turn_offload]") {
    const auto restore = restore_on_out_of_scope(turn_offload::socket_path);
    const auto engine = restore_on_out_of_scope(rng_get_engine());
    rng_get_engine().seed(1);
    const auto temp = units::from_millidegree_celsius(17777);
    const auto local = [&] {
        const auto path = restore_on_out_of_scope(turn_offload::socket_path);
        turn_offload::socket_path.clear();
        return get_hourly_rotpoints_at_temp(temp);
    }();
    auto mock = worker{};
    if (turn_offload::socket_path.empty()) {
        mock.start(
            {hello, json::parse(R"({"step":"hourly_rot","points":[3600],"rng":1})"),
             json::parse(R"({"step":"sound_reach","distance":3,"rng":1})"),
             json::parse(R"({"step":"horde_decay","population":8,"radius":8,"rng":1})"),
             json::parse(R"({"step":"scent_decay","values":[0,0,3],"any":true,"rng":1})"),
             json::parse(
                 R"({"step":"footsteps","sounds":[{"at":[-1,2,0],"volume_db":70,"faction":"worm","description":"tap"}],"rng":16807})"),
             json::parse(
                 R"({"step":"batch","deltas":[{"step":"hourly_rot","points":[0,372,19501,21240]},{"step":"scent_decay","values":[0],"any":false}],"rng":16807})")});
    }
    CHECK(turn_offload::hourly_rot(17777) == local);
    CHECK(turn_offload::sound_reach({.radius = 1, .volume = 2603, .absorption = 0})
          == average_minvol_distance(1, 2603, 0));
    auto population = 11u;
    auto radius = 9u;
    REQUIRE(turn_offload::decay_group(population, radius));
    CHECK(population == 11u * 4 / 5);
    CHECK(radius == 9u * 9 / 10);
    auto cells = std::array{0, 1, 4};
    REQUIRE(turn_offload::wash_scent(cells) == true);
    CHECK(cells == std::array{0, 0, 3});
    CHECK(rng_get_engine() == cata_default_random_engine(1));
    const auto choices = std::vector<std::string>{"tap", "thud"};
    const auto description = choices[rng(0, 1)];
    const auto next = rng_get_engine()();
    rng_get_engine().seed(1);
    const auto sound = turn_offload::footsteps(
        {.to = {-1, 2, 0},
         .volume_ml = 50000,
         .flies = false,
         .digging = true,
         .loud = true,
         .faction = "worm",
         .descriptions = choices});
    REQUIRE(sound);
    CHECK(sound->volume == 70);
    CHECK(sound->description == description);
    const auto batch = turn_offload::request(json::parse(
        R"({"step":"batch","steps":[{"step":"hourly_rot","temperatures_mc":[-1,500,40000,40001]},{"step":"scent_decay","values":[1]}]})"));
    REQUIRE(!batch.is_null());
    CHECK(
        batch.at("deltas")
        == json::parse(
            R"([{"step":"hourly_rot","points":[0,372,19501,21240]},{"step":"scent_decay","values":[0],"any":false}])"));
    CHECK(rng_get_engine()() == next);
    if (mock.server.joinable()) {
        mock.server.join();
        REQUIRE(mock.requests.size() == 7);
        CHECK(mock.requests.front().at("method") == "exp.offload.hello");
        for (auto i = size_t{1}; i < mock.requests.size(); ++i) {
            CHECK(mock.requests[i].at("method") == "exp.offload.turn");
            CHECK(mock.requests[i].at("id") > mock.requests[i - 1].at("id"));
        }
    }
}

/// Feed bad replies through the production rot lookup. The sentinel would corrupt rot
/// if accepted, and even a well-formed but changed RNG must be rejected for this step.
TEST_CASE("turn worker failures leave the original local calculation intact", "[turn_offload]") {
    const auto restore = restore_on_out_of_scope(turn_offload::socket_path);
    const auto engine = restore_on_out_of_scope(rng_get_engine());
    auto handshake = hello;
    auto reply = json{{"step", "hourly_rot"}, {"points", {123}}, {"rng", 42}};
    SECTION("unsupported") { handshake["capabilities"] = {"turn_footsteps"}; }
    SECTION("version") { handshake["version"] = "0.2"; }
    SECTION("disconnect") { reply = nullptr; }
    SECTION("rpc error") { reply = "error"; }
    SECTION("id") { reply = "wrong id"; }
    SECTION("step") { reply["step"] = "scent_decay"; }
    SECTION("rng zero") { reply["rng"] = 0; }
    SECTION("rng overflow") { reply["rng"] = 2147483647; }
    SECTION("unexpected draw") { reply["rng"] = 43; }
    SECTION("missing point") { reply["points"] = json::array(); }
    /// The Catch listener reseeds BN when entering each section.
    rng_get_engine().seed(42);
    auto mock = worker{};
    if (handshake == hello) {
        mock.start({handshake, reply});
    } else {
        mock.start({handshake});
    }
    CHECK(get_hourly_rotpoints_at_temp(18_c) == 3600);
    CHECK(rng_get_engine() == cata_default_random_engine(42));
    mock.server.join();
    REQUIRE(mock.requests.size() == (handshake == hello ? 2 : 1));
}

/// Compare the actual queued movement event and the next random draw after duplicate
/// arrivals. Run with a live socket to cover both footstep and flood boundary requests.
TEST_CASE("monster footsteps preserve the BN sound queue and RNG", "[turn_offload]") {
    const auto engine = restore_on_out_of_scope(rng_get_engine());
    const auto path = restore_on_out_of_scope(turn_offload::socket_path);
    const auto endpoint = turn_offload::socket_path;
    turn_offload::socket_path.clear();
    clear_all_state();
    build_test_map(ter_id("t_floor"));
    const auto cleanup = on_out_of_scope([] { sounds::reset_sounds(); });
    const auto p = tripoint_bub_ms(62, 62, 0);
    auto mon = monster(mtype_id("mon_zombie"), p);
    auto& here = get_map();
    const auto walk = [&] {
        sounds::reset_sounds();
        mon.made_footstep = false;
        rng_get_engine().seed(12345);
        mon.footsteps(p);
        mon.footsteps(p);
        here.batch_flood_fill_sounds();
        REQUIRE(here.m_sound_cache.sound_instances.size() == 1);
        return here.m_sound_cache.sound_instances.front().sound;
    };
    const auto local = walk();
    const auto next = rng_get_engine()();
    const auto distance = here.m_sound_cache.sound_instances.front().approximate_minvol_distance;
    auto mock = worker{};
    if (endpoint.empty()) {
        mock.start({hello, nullptr});
    } else {
        turn_offload::socket_path = endpoint;
    }
    const auto actual = walk();
    CHECK(rng_get_engine()() == next);
    CHECK(here.m_sound_cache.sound_instances.front().approximate_minvol_distance == distance);
    CHECK(actual.origin == local.origin);
    CHECK(actual.volume == local.volume);
    CHECK(actual.description == local.description);
    CHECK(actual.monfaction == local.monfaction);
    CHECK(actual.from_monster);
    CHECK(actual.movement_noise);
    CHECK(actual.category == sounds::sound_t::movement);
    if (mock.server.joinable()) {
        mock.server.join();
        REQUIRE(mock.requests.size() == 2);
        const auto& params = mock.requests.back().at("params");
        CHECK(params.at("step") == "footsteps");
        CHECK(params.at("rng") == 12345);
        CHECK(params.at("arrivals").at(0).at("to")
              == json::array({bub_to_abs(p).x(), bub_to_abs(p).y(), bub_to_abs(p).z()}));
    }
}

/// Check a full tracked submap, including the final wash that clears its tracking flag.
TEST_CASE("rain washes tracked scent through zero", "[turn_offload]") {
    const auto engine = restore_on_out_of_scope(rng_get_engine());
    clear_all_state();
    build_test_map(ter_id("t_floor"));
    const auto p = tripoint_bub_ms(62, 62, 0);
    const auto path = restore_on_out_of_scope(turn_offload::socket_path);
    auto mock = worker{};
    if (turn_offload::socket_path.empty()) {
        auto values = std::vector<int>(SEEX * SEEY);
        values[(p.x() % SEEX) * SEEY + p.y() % SEEY] = 1;
        rng_get_engine().seed(1);
        mock.start(
            {hello,
             {{"step", "scent_decay"}, {"rng", 1}, {"any", true}, {"values", values}},
             {{"step", "scent_decay"},
              {"rng", 1},
              {"any", false},
              {"values", std::vector<int>(SEEX * SEEY)}}});
    }
    auto scent = scent_map(*g, get_map());
    scent.set(p, 2);
    scent.decay();
    CHECK(scent.get(p) == 1);
    scent.decay();
    CHECK(scent.get(p) == 0);
    if (mock.server.joinable()) {
        mock.server.join();
        REQUIRE(mock.requests.size() == 3);
        CHECK(mock.requests.back().at("params").at("values").size() == SEEX * SEEY);
    }
}

/// Exercise the daily overmap update with a private buffer, keeping neighbouring
/// groups and the player's live overmap out of the comparison.
TEST_CASE("daily dying group update matches local truncation", "[turn_offload]") {
    const auto engine = restore_on_out_of_scope(rng_get_engine());
    const auto path = restore_on_out_of_scope(turn_offload::socket_path);
    const auto endpoint = turn_offload::socket_path;
    turn_offload::socket_path.clear();
    auto buffer = overmapbuffer{};
    auto group = mongroup(mongroup_id("GROUP_ZOMBIE"), get_avatar().abs_sm_pos(), 1, 11);
    group.dying = true;
    auto* stored = buffer.create_horde(group);
    REQUIRE(stored != nullptr);
    stored->radius = 9;
    buffer.process_mongroups();
    const auto local = *stored;
    stored->population = 11;
    stored->radius = 9;
    turn_offload::socket_path = endpoint;
    auto mock = worker{};
    if (endpoint.empty()) {
        rng_get_engine().seed(1);
        mock.start(
            {hello, json::parse(R"({"step":"horde_decay","population":8,"radius":8,"rng":1})")});
    }
    buffer.process_mongroups();
    CHECK(stored->population == local.population);
    CHECK(stored->radius == local.radius);
    if (mock.server.joinable()) {
        mock.server.join();
        REQUIRE(mock.requests.size() == 2);
        CHECK(mock.requests.back().at("params").at("step") == "horde_decay");
    }
}

/// A flying arrival is silent, a default description consumes no draw, and a single
/// translated choice still advances BN's stream once. Check both output order and state.
TEST_CASE("ordered arrivals share a batch RNG", "[turn_offload]") {
    const auto restore = restore_on_out_of_scope(turn_offload::socket_path);
    const auto engine = restore_on_out_of_scope(rng_get_engine());
    rng_get_engine().seed(1);
    rng(0, 0);
    const auto next = rng_get_engine()();
    rng_get_engine().seed(1);
    const auto batch = json::parse(R"({"step":"batch","steps":[
        {"step":"footsteps","arrivals":[
            {"to":[1,2,3],"volume_ml":7500,"flies":true,"digging":false,"loud":false,"faction":"f","descriptions":["silent"]},
            {"to":[2,2,3],"volume_ml":46250,"flies":false,"digging":false,"loud":false,"faction":"f","descriptions":[]},
            {"to":[3,2,3],"volume_ml":483751,"flies":false,"digging":false,"loud":false,"faction":"f","descriptions":["탁"]}]},
        {"step":"hourly_rot","temperatures_mc":[0]}]})");
    const auto reply = json::parse(R"({"step":"batch","rng":16807,"deltas":[
        {"step":"footsteps","sounds":[
            {"at":[2,2,3],"volume_db":40,"description":"indistinct footsteps.","faction":"f"},
            {"at":[3,2,3],"volume_db":70,"description":"탁","faction":"f"}]},
        {"step":"hourly_rot","points":[0]}]})");
    auto mock = worker{};
    if (turn_offload::socket_path.empty()) { mock.start({hello, reply}); }
    CHECK(turn_offload::request(batch) == reply);
    CHECK(rng_get_engine()() == next);
}

/// A malformed later delta must discard the draw made by an earlier footstep.
TEST_CASE("batch rejection rolls back the entire RNG stream", "[turn_offload]") {
    const auto restore = restore_on_out_of_scope(turn_offload::socket_path);
    const auto engine = restore_on_out_of_scope(rng_get_engine());
    const auto batch = json::parse(R"({"step":"batch","steps":[
        {"step":"footsteps","arrivals":[{"to":[1,2,3],"volume_ml":50000,"flies":false,"digging":false,"loud":false,"faction":"f","descriptions":["tap"]}]},
        {"step":"hourly_rot","temperatures_mc":[0]}]})");
    auto reply = json::parse(R"({"step":"batch","rng":16807,"deltas":[
        {"step":"footsteps","sounds":[{"at":[1,2,3],"volume_db":50,"description":"tap","faction":"f"}]},
        {"step":"hourly_rot","points":[0]}]})");
    auto handshake = hello;
    SECTION("missing capability") { handshake["capabilities"] = {"turn_batch", "turn_footsteps"}; }
    SECTION("wrong count") { reply["deltas"].erase(1); }
    SECTION("wrong step") { reply["deltas"][1]["step"] = "sound_reach"; }
    SECTION("wrong RNG") { reply["rng"] = 1; }
    /// The Catch listener reseeds BN when entering each section.
    rng_get_engine().seed(1);
    auto mock = worker{};
    if (handshake == hello) {
        mock.start({handshake, reply});
    } else {
        mock.start({handshake});
    }
    REQUIRE(turn_offload::request(batch).is_null());
    CHECK(rng_get_engine() == cata_default_random_engine(1));
    mock.server.join();
    CHECK(mock.requests.size() == (handshake == hello ? 2 : 1));
}
#endif
