#if defined(_WIN32)
// Before every header that could include windows.h, which brings an older socket interface.
#    if !defined(WIN32_LEAN_AND_MEAN)
#        define WIN32_LEAN_AND_MEAN
#    endif
#    if !defined(NOMINMAX)
#        define NOMINMAX
#    endif
#    include <winsock2.h>
#    include <ws2tcpip.h>
#else
#    include <cerrno>
#    include <fcntl.h>
#    include <netinet/in.h>
#    include <netinet/tcp.h>
#    include <poll.h>
#    include <sys/socket.h>
#    include <sys/time.h>
#    include <unistd.h>
#endif

#include "cached_options.h"
#include "cursesdef.h"
#include "debug.h"
#include "engine_client/calculation.h"
#include "forked_process.h"
#include "game_client/loading_ui_client.h"
#include "output.h"
#include "thread_pool.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <mutex>
#include <random>
#include <set>
#include <stdexcept>
#include <string_view>
#include <utility>
#include <vector>
#include <zlib.h>

namespace {
using nlohmann::json;
using clock_type = std::chrono::steady_clock;

#if defined(_WIN32)
using socket_type = SOCKET;
constexpr auto no_socket = INVALID_SOCKET;
#else
using socket_type = int;
constexpr auto no_socket = -1;
#endif

constexpr auto port_variable = "EXP_CALC_PORT";
constexpr auto token_variable = "EXP_CALC_TOKEN";
constexpr auto generation_variable = "EXP_CALC_GENERATION";
/// The version of the framing and the greeting. exp-server has the same.
constexpr auto protocol_version = 1;
/// The longest request, which brings the records of a long game. exp-server has the same limit.
constexpr auto max_line = size_t{16} * 1024 * 1024;
/// A save can wait for a slow disk.
constexpr auto world_patience = std::chrono::minutes(5);
/// The server started another engine, so this one must not write anything.
constexpr auto stale_code = -32001;
/// Another server has the world. exp-server has the same number.
constexpr auto in_use_code = -32002;

/// The longest line with an answer. exp-server has the same limits.
auto longest_answer(const std::string& name) -> size_t {
    // Three masks of an overmap where every square differs from the last one need about 20 MB.
    if (name == "notes.read") { return size_t{24} * 1024 * 1024; }
    constexpr auto families = std::array{"records.", "scores.", "kills.", "diary."};
    const auto is_long =
        name == "overmap.generate/1" || name == "mapgen.generate/1" || name == "records_store.open"
        || std::ranges::any_of(families, [&](const auto* const family) {
               return name.starts_with(family);
           });
    return is_long ? max_line : max_line / 4;
}

/// The system takes a connection even while the server is frozen, so this needs less patience.
constexpr auto connect_patience = std::chrono::milliseconds(5000);

/// How often a waiting game thread tells the client that it is alive.
constexpr auto tick = std::chrono::milliseconds(100);

auto take_variable(const char* name) -> std::string {
    const auto* const value = std::getenv(name);
    if (value == nullptr) { return {}; }
    auto text = std::string(value);
    // Programs that this one starts have no use for it.
#if defined(_WIN32)
    _putenv_s(name, "");
#else
    unsetenv(name);
#endif
    return text;
}

auto server_from_environment() -> calculation::server {
    const auto port = take_variable(port_variable);
    auto found = calculation::server{};
    found.token = take_variable(token_variable);
    std::from_chars(port.data(), port.data() + port.size(), found.port);
    const auto start = take_variable(generation_variable);
    std::from_chars(start.data(), start.data() + start.size(), found.generation);
    if (found.port < 1 || found.port > 65535) { found.port = 0; }
    return found;
}

/// Read before main() starts a thread, because changing the environment is not thread-safe.
auto initial_server = server_from_environment();
auto current_server = initial_server;
/// Counts the calls of use_server(), so that every thread leaves its old connection.
auto generation = std::atomic<std::uint64_t>{1};
/// The port refused a connection. It belongs to one session, so nobody will listen on it again.
auto gone = std::atomic<bool>{false};
/// The port did not take the last connection in time. The next one gets only a moment.
auto stuck = std::atomic<bool>{false};

/// Workers cannot show a message, so theirs wait for the main thread.
auto reports_lock = std::mutex{};
auto waiting_reports = std::vector<std::string>{};
auto waiting_messages = std::vector<std::string>{};

struct held_text {
    bool error = false;
    std::string text;
};
thread_local auto message_holds = 0;
thread_local auto held_texts = std::vector<held_text>{};
thread_local auto kept_prompt = false;
auto message_watcher = std::function<auto(const std::string&)->void>{};

auto show(const held_text& message) -> void {
    if (message_watcher) { message_watcher(message.text); }
    if (message.error) {
        debugmsg("%s", message.text);
    } else {
        popup("%s", message.text);
    }
}

/// Run `act`, and only log what it throws.
auto log_failure(const std::function<auto()->void>& act) -> void {
    try {
        act();
    } catch (const std::exception& err) {
        DebugLog(DL::Warn, DC::Main) << "Could not show a message: " << err.what();
    } catch (...) { DebugLog(DL::Warn, DC::Main) << "Could not show a message"; }
}

auto show_or_hold(held_text message) -> void {
    if (message_holds > 0) {
        held_texts.push_back(std::move(message));
    } else {
        show(message);
    }
}

auto close_socket(socket_type handle) -> void {
#if defined(_WIN32)
    closesocket(handle);
#else
    close(handle);
#endif
}

auto set_blocking(socket_type handle, bool blocking) -> bool {
#if defined(_WIN32)
    auto mode = u_long{blocking ? 0UL : 1UL};
    return ioctlsocket(handle, FIONBIO, &mode) == 0;
#else
    const auto flags = fcntl(handle, F_GETFL);
    return flags >= 0
        && fcntl(handle, F_SETFL, blocking ? flags & ~O_NONBLOCK : flags | O_NONBLOCK) == 0;
#endif
}

enum class connected { yes, refused, no };

/// Connect within `limit`. Windows has no option for that, so this waits for the socket itself.
auto connect_within(socket_type handle, const sockaddr_in& address, std::chrono::milliseconds limit)
    -> connected {
    if (!set_blocking(handle, false)) { return connected::no; }
    const auto* const target = reinterpret_cast<const sockaddr*>(&address);
    if (connect(handle, target, sizeof(address)) != 0) {
#if defined(_WIN32)
        constexpr auto refused = WSAECONNREFUSED;
        if (WSAGetLastError() != WSAEWOULDBLOCK) { return connected::no; }
        auto ready = WSAPOLLFD{.fd = handle, .events = POLLOUT, .revents = 0};
        const auto count = WSAPoll(&ready, 1, static_cast<int>(limit.count()));
#else
        constexpr auto refused = ECONNREFUSED;
        if (errno == refused) { return connected::refused; }
        if (errno != EINPROGRESS) { return connected::no; }
        auto ready = pollfd{.fd = handle, .events = POLLOUT, .revents = 0};
        const auto count = poll(&ready, 1, static_cast<int>(limit.count()));
#endif
        auto error = 0;
        auto size = socklen_t{sizeof(error)};
        auto* const text = reinterpret_cast<char*>(&error);
        if (count <= 0 || getsockopt(handle, SOL_SOCKET, SO_ERROR, text, &size) != 0
            || error != 0) {
            return error == refused ? connected::refused : connected::no;
        }
    }
    return set_blocking(handle, true) ? connected::yes : connected::no;
}

auto was_interrupted() -> bool {
#if defined(_WIN32)
    return false;
#else
    return errno == EINTR;
#endif
}

auto open_socket() -> socket_type {
#if defined(_WIN32)
    static const auto started = [] {
        auto data = WSADATA{};
        return WSAStartup(MAKEWORD(2, 2), &data) == 0;
    }();
    if (!started) { return no_socket; }
    return WSASocketW(AF_INET, SOCK_STREAM, IPPROTO_TCP, nullptr, 0,
                      WSA_FLAG_OVERLAPPED | WSA_FLAG_NO_HANDLE_INHERIT);
#else
    const auto handle = socket(AF_INET, SOCK_STREAM, 0);
    if (handle >= 0) { fcntl(handle, F_SETFD, FD_CLOEXEC); }
    return handle;
#endif
}

struct socket_option {
    int level;
    int name;
};

template <typename T>
auto set_option(socket_type handle, socket_option option, const T& value) -> bool {
    // Windows takes the value as text.
    const auto* text = reinterpret_cast<const char*>(&value);
    return setsockopt(handle, option.level, option.name, text, sizeof(value)) == 0;
}

/// Every connection is a stream of numbered requests, which goes on after a reconnect.
auto last_stream = std::atomic<std::uint64_t>{0};

struct question {
    const std::string& name;
    const json& input;
    std::optional<std::string_view> document;
    std::chrono::milliseconds patience;
};

struct reply_frame {
    json head;
    std::string document;

