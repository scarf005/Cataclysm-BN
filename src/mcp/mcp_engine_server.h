#pragma once

#include "engine_client/engine_client_session.h"
#include "mcp/mcp_server.h"

#include <chrono>
#include <cstddef>
#include <deque>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace bn::mcp {

struct engine_options {
    /// Production uses the process authority; tests may bind an isolated real session.
    engine_client::session* authority = nullptr;
    /// Resize the terrain window to this many map cells, as a native window resize would.
    /// Optional: unset means the client's viewport is ignored.
    std::function<auto(int, int)->void> resize_viewport;
    /// Forget the viewport of an earlier client, for a hello that names none.
    std::function<auto()->void> forget_viewport;
    /// The wall clock that paces activity publication; unset means the steady clock.
    std::function<auto()->std::chrono::steady_clock::time_point> now;
};

/// The MCP server with the engine contract on the same connection: the `bn.` methods of
/// docs/en/dev/reference/engine_client_protocol.md, and the tools `bn.state`, `bn.interaction`
/// and `bn.interact`, which read and command the session of that contract.
class engine_server final: public server {
public:
    explicit engine_server(mcp_host host, engine_options options = {});

    auto reject_pending(std::string error = {}) -> void override;
    auto delivered(input_event event) -> input_event override;
    /// Interrupt what is outstanding and write the notifications that caused.
    auto finish(std::ostream& out) -> bool override;
    /// Tell a client that said hello the engine is alive while an activity keeps it from
    /// reaching an input boundary. The caller decides how often.
    auto heartbeat(std::ostream& out) -> void override;
    /// Publish the state between two steps of an auto-move, which reads no input.
    auto publish_step(std::ostream& out) -> bool override;
    /// Publish what a running activity changed, for a client that negotiated credit delivery
    /// and reads as it goes; any other client sees the activity's result at the next boundary.
    /// Publishing a state costs a capture of the world, so the turns in between wait until the
    /// publications have taken a fifth of the time; the next publication carries their facts.
    auto publish_activity(std::ostream& out) -> bool override;
    /// Write a `bn.loading` notification now, from the game thread, while the game is busy
    /// loading. Only a client that completed `bn.hello` receives it.
    auto notify_loading(const game_client::loading_progress& progress, std::ostream& out)
        -> void override;

    auto open_panel(const std::string& screen) -> void override;

    /// What credit delivery is holding for a client that has no credits left.
    auto held_frames() const -> std::size_t;
    auto held_bytes() const -> std::size_t;

protected:
    auto begin_boundary(std::ostream& out) -> bool override;
    auto between_frames(std::ostream& out) -> bool override;
    auto after_response(std::ostream& out) -> bool override;
    auto connection_failed() -> void override;
    auto call_method(const jsonrpc::request& request) -> reply override;
    auto call_tool(const tool_call& call) -> reply override;
    auto read_resource(const std::string& uri) -> std::optional<tool_result> override;

private:
    engine_options options_;
    engine_client::session& session_;
    engine_client::push_reader push_ = session_.open_push();
    bool hello_ = false;
    /// Events are pushed from `bn.subscribe` until a resync or `bn.hello`.
    bool subscribed_ = false;
    /// Command stages are pushed from `bn.subscribe` until `bn.hello`: no
    /// snapshot carries them, so a resync does not stop them.
    bool commands_ = false;
    /// Complete notification frames waiting to be written after the current response.
    std::vector<std::string> notifications_;
    /// Pushed frames a client with credit delivery has yet to be paid for, oldest first.
    struct held_frame {
        std::string bytes;
        bool credited = true;
        /// A `bn.command` stage, which a resync or a new snapshot does not replace.
        bool command = false;
        /// Newest event sequence the frame carries.
        engine_client::counter through = 0;
    };
    /// Pushed frames the client can still be sent; set once hello asked for credit delivery.
    std::optional<std::size_t> credits_;
    std::deque<held_frame> held_;
    std::size_t held_bytes_ = 0;
    /// The shortest wall time between two publications of a running activity the client asked for.
    std::chrono::steady_clock::duration activity_period_{};
    /// The earliest time a running activity is published again.
    std::chrono::steady_clock::time_point next_activity_publish_{};
    /// When the screen at this boundary goes on without input; none for a screen that waits.
    std::optional<std::chrono::steady_clock::time_point> refresh_at_;
    /// Newest event sequence written to the client since its snapshot.
    engine_client::counter delivered_through_ = 0;
    /// A step of the map the client holds down: while it is held and the map is the screen waiting
    /// for input, each input prompt is given one step of it, as if the native key were pressed once
    /// more.
    struct held_walk {
        std::string screen_id;
        /// The registered action of the step.
        std::string action;
        /// Where the avatar stood when the last step was given; the walk goes on only if that step
        /// changed something, so a wall ends it. Empty until the first step, which a quick tap is
        /// owed even when released.
        std::optional<engine_client::avatar_standing> taken;
        bool released = false;
    };
    std::optional<held_walk> walk_;
    /// Gives the game the next step of the walk and says so; ends the walk when it is over or the
    /// map is not on top.
    auto step_walk() -> bool;

    auto publish_boundary(std::ostream& out, bool settles = true) -> bool;
    /// Turn what the session published into notifications and write them, in order.
    auto flush_push(std::ostream& out) -> bool;
    /// Turn what the session published into notifications written after the current response.
    auto queue_push() -> void;
    /// Write the held frames that cost nothing or that credits pay for, in order.
    auto write_held(std::ostream& out) -> bool;
    /// Drop the held frames a snapshot replaces: all but the command stages.
    auto drop_held_events() -> void;
    auto deliver_input() -> std::expected<void, engine_client::error>;
};

} // namespace bn::mcp
