#pragma once

#include "game_client/client_command.h"
#include "mcp/mcp_jsonrpc.h"

#include <functional>
#include <iosfwd>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

struct input_event;
namespace game_client {
struct loading_progress;
}

namespace bn::mcp {

/// MCP transports the same commands used by other clients.
using key_event = game_client::input_command;

/// What a tool returns: `json` is a JSON object, its structured content; `text` is shown to the
/// agent. Set `error` to say why a tool failed.
struct tool_result {
    std::string json = "{}";
    std::string text = {};
    std::string error = {};
};

struct mcp_host {
    /// Deliver events through the active game input pipeline, then redraw the client.
    std::function<auto(const std::vector<key_event>&)->bool> submit;
    /// Reports whether submit has events waiting at the game input boundary.
    std::function<auto()->bool> has_input;
    /// Waits up to this many milliseconds for a request frame; false when none arrived.
    /// Optional. Set it to answer requests while an activity runs.
    std::function<auto(int)->bool> wait_input;
    /// Called when the client has been sent an input boundary and its requests are waited for.
    /// Optional.
    std::function<auto()->void> boundary_sent;
    /// Saves the game that goes on, once the map reads input; with true, after cancelling the
    /// prompts that are open. False when no save will follow. Optional.
    std::function<auto(bool)->bool> save;
};

using reply = std::expected<std::optional<jsonrpc::response>, jsonrpc::output_error>;
/// The response to a tool call. A result too large for a frame becomes a tool error.
auto tool_response(const jsonrpc::request& request, const tool_result& result) -> reply;

/// A small MCP stdio server that adapts the game client to the standard JSON-RPC protocol.
/// It intentionally knows nothing about game state or widgets: all gameplay remains behind
/// the host callbacks, so menus and dialogs use exactly the same input path as a human client.
/// Subclass it to add tools and methods on the same connection.
class server {
public:
    explicit server(mcp_host host);
    virtual ~server();

    /// The streams of `pump_until_input`.
    struct pump_options {
        std::istream& in;
        std::ostream& out;
        std::ostream& err;
    };
    /// Process protocol messages on the game thread until submit has queued input. Returns
    /// false when input ended or failed.
    auto pump_until_input(const pump_options& pump) -> bool;

    /// Serve one request frame that is already waiting while an activity runs, without
    /// awaiting input or completing the command. False when input ended or failed.
    auto poll_input(std::istream& in, std::ostream& out, std::ostream& err) -> bool;

    /// Answer the deferred tool call with what the input boundary shows now.
    auto finish_pending(std::ostream& out, std::ostream& err) -> void;

    /// Reject the remainder of a batch whose next input is invalid in the current context.
    virtual auto reject_pending(std::string error = {}) -> void;
    /// Call before the game reads `event`, which `submit` queued. Returns the event to give the
    /// game in its place.
    virtual auto delivered(input_event event) -> input_event;

    /// Call at shutdown. Override it to write what is outstanding. Returns false when the
    /// write failed.
    virtual auto finish(std::ostream& out) -> bool;

    /// Call the next four functions while the game awaits no input. Each does nothing here,
    /// because the MCP tools only answer requests. Override them to push state to the client.
    /// Call from time to time while an activity runs.
    virtual auto heartbeat(std::ostream& out) -> void;
    /// Call after each step of an auto-move.
    virtual auto publish_step(std::ostream& out) -> bool;
    /// Call after each turn of an activity.
    virtual auto publish_activity(std::ostream& out) -> bool;
    /// Call with the `progress` of a load.
    virtual auto notify_loading(const game_client::loading_progress& progress, std::ostream& out)
        -> void;

    virtual auto open_panel(const std::string& screen) -> void;

    /// True when input ended because of an invalid or unreadable stdio frame.
    auto failed() const -> bool;
    /// Why input ended, for the line the engine writes before it exits.
    auto end_reason() const -> std::string;

    /// Whether the caller is the thread that made the server, the only one that may write to the
    /// client or touch what waits to be written: nothing locks them. Another one is named on
    /// stderr with its `call`; a build without optimization also throws.
    auto on_own_thread(std::string_view call) const -> bool;

protected:
    /// A `tools/call` request: the tool's `name` and its `arguments`.
    struct tool_call {
        const jsonrpc::request& request;
        const std::string& name;
        const nlohmann::json& arguments;
    };
    /// A tool call that waits for the next input boundary. `answer` returns its result from
    /// `error`, which is empty unless the game rejected the input.
    struct deferred_response {
        jsonrpc::request_id id;
        std::function<auto(const std::string&)->tool_result> answer;
        std::string error = {};
    };

    /// Override the next three to write to `out`. Return false to end the connection.
    /// Called when the game starts to await input, before any request of that input boundary.
    virtual auto begin_boundary(std::ostream& out) -> bool;
    /// Called before each read of a frame while no deferred answer waits. Input may be
    /// submitted here.
    virtual auto between_frames(std::ostream& out) -> bool;
    /// Called after each response frame.
    virtual auto after_response(std::ostream& out) -> bool;
    /// Override to clean up when the connection cannot be read or written any more.
    virtual auto connection_failed() -> void;
    /// Override to answer a request whose method is not an MCP method.
    virtual auto call_method(const jsonrpc::request& request) -> reply;
    /// Override to add tools. Throw `jsonrpc::params_error` for an argument outside the schema
    /// of the tool.
    virtual auto call_tool(const tool_call& call) -> reply;
    /// Override to add resources. Returns the resource `uri`, or nothing when there is none.
    virtual auto read_resource(const std::string& uri) -> std::optional<tool_result>;

    /// Answer `request` with `pending.answer` at the next input boundary, or at once when the
    /// game awaits no input.
    auto defer(const jsonrpc::request& request, deferred_response pending) -> reply;

    mcp_host host_;
    /// The entries of `tools/list` and `resources/list`, and the text of `initialize`.
    std::string tools_;
    std::string resources_;
    std::string instructions_ = "Read the screen with bn.observe and play with bn.press.";
    std::optional<deferred_response> pending_response_;
    /// True while `pump_until_input` serves requests: input is awaited.
    bool pump_mode_ = false;
    /// True while `poll_input` serves a request: an activity runs.
    bool polling_ = false;
    bool eof_ = false;
    bool failed_ = false;

private:
    std::thread::id thread_ = std::this_thread::get_id();
    bool initialize_requested_ = false;
    bool initialized_ = false;
    std::optional<jsonrpc::response_frame> deferred_frame_;
    std::optional<jsonrpc::envelope_cursor> pending_requests_;

    auto mcp_dispatch(const jsonrpc::request& request) -> reply;
    auto process_requests(std::ostream& out, std::ostream& err) -> bool;
    /// Read one frame and answer it. Returns false when input ended or failed.
    auto serve_frame(std::istream& in, std::ostream& out, std::ostream& err) -> bool;
    auto dispatch(std::string_view line, std::ostream& out, std::ostream& err) -> bool;
};

/// Makes the server that the game serves on stdio.
auto make_server(mcp_host host) -> std::unique_ptr<server>;

} // namespace bn::mcp