    auto result() const -> std::expected<json, std::string> {
        if (const auto error = head.find("error"); error != head.end()) {
            return std::unexpected("the server refused: " + error->dump());
        }
        return head.at("result");
    }
};

using reply = std::expected<reply_frame, std::string>;

/// The connection of one thread. It stays open between calculations.
class connection {
public:
    connection() = default;
    connection(const connection&) = delete;
    auto operator=(const connection&) -> connection& = delete;
    ~connection() { disconnect(); }

    auto is_open() const -> bool { return handle_ != no_socket; }

    auto ask(const question& asked) -> reply {
        const auto now = generation.load();
        if (now != generation_) { disconnect(); }
        generation_ = now;
        longest_ = longest_answer(asked.name);
        patience_ = asked.patience;
        deadline_ = clock_type::now() + patience_;
        const auto reused = handle_ != no_socket;
        // A repeat keeps the id, so that the server applies a change of the world only once.
        auto request = json{{"id", ++id_}, {"method", asked.name}, {"params", asked.input}};
        const auto document = asked.document.value_or(std::string_view{});
        if (asked.document) {
            request["bytes"] = document.size();
            request["crc32"] =
                crc32_z(0, reinterpret_cast<const Bytef*>(document.data()), document.size());
        }
        auto answer = attempt(request, document);
        // The server may have closed an old connection, or the computer slept and the time ran out.
        // The server repeats its answer to a step that it has applied.
        if (!answer && reused && !is_open()) {
            deadline_ = clock_type::now() + patience_;
            answer = attempt(request, document);
        }
        return answer;
    }

private:
    auto disconnect() -> void {
        if (handle_ != no_socket) { close_socket(handle_); }
        handle_ = no_socket;
        rest_.clear();
    }

