#pragma once

#include <chrono>
#include <cstdint>
#include <exception>
#include <expected>
#include <functional>
#include <nlohmann/json.hpp>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

/// Rules that run in the Rust server and have no C++ version.
///
/// exp-server opens a loopback TCP port before it starts this engine and passes the port and a
/// token in the environment. Tests and tools get them from `exp-server --calculate-for PROGRAM`.
///
/// Any thread may ask, also while it holds a lock: the server answers without the game, the client
/// or another request, and it may be silent only for a limited time. The game thread tells the
/// client that it waits. A request may arrive twice when a connection breaks. That is harmless for
/// a pure rule. One that changes what the server keeps carries a session and a step, and the server
/// applies each step once. Pass a `seed` from the caller's own random engine to a rule that needs
/// chance.
namespace calculation {

struct server {
    /// On the loopback address. 0 means that there is no server.
    int port = 0;
    /// Never write it to a log.
    std::string token;
    /// How long the server may be silent. One that works says so every two seconds, and one that
    /// died closes the connection, so only a frozen one is silent for longer.
    std::chrono::milliseconds patience = std::chrono::seconds(60);
    /// Which start of the engine this is, for the world. 0 for a server that has no world.
    std::uint64_t generation = 0;
};

/// The server that the environment named at the start of the program.
auto configured_server() -> const server&;
/// Whether this thread still has a connection. It ends before the globals are destroyed.
auto can_ask() -> bool;
/// Ask another server from now on. For tests, while no other thread asks.
auto use_server(server other) -> void;

/// Ask for `name`, which includes the version. Returns the answer or the reason why there is none.
auto ask(const std::string& name, const nlohmann::json& input)
    -> std::expected<nlohmann::json, std::string>;

/// A number for a request that starts something on the server. The server knows a copy of an older
/// request by it.
auto opening() -> std::uint64_t;

/// Ask for something that the game cannot go on without: a wrong temperature would spoil food and
/// harm people without a sign. `decode` throws if the answer makes no sense. After any failure the
/// program ends at once with an error status, so nothing of this turn can reach a save and the last
/// save stands. Tests get an exception.
auto demand(
    const std::string& name, const nlohmann::json& input,
    const std::function<auto(const nlohmann::json&)->void>& decode) -> void;

/// Decode an answer that came earlier. A failure ends the program as in demand().
auto decode_or_fail(
    const std::string& name, const nlohmann::json& answer,
    const std::function<auto(const nlohmann::json&)->void>& decode) -> void;

struct world_answer {
    nlohmann::json result;
    std::string document;
};

/// Another server has the world, so another running game has it open.
struct world_in_use: std::runtime_error {
    using std::runtime_error::runtime_error;
};

/// Ask for or change something in the world that the server keeps. A change is applied once, also
/// if the connection breaks. Returns what went wrong, such as a full disk. The program ends as in
/// demand() if the server is gone or has replaced this engine. Throws world_in_use if another
/// server has the world.
auto ask_world(
    const std::string& name, const nlohmann::json& input,
    std::optional<std::string_view> document = std::nullopt)
    -> std::expected<world_answer, std::string>;

/// Tell the player, once for each calculation, that a part of the game is missing. Log the rest.
auto report(const std::string& name, const std::string& reason) -> void;
/// Show something that the player must know. Any thread may call it.
auto tell_player(const std::string& text) -> void;
/// While one lives on a thread, the messages of tell_player(), tell_error() and debugmsg() wait, as
/// showing one draws the game, which loads squares. The last to end shows them, so declare it before
/// a lock to show them after the lock. Workers queue their messages already.
class held_messages {
public:
    held_messages();
    ~held_messages();
    held_messages(const held_messages&) = delete;
    auto operator=(const held_messages&) -> held_messages& = delete;
};
/// For debugmsg(): whether held_messages takes the prompt into the queue of the workers.
auto keeps_prompt() -> bool;
/// A debugmsg() that held_messages delays.
auto tell_error(const std::string& text) -> void;
/// For tests: called with each text of tell_player() and tell_error() that the game thread shows.
auto watch_messages(std::function<auto(const std::string&)->void> watcher) -> void;
/// Show what report() and tell_player() could not show from worker threads. Call it on the main
/// thread after their work.
auto show_worker_reports() -> void;

/// Ask and decode the answer. `decode` throws if the answer makes no sense, so nothing of it is
/// used. An empty result was reported. The caller then leaves the world as it is.
template <typename T>
auto get(const std::string& name, const nlohmann::json& input,
         const std::function<auto(const nlohmann::json&)->T>& decode) -> std::optional<T> {
    const auto answer = ask(name, input);
    if (!answer) {
        report(name, answer.error());
        return std::nullopt;
    }
    try {
        return decode(*answer);
    } catch (const std::exception& error) {
        report(name, std::string("wrong answer: ") + error.what());
        return std::nullopt;
    }
}

} // namespace calculation
