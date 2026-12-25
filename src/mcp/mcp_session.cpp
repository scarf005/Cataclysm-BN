#include "mcp/mcp_session.h"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <deque>
#include <iostream>
#include <memory>
#include <optional>
#include <ranges>
#include <stdexcept>
#include <streambuf>
#include <string>
#include <utility>

#if defined(_WIN32)
#    include "platform_win.h"

#    include <io.h>
#else
#    include <unistd.h>
#endif

#include "cata_utility.h"
#include "catacharset.h"
#include "engine_client/engine_client_contract.h"
#include "engine_client/game_session.h"
#include "engine_client/protocol_engine.h"
#include "game.h"
#include "game/save_progress.h"
#include "game_client/client_command.h"
#include "game_client/client_input.h"
#include "game_client/client_memory.h"
#include "game_client/client_snapshot.h"
#include "game_client/loading_ui_client.h"
#include "input.h"
#include "json.h"
#include "map/unread_land.h"
#include "mcp/mcp_server.h"
#include "mcp/mcp_stdio.h"
#include "messages.h"
#include "output.h"
#include "replay/replay.h"
#include "runtime_handlers.h"

namespace bn::mcp {
namespace {

constexpr auto max_pending_events = std::size_t{256};

struct session_state {
    std::deque<key_event> events;
    std::unique_ptr<server> transport;
    std::unique_ptr<std::streambuf> output_buffer;
    std::unique_ptr<std::ostream> output;
#if !defined(_WIN32)
    /// Serves stdio; Windows serves it through `transport` and `output`.
    std::unique_ptr<stdio_hub> hub;
#endif
    /// The save a client asked for that has not happened yet.
    std::optional<parting_save> asked_save;
    /// It cancels the prompts that are open.
    bool save_closes_prompts = false;
    bool started = false;
    bool stop = false;
};

auto state() -> session_state& {
    static auto result = session_state{};
    return result;
}

auto close_fd(const int fd) -> void {
#if defined(_WIN32)
    _close(fd);
#else
    close(fd);
#endif
}

auto duplicate_stdout() -> int {
#if defined(_WIN32)
    return _dup(_fileno(stdout));
#else
    return dup(fileno(stdout));
#endif
}

auto redirect_stdout_to_stderr() -> bool {
#if defined(_WIN32)
    return _dup2(_fileno(stderr), _fileno(stdout)) == 0;
#else
    return dup2(fileno(stderr), fileno(stdout)) >= 0;
#endif
}

/// A save was asked for and can be worked on at this input read.
auto save_due() -> bool {
    const auto& session = state();
    return session.asked_save && (session.save_closes_prompts || engine_client::map_reads_input());
}

/// Whether the game thread has something to do before it waits for the client again.
auto has_input() -> bool { return !state().events.empty() || save_due(); }

auto submit_events(const std::vector<key_event>& requests) -> bool {
    if (requests.empty() || requests.size() > max_pending_events
        || state().events.size() + requests.size() > max_pending_events) {
        return false;
    }
    for (const auto& request : requests) { state().events.push_back(request); }
    return true;
}

constexpr auto heartbeat_interval = std::chrono::seconds(2);

#if defined(_WIN32)
/// Whether a request frame can be read, waiting up to `wait_ms` for one.
auto stdin_ready(const int wait_ms = 0) -> bool {
    // Only a pipe (or a redirected file) can be tested; a console would need its own event queue.
    const auto ready = []() {
        const auto handle = GetStdHandle(STD_INPUT_HANDLE);
        const auto type = GetFileType(handle);
        if (std::cin.rdbuf()->in_avail() > 0 || type == FILE_TYPE_DISK) { return true; }
        if (type != FILE_TYPE_PIPE) { return false; }
        auto available = DWORD{0};
        // A closed pipe fails the peek; report it ready so the read observes the end of input.
        return !PeekNamedPipe(handle, nullptr, 0, nullptr, &available, nullptr) || available > 0;
    };
    const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(wait_ms);
    while (!ready() && std::chrono::steady_clock::now() < until) { Sleep(5); }
    return ready();
}
#endif

#if !defined(_WIN32)
/// Says which signal ended the engine, then dies of it like any other process.
extern "C" auto name_the_signal(const int sig) -> void {
    const auto text =
        sig == SIGTERM
            ? "mcp: the engine is exiting: received SIGTERM\n"
            : "mcp: the engine is exiting: received SIGINT\n";
    static_cast<void>(write(STDERR_FILENO, text, strlen(text)));
    std::signal(sig, SIG_DFL);
    std::raise(sig);
}
#endif

/// The connection that commands the game: stdio.
auto controller() -> std::optional<controller_endpoint> {
    auto& session = state();
#if defined(_WIN32)
    if (session.transport && session.output) {
        return controller_endpoint{*session.transport, std::cin, *session.output};
    }
    return std::nullopt;
#else
    return session.hub ? session.hub->controller() : std::nullopt;
#endif
}

/// Leaves the process with the reason on stderr, which the client shows on its error screen.
[[noreturn]] auto leave(const std::string& why) -> void {
    auto& session = state();
    const auto leader = controller();
    const auto protocol = leader ? &leader->protocol : nullptr;
    std::cerr << "mcp: the engine is exiting: "
              << (session.stop ? "a stop was requested"
                  : protocol   ? protocol->end_reason()
                               : why)
              << std::endl;
    exit_handler(protocol && protocol->failed() ? 1 : 0);
}

auto controller_ready() -> bool {
#if defined(_WIN32)
    return stdin_ready();
#else
    return state().hub->controller_ready();
#endif
}

/// Saves the game being played, as the native save and quit does when the client is `leaving` and
/// as the quicksave does otherwise. True when it was saved.
auto save_game(const bool leaving) -> bool {
    // A failed save shows a popup, whose input wait can end here again through a lost controller.
    static auto saving = false;
    if (saving || !game_session::running() || g->uquit != QUIT_NO) { return false; }
    const auto restore = restore_on_out_of_scope(saving);
    saving = true;
    const auto input_id = game_client::current_input_id();
    const auto done = g->save(leaving);
    // A popup of the save read input within the read that waits here. That is a new one from now
    // on.
    if (game_client::current_input_id() != input_id) { game_client::begin_input_boundary(); }
    std::cerr << (done ? "mcp: the game was saved" : "mcp: the game could not be saved")
              << std::endl;
    return done;
}

auto fell_behind() -> bool {
#if defined(_WIN32)
    return false;
#else
    return state().hub && state().hub->controller_fell_behind();
#endif
}

/// Whether a client that is gone gets its game saved before the engine ends: it was dropped for
/// falling behind, or asked for a save it did not live to see.
auto parting_owes_save() -> bool { return fell_behind() || state().asked_save.has_value(); }

/// The controller is gone and the game ends with it. One that is owed a save gets it first: returns
/// the input that cancels an open prompt as long as there is one, and does not return otherwise.
auto lose_controller(const std::string& why) -> input_event {
    static auto parting = parting_save{[] {
        if (fell_behind()) {
            std::cerr << "mcp: the client left more output unread than the engine keeps"
                      << std::endl;
        }
        save_game(true);
    }};
    if (parting_owes_save() && game_session::running()) {
        state().events.clear();
        if (parting.cancels_prompt()) { return input_event(KEY_ESCAPE, input_event_t::keyboard); }
    }
    leave(why);
}

/// Answers the requests that already wait while an activity runs, which reaches no input boundary.
/// Returns an input only for a lost controller.
auto serve_waiting_requests() -> std::optional<input_event> {
    // A recording that plays back has no client to answer, and its stdin is not one.
    if (replay::is_playing()) { return std::nullopt; }
    auto& session = state();
    // The heartbeat tells the client the activity is alive.
    static auto last_beat = std::chrono::steady_clock::time_point{};
    const auto now = std::chrono::steady_clock::now();
    if (now - last_beat >= heartbeat_interval) {
        last_beat = now;
        if (const auto leader = controller()) { leader->protocol.heartbeat(leader->out); }
    }
#if !defined(_WIN32)
    if (session.hub) { session.hub->service(0); }
#endif
    while (session.events.empty() && controller() && controller_ready()) {
        const auto leader = controller();
        if (leader->protocol.poll_input(leader->in, leader->out, std::cerr)) { continue; }
        // Some other wait that polls, which a cancel would not close; a client whose game is saved
        // first is let go at a read the map's category takes.
        if (parting_owes_save() && !engine_client::map_reads_input()) { break; }
        return lose_controller("input ended while an activity was running");
    }
    return std::nullopt;
}

auto provide_input(const int timeout_ms) -> input_event {
    auto& session = state();
    while (!session.stop) {
        const auto leader = controller();
        // A poll that is not the map's is some other wait, which a cancel would not close.
        if (save_due() && (timeout_ms != 0 || engine_client::map_reads_input())) {
            if (const auto cancel = serve_save()) { return *cancel; }
            continue;
        }
        if (!session.events.empty()) {
            const auto request = std::move(session.events.front());
            session.events.pop_front();
            const auto event =
                game_client::resolve_input_command(request, game_client::memory::screen_size());
            if (event) { return leader ? leader->protocol.delivered(*event) : *event; }
            session.events.clear();
            if (leader) { leader->protocol.reject_pending(event.error()); }
        }
        // A zero-timeout poll is a running activity checking for interruption, not input being
        // awaited: the command stays open and the activity continues to its end. Requests that
        // are already waiting are served, so the client can interrupt it.
        if (timeout_ms == 0) {
            if (const auto cancel = serve_waiting_requests()) { return *cancel; }
            if (!session.events.empty()) { continue; }
            auto polled = input_event{};
            polled.type = input_event_t::timeout;
            return polled;
        }
        if (!leader) { break; }
        if (!leader->protocol.pump_until_input(
                {.in = leader->in, .out = leader->out, .err = std::cerr})) {
            return lose_controller("input ended");
        }
    }
    leave("no transport");
}

auto report_loading(const game_client::loading_progress& progress) -> void {
    auto& session = state();
    if (const auto leader = controller()) {
#if !defined(_WIN32)
        session.hub->service(0);
#endif
        leader->protocol.notify_loading(progress, leader->out);
    }
}

} // namespace

auto parting_save::cancels_prompt() -> bool {
    constexpr auto maximum_cancels = 32;
    const auto at_map = engine_client::map_reads_input();
    const auto cancels = !at_map && cancels_++ < maximum_cancels;
    if (gone_) { game_client::set_client_gone(cancels); }
    if (cancels) { return true; }
    if (at_map) {
        save_();
        return false;
    }
    std::cerr << "mcp: a prompt stayed open, so the game was not saved; the last save stays"
              << std::endl;
    return false;
}

auto open_panel(const std::string& screen) -> void {
    if (const auto leader = controller()) { leader->protocol.open_panel(screen); }
}

auto ask_save(const bool close_prompts) -> bool {
    auto& session = state();
    if (!game_session::running() || g->uquit != QUIT_NO) { return false; }
    // What an open prompt changes counts only once it is over.
    if (!save_progress::unsaved() && engine_client::map_reads_input()) { return false; }
    if (unread_land::stands_on()) {
        // The client is told "saves: false", and the player why.
        add_msg(m_bad, unread_land::why_no_save());
        return false;
    }
    session.save_closes_prompts = close_prompts;
    session.asked_save.emplace([] { save_game(false); }, false);
    return true;
}

auto serve_save() -> std::optional<input_event> {
    auto& session = state();
    if (!session.asked_save) { return std::nullopt; }
    // Taken out first: a failed save opens a popup, which reads input through here.
    auto asked = std::exchange(session.asked_save, std::nullopt);
    if (!game_session::running()) { return std::nullopt; }
    if (!asked->cancels_prompt()) {
        // A talk ends only with an answer. The save waits for that.
        if (!engine_client::map_reads_input()) {
            session.asked_save = std::move(asked);
            session.save_closes_prompts = false;
        }
        return std::nullopt;
    }
    session.asked_save = std::move(asked);
    session.events.clear();
    return input_event(KEY_ESCAPE, input_event_t::keyboard);
}

auto start_session() -> void {
    auto& session = state();
    // Only the headless protocol engine talks to a client over stdio.
    if (session.started || !protocol_engine()) { return; }
#if !defined(_WIN32)
    // A consumer that closes the pipe must surface as a write error, not terminate the game.
    std::signal(SIGPIPE, SIG_IGN);
    // SDL would turn SIGTERM and SIGINT into a quit event that ends the engine as if its client had
    // closed stdin; ours name the signal, from the first moment, even while the game loads.
    setenv("SDL_NO_SIGNAL_HANDLERS", "1", 1);
    std::signal(SIGTERM, name_the_signal);
    std::signal(SIGINT, name_the_signal);
#endif
    const auto protocol_fd = duplicate_stdout();
    if (protocol_fd < 0 || !redirect_stdout_to_stderr()) {
        if (protocol_fd >= 0) { close_fd(protocol_fd); }
        throw std::runtime_error("Unable to isolate MCP stdio");
    }
    auto host = mcp_host{
        .submit = submit_events,
        .has_input = has_input,
        .wait_input =
            [](const int wait_ms) {
#if defined(_WIN32)
                return stdin_ready(wait_ms);
#else
                return state().hub->wait_controller_ready(wait_ms);
#endif
            },
        .boundary_sent = game_client::memory::draw_owed,
        .save = ask_save,
    };
#if defined(_WIN32)
    session.output_buffer = make_fd_output(protocol_fd);
    session.output = std::make_unique<std::ostream>(session.output_buffer.get());
    session.transport = make_server(std::move(host));
#else
    session.hub =
        std::make_unique<stdio_hub>(STDIN_FILENO, protocol_fd, make_server(std::move(host)));
#endif
    session.started = true;
    game_client::memory::set_input_provider(provide_input);
    game_client::set_loading_observer(report_loading);
}

auto publish_step() -> void {
    if (const auto leader = controller()) {
        static_cast<void>(leader->protocol.publish_step(leader->out));
    }
}

auto publish_activity() -> void {
    if (!state().started) { return; }
    // The native game reads keys only ten times a second during an activity; a client's requests
    // are answered after every step of it.
    serve_waiting_requests();
    if (const auto leader = controller()) {
        static_cast<void>(leader->protocol.publish_activity(leader->out));
    }
}

auto finish_session() -> void {
    auto& session = state();
    if (!session.started) { return; }
    // A deferred tool result is answered before the frame that holds it is finished.
    if (const auto leader = controller()) {
        leader->protocol.finish_pending(leader->out, std::cerr);
    }
#if defined(_WIN32)
    if (const auto leader = controller()) {
        static_cast<void>(leader->protocol.finish(leader->out));
        leader->out.flush();
    }
#else
    // The hub finishes its controller's protocol and drains what that writes.
    if (session.hub) { session.hub->finish(); }
#endif
    session.stop = true;
    game_client::memory::set_input_provider({});
    game_client::set_loading_observer(nullptr);
    session.output.reset();
    session.output_buffer.reset();
    session.transport.reset();
#if !defined(_WIN32)
    session.hub.reset();
#endif
    session.events.clear();
    session.started = false;
}

} // namespace bn::mcp