    /// After this error the next bytes of the connection could belong to anything.
    auto broken(std::string reason) -> std::unexpected<std::string> {
        disconnect();
        return std::unexpected(std::move(reason));
    }

    auto attempt(const json& request, std::string_view document) -> reply {
        if (handle_ == no_socket) {
            if (const auto ready = connect_and_greet(); !ready) {
                return std::unexpected(ready.error());
            }
        }
        return exchange(request, document);
    }

    auto connect_and_greet() -> std::expected<void, std::string> {
        if (gone) { return std::unexpected("the server is gone"); }
        handle_ = open_socket();
        if (handle_ == no_socket) { return std::unexpected("no socket"); }
        auto address = sockaddr_in{};
        address.sin_family = AF_INET;
        address.sin_port = htons(static_cast<std::uint16_t>(current_server.port));
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
#if defined(SO_NOSIGPIPE)
        set_option(handle_, {.level = SOL_SOCKET, .name = SO_NOSIGPIPE}, 1);
#endif
        if (!set_option(handle_, {.level = IPPROTO_TCP, .name = TCP_NODELAY}, 1) || !limit_wait()) {
            return broken("could not set up the socket");
        }
        const auto limit = stuck ? tick : std::min(connect_patience, patience_);
        const auto result = connect_within(handle_, address, limit);
        stuck = result == connected::no;
        if (result != connected::yes) {
            if (result == connected::refused) { gone = true; }
            return broken("could not connect to the server");
        }
        auto greeting = json{{"version", protocol_version}, {"token", current_server.token}};
        if (current_server.generation != 0) {
            greeting["generation"] = current_server.generation;
            greeting["stream"] = stream_;
        }
        const auto hello =
            exchange({{"id", 0}, {"method", "exp.calc.hello"}, {"params", greeting}}, {})
                .and_then(&reply_frame::result);
        if (!hello) { return broken(hello.error()); }
        if (!hello->is_object() || hello->value("version", json{}) != protocol_version) {
            return broken("the server speaks another version");
        }
        return {};
    }

    /// Let the next send wait until the deadline at most.
    auto limit_wait() -> bool {
        const auto left =
            std::chrono::ceil<std::chrono::milliseconds>(deadline_ - clock_type::now()).count();
        if (left <= 0) { return false; }
#if defined(_WIN32)
        const auto limit = static_cast<DWORD>(left);
#else
        auto limit = timeval{};
        limit.tv_sec = left / 1000;
        limit.tv_usec = left % 1000 * 1000;
#endif
        return set_option(handle_, {.level = SOL_SOCKET, .name = SO_SNDTIMEO}, limit);
    }

    /// Send a line and the raw bytes of a document. An answer has the same form.
    auto exchange(json request, std::string_view document) -> reply {
        request["jsonrpc"] = "2.0";
        // A name of a mod or a text from a damaged file may not be UTF-8.
        auto line = request.dump(-1, ' ', false, json::error_handler_t::replace) + '\n';
        if (line.size() > max_line) { return std::unexpected("the request is too long"); }
        if (!send_all(line) || !send_all(document)) {
            return broken("the server did not take the request");
        }
        auto answer = reply_frame{};
        auto notice = game_client::waiting_notice{};
        do {
            if (!receive_line(line, notice)) { return broken("the server did not answer"); }
            answer.head = json::parse(line, nullptr, false);
            deadline_ = clock_type::now() + patience_;
        } while (
            answer.head.is_object() && answer.head.value("method", json{}) == "exp.calc.working");
        if (!answer.head.is_object() || answer.head.value("id", json{}) != request.at("id")
            || answer.head.contains("result") == answer.head.contains("error")) {
            return broken("the server sent something else than an answer");
        }
        const auto size = answer.head.value("bytes", json(0));
        if (!size.is_number_unsigned() && size != 0) { return broken("a document without a size"); }
        while (rest_.size() < size.get<size_t>()) {
            if (!receive_some(notice)) { return broken("the document ended early"); }
        }
        // The server sends nothing after an answer.
        if (rest_.size() != size.get<size_t>()) {
            return broken("the server sent more than an answer");
        }
        answer.document = std::exchange(rest_, {});
        return answer;
    }

    auto send_all(std::string_view bytes) -> bool {
#if defined(MSG_NOSIGNAL)
        constexpr auto flags = MSG_NOSIGNAL;
#else
        constexpr auto flags = 0;
#endif
        while (!bytes.empty()) {
            if (!limit_wait()) { return false; }
            const auto sent = send(handle_, bytes.data(), static_cast<int>(bytes.size()), flags);
            if (sent < 0 && was_interrupted()) { continue; }
            if (sent <= 0) { return false; }
            bytes.remove_prefix(static_cast<size_t>(sent));
        }
        return true;
    }

    /// Wait a moment for the answer. A server that died closes the connection, which counts too.
    auto is_readable() -> bool {
#if defined(_WIN32)
        auto ready = WSAPOLLFD{.fd = handle_, .events = POLLIN, .revents = 0};
        return WSAPoll(&ready, 1, static_cast<int>(tick.count())) > 0;
#else
        auto ready = pollfd{.fd = handle_, .events = POLLIN, .revents = 0};
        return poll(&ready, 1, static_cast<int>(tick.count())) > 0;
#endif
    }

    /// Append what arrives next to `rest_`.
    auto receive_some(game_client::waiting_notice& notice) -> bool {
        char buffer[16384];
        while (true) {
            // Look once more after the deadline: if the computer slept, the server just woke as
            // well.
            const auto late = clock_type::now() >= deadline_;
            if (!is_readable()) {
                if (late) { return false; }
                notice.refresh();
                continue;
            }
            const auto count = recv(handle_, buffer, static_cast<int>(sizeof(buffer)), 0);
            if (count < 0 && was_interrupted()) { continue; }
            if (count > 0) { rest_.append(buffer, static_cast<size_t>(count)); }
            return count > 0;
        }
    }

    auto receive_line(std::string& line, game_client::waiting_notice& notice) -> bool {
        auto end = std::string::npos;
        for (auto searched = size_t{0}; end == std::string::npos;) {
            end = rest_.find('\n', searched);
            searched = rest_.size();
            if (end == std::string::npos && (searched >= longest_ || !receive_some(notice))) {
                return false;
            }
        }
        line.assign(rest_, 0, end);
        rest_.erase(0, end + 1);
        return end < longest_;
    }

    socket_type handle_ = no_socket;
    std::uint64_t generation_ = 0;
    std::uint64_t id_ = 0;
    size_t longest_ = max_line;
    std::uint64_t stream_ = ++last_stream;
    std::chrono::milliseconds patience_{};
    clock_type::time_point deadline_;
    /// What came after the last whole line.
    std::string rest_;
};

/// Null when the thread has ended, for example in the destructor of a global.
auto thread_link() -> connection* {
    thread_local auto ended = false;
    struct owner {
        connection link;
        ~owner() { ended = true; }
    };
    thread_local owner mine;
    return ended ? nullptr : &mine.link;
}

/// End the program at once, so that nothing of this turn can reach a save. Tests get an exception.
[[noreturn]] auto fail(const std::string& text) -> void {
    if (test_mode) { throw std::runtime_error(text); }
    DebugLog(DL::Error, DC::Main) << text;
    flush_debug_log();
    if (!is_pool_worker_thread()) { catacurses::endwin(); }
    // The client shows this line and says where the saves are, which depends on how it started the
    // game. An exception could end in a Lua script or a handler that goes on.
    std::cerr << "mcp: the engine is exiting: " << text << std::endl;
    std::_Exit(EXIT_FAILURE);
}

constexpr auto no_server = "this program was started without exp-server";

} // namespace

namespace calculation {

auto configured_server() -> const server& { return initial_server; }

auto can_ask() -> bool { return thread_link() != nullptr; }

auto use_server(server other) -> void {
    current_server = std::move(other);
    gone = false;
    stuck = false;
    ++generation;
}

auto ask(const std::string& name, const json& input) -> std::expected<json, std::string> {
    if (current_server.port == 0) { return std::unexpected(no_server); }
    auto* const link = thread_link();
    if (link == nullptr) { return std::unexpected("this thread has ended"); }
    return link
        ->ask({.name = name, .input = input, .document = {}, .patience = current_server.patience})
        .and_then(&reply_frame::result);
}

auto ask_world(
    const std::string& name, const json& input, const std::optional<std::string_view> document)
    -> std::expected<world_answer, std::string> {
    if (current_server.port == 0) { fail(name + " failed: " + no_server); }
    auto* const link = thread_link();
    if (link == nullptr) { return std::unexpected("this thread has ended"); }
    auto answer = link->ask(
        {.name = name, .input = input, .document = document, .patience = world_patience});
    if (!answer) {
        if (!link->is_open()) { fail(name + " failed: " + answer.error()); }
        return std::unexpected(answer.error());
    }
    if (const auto error = answer->head.find("error"); error != answer->head.end()) {
        const auto message = error->value("message", std::string{});
        if (error->value("code", 0) == stale_code) { fail(name + " failed: " + message); }
        if (error->value("code", 0) == in_use_code) { throw world_in_use(message); }
        return std::unexpected(message);
    }
    return world_answer{
        .result = std::move(answer->head["result"]), .document = std::move(answer->document)};
}

auto demand(
    const std::string& name, const json& input,
    const std::function<auto(const json&)->void>& decode) -> void {
    const auto answer = ask(name, input);
    if (!answer) { fail("The calculation " + name + " failed: " + answer.error()); }
    decode_or_fail(name, *answer, decode);
}

auto decode_or_fail(
    const std::string& name, const json& answer,
    const std::function<auto(const json&)->void>& decode) -> void {
    const auto reason = [&]() -> std::optional<std::string> {
        try {
            decode(answer);
        } catch (const std::exception& error) { return error.what(); }
        return std::nullopt;
    }();
    if (reason) { fail("The calculation " + name + " failed: wrong answer: " + *reason); }
}

auto opening() -> std::uint64_t {
    auto source = std::random_device{};
    return std::uint64_t{source()} << 32 | source();
}

auto report(const std::string& name, const std::string& reason) -> void {
    // Most tests do not need the server. Those that do check for its results.
    if (test_mode && current_server.port == 0) {
        DebugLog(DL::Info, DC::Main) << "No " << name << ": " << reason;
        return;
    }
    const auto text =
        "The calculation " + name + " failed, so its part of the world is missing: " + reason;
    const auto on_worker = is_pool_worker_thread();
    static auto told = std::set<std::string>{};
    const auto first = [&] {
        const auto guard = std::lock_guard(reports_lock);
        const auto added = told.insert(name).second;
        if (added && on_worker) { waiting_reports.push_back(text); }
        return added;
    }();
    if ((first || test_mode) && !on_worker) {
        debugmsg("%s", text);
    } else {
        DebugLog(DL::Error, DC::Main) << text;
    }
}

auto tell_player(const std::string& text) -> void {
    DebugLog(DL::Warn, DC::Main) << text;
    if (is_pool_worker_thread()) {
        const auto guard = std::lock_guard(reports_lock);
        waiting_messages.push_back(text);
    } else {
        show_or_hold({.error = false, .text = text});
    }
}

auto tell_error(const std::string& text) -> void {
    if (is_pool_worker_thread()) {
        debugmsg("%s", text);
    } else {
        show_or_hold({.error = true, .text = text});
    }
}

held_messages::held_messages() { ++message_holds; }

held_messages::~held_messages() {
    if (--message_holds > 0) { return; }
    // Taken first: a message draws the game, which can hold and tell again.
    // A message draws the game and reads input. A destructor cannot pass on what that throws.
    for (const auto& message : std::exchange(held_texts, {})) {
        log_failure([&] { show(message); });
    }
    if (std::exchange(kept_prompt, false)) { log_failure(drain_worker_thread_debugmsgs); }
}

auto keeps_prompt() -> bool {
    if (message_holds == 0) { return false; }
    kept_prompt = true;
    return true;
}

auto watch_messages(std::function<auto(const std::string&)->void> watcher) -> void {
    message_watcher = std::move(watcher);
}

auto show_worker_reports() -> void {
    auto reports = std::vector<std::string>{};
    auto messages = std::vector<std::string>{};
    {
        const auto guard = std::lock_guard(reports_lock);
        reports.swap(waiting_reports);
        messages.swap(waiting_messages);
    }
    for (const auto& text : reports) { debugmsg("%s", text); }
    for (const auto& text : messages) { popup("%s", text); }
}

} // namespace calculation

auto forked_process::use_server(const calculation::server& own) -> void {
    initial_server = own;
    calculation::use_server(own);
}
