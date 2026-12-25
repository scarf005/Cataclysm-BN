#include "mcp/mcp_server.h"

#include "game_client/client_input.h"
#include "game_client/client_memory.h"
#include "input.h"
#include "translations.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <iostream>
#include <limits>
#include <ranges>
#include <stdexcept>
#include <utility>

namespace bn::mcp {
namespace {

namespace rpc = jsonrpc;
using frame_status = rpc::read_status;

auto frame_error(const frame_status status) -> std::string {
    if (status == frame_status::too_large) {
        return "MCP: stdio frame exceeds " + std::to_string(rpc::maximum_frame_bytes)
             + " bytes; closing connection";
    }
    if (status == frame_status::partial_eof) {
        return "MCP: unterminated stdio frame; closing connection";
    }
    return "MCP: failed to read stdio frame; closing connection";
}

/// The methods of MCP. `call_method` answers every other method.
constexpr auto mcp_methods = std::
    array{"initialize", "ping", "tools/list", "resources/list", "resources/read", "tools/call"};

/// Each input schema states what the handler of its tool reads.
constexpr auto tool_list = R"json(
{"name":"bn.observe","description":"Capture the complete current BN client screen, including menus, dialogs, map, sidebar, and messages.",
 "inputSchema":{"type":"object"}},
{"name":"bn.press","description":"Deliver logical keyboard events through the active BN input context and return the resulting screen.",
 "inputSchema":{"type":"object","required":["keys"],"properties":{"keys":{
  "type":"array","minItems":1,"maxItems":256,"description":"Logical keys delivered in order through the active input context.",
  "items":{"type":"object","properties":{
   "input_id":{"type":"integer","minimum":0,"description":"Input boundary from bn.actions; stale commands are rejected."},
   "key":{"type":"string","description":"Key name, character, named key such as ENTER or ESCAPE, TIMEOUT, or IDLE. IDLE is accepted only at a nonblocking input boundary."},
   "action":{"type":"string","description":"Registered action id in the active input context; the host resolves its binding."},
   "modifiers":{"type":"array","items":{"type":"string"}},
   "text":{"type":"string","description":"UTF-8 text input; it may be supplied without key for text-only entry."},
   "mouse":{"type":"object","required":["x","y","button"],"properties":{
    "x":{"type":"integer","minimum":0},"y":{"type":"integer","minimum":0},
    "button":{"type":"string","enum":["left","right","scroll_up","scroll_down","move"]}}}}}}}}},
{"name":"bn.actions","description":"List the active BN input context, polling timeout, registered actions, and exact key bindings.",
 "inputSchema":{"type":"object"}})json";

constexpr auto resource_list =
    R"json({"uri":"bn://screen","name":"screen","description":"The complete current BN client screen.","mimeType":"application/json"})json";

/// Invalid UTF-8 from the game becomes U+FFFD, so a result always serializes.
auto to_wire(const nlohmann::ordered_json& value) -> std::string {
    return value.dump(-1, ' ', false, nlohmann::ordered_json::error_handler_t::replace);
}

/// The composed screen: its rows without the blanks that end them, and the color runs of each
/// row as `[offset, length, fg, bg]`, which cover every cell of the row.
auto observe() -> tool_result {
    const auto screen = game_client::memory::snapshot();
    const auto same = [](const auto& a, const auto& b) {
        return a.foreground == b.foreground && a.background == b.background;
    };
    auto rows = nlohmann::ordered_json::array();
    auto styles = nlohmann::ordered_json::array();
    auto text = std::string{};
    for (auto y = 0; y < screen.height; ++y) {
        auto row = std::string{};
        for (auto x = 0; x < screen.width; ++x) {
            const auto offset = static_cast<std::size_t>(y * screen.width + x);
            const auto& cell = screen.cells[offset];
            row += cell.text;
            if (x > 0 && same(cell, screen.cells[offset - 1])) {
                styles.back()[1] = styles.back()[1].get<int>() + 1;
            } else {
                styles.push_back({offset, 1, cell.foreground, cell.background});
            }
        }
        row.erase(row.find_last_not_of(' ') + 1);
        text += row + '\n';
        rows.push_back(row);
    }
    const auto cursor = nlohmann::ordered_json{
        {"x", screen.cursor.x}, {"y", screen.cursor.y}, {"visible", screen.cursor_visible}};
    return {
        .json = to_wire(
            {{"width", screen.width},
             {"height", screen.height},
             {"cursor", cursor},
             {"rows", rows},
             {"styles", styles}}),
        .text = text};
}

/// The context waiting for input, its registered actions, and the keys bound to each.
auto serialize_actions() -> std::string {
    namespace ranges = std::ranges;
    using namespace std::views;
    const auto active = game_client::active_input_context();
    auto listed = nlohmann::ordered_json::array();
    for (const auto& action : game_client::available_input_actions()) {
        auto bindings = nlohmann::ordered_json::array();
        for (const auto& binding : action.bindings) {
            const auto name = [&](const int key) {
                return inp_mngr.get_keyname(key, binding.type, true);
            };
            bindings.push_back(
                {{"input_method", binding.type == input_event_t::keyboard ? "keyboard" : "other"},
                 {"sequence", binding.sequence | transform(name) | ranges::to<std::vector>()}});
        }
        listed.push_back({{"id", action.id}, {"name", action.name}, {"bindings", bindings}});
    }
    return to_wire(
        {{"input_id", game_client::current_input_id()},
         {"category", active.category},
         {"timeout_ms", active.timeout_ms},
         {"actions", listed}});
}

/// The keys of `bn.press`. Throws `params_error` or a JSON type error for a key outside the schema.
auto read_keys(const nlohmann::json& arguments) -> std::vector<key_event> {
    using rpc::integer;
    using rpc::members;
    using rpc::require;
    members(arguments, {"keys"});
    require(arguments.at("keys").is_array());
    auto result = std::vector<key_event>{};
    for (const auto& event : arguments.at("keys")) {
        members(event, {}, {"input_id", "key", "action", "modifiers", "text", "mouse"});
        auto key = key_event{
            .action = event.value("action", ""),
            .key = event.value("key", ""),
            .modifiers = event.value("modifiers", std::vector<std::string>{}),
            .text = event.value("text", "")};
        if (event.contains("input_id")) {
            // The largest integer a JSON number holds exactly.
            key.input_id = integer(event, "input_id", {.low = 0, .high = 9007199254740991});
        }
        if (event.contains("mouse")) {
            const auto& mouse = event.at("mouse");
            members(mouse, {"x", "y", "button"});
            constexpr auto most = std::int64_t{std::numeric_limits<int>::max()};
            key.mouse_position =
                point(static_cast<int>(integer(mouse, "x", {.low = 0, .high = most})),
                      static_cast<int>(integer(mouse, "y", {.low = 0, .high = most})));
            key.mouse_button = mouse.at("button").get<std::string>();
            require(std::ranges::contains(
                std::array{"left", "right", "scroll_up", "scroll_down", "move"}, key.mouse_button));
        }
        // Exactly one input mode: an action, a key with optional text, text, or a mouse event.
        const auto modes = std::array{
            !key.action.empty(), !key.key.empty() || !key.text.empty(),
            key.mouse_position.has_value()};
        require(std::ranges::count(modes, true) == 1);
        require(key.modifiers.empty() || !key.key.empty());
        result.push_back(std::move(key));
    }
    return result;
}

/// Add the response to `request` to `frame`; `request` is null for an invalid entry. An MCP result
/// the frame has no room left for fails only its request: a tool call is a tool error, any other
/// request -32603.
auto append_fitting(
    rpc::response_frame& frame, const rpc::request* request,
    const std::optional<rpc::response>& response) -> bool {
    if (!response || !request || !std::ranges::contains(mcp_methods, request->method)
        || frame.fits(*response)) {
        return frame.append(response).has_value();
    }
    const auto refused =
        request->method == "tools/call"
            ? tool_response(
                  *request, {.error = "The result exceeds what is left of the 1 MiB stdio frame"})
            : rpc::make_error({.id = request->id, .code = rpc::error_code::internal_error});
    return refused && frame.append(*refused).has_value();
}

} // namespace

auto tool_response(const rpc::request& request, const tool_result& result) -> reply {
    const auto text = [](const std::string& said) {
        return nlohmann::ordered_json{{"type", "text"}, {"text", said}};
    };
    auto content = nlohmann::ordered_json::array(
        {text(result.text.empty() ? result.json : result.text)});
    if (!result.error.empty()) { content.push_back(text(result.error)); }
    const auto response = rpc::make_result(
        request,
        R"({"content":)" + to_wire(content) + R"(,"structuredContent":)" + result.json
            + (result.error.empty() ? "}" : R"(,"isError":true})"));
    if (response || response.error() != rpc::output_error::resource_limit) { return response; }
    return tool_response(request, {.error = "The result exceeds the 1 MiB stdio frame"});
}

server::server(mcp_host host)
    : host_(std::move(host)),
      tools_(tool_list),
      resources_(resource_list) {
    if (!host_.submit || !host_.has_input) {
        throw std::invalid_argument("MCP host must provide the submit and has_input callbacks");
    }
}

server::~server() = default;

auto server::serve_frame(std::istream& in, std::ostream& out, std::ostream& err) -> bool {
    const auto frame = rpc::read_frame(in);
    if (frame.status == frame_status::eof) {
        eof_ = true;
    } else if (frame.status != frame_status::complete) {
        failed_ = true;
        err << frame_error(frame.status) << '\n';
    } else if (!dispatch(frame.bytes, out, err)) {
        failed_ = true;
    }
    return !failed_ && !eof_;
}

auto server::pump_until_input(const pump_options& pump) -> bool {
    if (!on_own_thread("pump_until_input")) { return false; }
    const auto& [in, out, err] = pump;
    if (failed_ || eof_) { return false; }
    if (host_.has_input()) { return true; }
    if (!begin_boundary(out)) {
        failed_ = true;
        eof_ = true;
        return false;
    }
    pump_mode_ = true;
    finish_pending(out, err);
    if (host_.boundary_sent) { host_.boundary_sent(); }
    while (!failed_) {
        if (pending_requests_ && !pending_response_ && !process_requests(out, err)) {
            failed_ = true;
            break;
        }
        // A deferred answer waits for the input of its own request.
        if (!pending_response_ && !between_frames(out)) {
            failed_ = true;
            break;
        }
        if (host_.has_input()) {
            pump_mode_ = false;
            return true;
        }
        if (pending_response_) {
            finish_pending(out, err);
            continue;
        }
        if (!serve_frame(in, out, err)) { break; }
    }
    pump_mode_ = false;
    eof_ = true;
    static_cast<void>(finish(out));
    return false;
}

auto server::poll_input(std::istream& in, std::ostream& out, std::ostream& err) -> bool {
    if (!on_own_thread("poll_input")) { return false; }
    if (failed_ || eof_) { return false; }
    polling_ = true;
    const auto served = serve_frame(in, out, err);
    polling_ = false;
    return served;
}

auto server::begin_boundary(std::ostream& /*out*/) -> bool { return true; }
auto server::between_frames(std::ostream& /*out*/) -> bool { return true; }
auto server::after_response(std::ostream& /*out*/) -> bool { return true; }
auto server::connection_failed() -> void {}
auto server::delivered(input_event event) -> input_event { return event; }
auto server::finish(std::ostream& /*out*/) -> bool { return true; }
auto server::heartbeat(std::ostream& /*out*/) -> void {}
auto server::publish_step(std::ostream& /*out*/) -> bool { return !failed_ && !eof_; }
auto server::publish_activity(std::ostream& /*out*/) -> bool { return !failed_ && !eof_; }
auto server::open_panel(const std::string& /*screen*/) -> void {}
auto server::notify_loading(
    const game_client::loading_progress& /*progress*/, std::ostream& /*out*/) -> void {}

auto server::call_method(const rpc::request& request) -> reply {
    return rpc::make_error({.id = request.id, .code = rpc::error_code::method_not_found});
}

auto server::read_resource(const std::string& uri) -> std::optional<tool_result> {
    return uri == "bn://screen" ? std::optional{observe()} : std::nullopt;
}

auto server::on_own_thread(const std::string_view call) const -> bool {
    if (std::this_thread::get_id() == thread_) { return true; }
    const auto text = "mcp: bug: " + std::string(call) + " was called off the game thread";
    std::cerr << text << std::endl;
#if !defined(__OPTIMIZE__) || defined(CATA_THROW_ON_BUG)
    throw std::logic_error(text);
#else
    return false;
#endif
}

auto server::failed() const -> bool { return failed_; }

auto server::end_reason() const -> std::string {
    if (failed_) { return "an invalid or unwritable protocol frame"; }
    if (eof_) { return "the client closed its end of stdin"; }
    return "input ended without a reason";
}

auto server::reject_pending(std::string error) -> void {
    if (pending_response_) {
        pending_response_->error =
            error.empty() ? "Input was rejected in the active context" : std::move(error);
    }
}

auto server::defer(const rpc::request& request, deferred_response pending) -> reply {
    if (!pump_mode_) { return tool_response(request, pending.answer(pending.error)); }
    pending.id = request.id;
    pending_response_ = std::move(pending);
    return std::nullopt;
}

auto server::finish_pending(std::ostream& out, std::ostream& err) -> void {
    if (!on_own_thread("finish_pending")) { return; }
    if (!pending_response_) { return; }
    const auto pending = *std::exchange(pending_response_, std::nullopt);
    const auto request = rpc::request{.id = pending.id, .method = "tools/call"};
    const auto response = tool_response(request, pending.answer(pending.error));
    if (!response || !deferred_frame_ || !append_fitting(*deferred_frame_, &request, *response)) {
        failed_ = true;
        connection_failed();
        return;
    }
    // Shutdown dispatches no later member: each is refused, so the frame is written with the
    // answered ones.
    while (!pump_mode_ && pending_requests_ && pending_requests_->remaining() > 0) {
        const auto entry = rpc::apply_strict_policy(*pending_requests_->next());
        const auto* unread = std::get_if<rpc::request>(&entry);
        const auto refused = rpc::make_error(
            {.id = unread ? unread->id : rpc::request_id{.json = "null"},
             .code = unread ? rpc::error_code::internal_error : std::get<rpc::error_code>(entry)});
        if (!refused || !deferred_frame_->append(*refused)) {
            failed_ = true;
            return;
        }
    }
    if (pending_requests_ && pending_requests_->remaining() == 0 && !process_requests(out, err)) {
        failed_ = true;
    }
}

auto server::dispatch(const std::string_view line, std::ostream& out, std::ostream& err) -> bool {
    if (line.empty()) { return true; } // Historical blank-line tolerance.
    const auto inspected = rpc::inspect_frame(line);
    if (!inspected || inspected->size() == 0) {
        auto frame = rpc::response_frame{false};
        const auto code =
            !inspected && inspected.error() == rpc::parse_error::invalid_json
                ? rpc::error_code::parse_error
                : rpc::error_code::invalid_request;
        const auto response = rpc::make_error({.id = {.json = "null"}, .code = code});
        const auto bytes =
            response && frame.append(*response)
                ? std::move(frame).finish()
                : std::unexpected(rpc::output_error::invalid_value);
        if (!bytes || !rpc::write_frame(out, *bytes)) {
            connection_failed();
            return false;
        }
        return true;
    }
    // The cursor pins the complete validated input, including across native widget calls.
    // An activity answers the frames it reads at once; a frame that waits for its deferred
    // response keeps its place until the next input boundary.
    auto waiting_requests = std::exchange(pending_requests_, inspected->cursor());
    auto waiting_frame = std::exchange(deferred_frame_, rpc::response_frame{inspected->batch});
    const auto answered = process_requests(out, err);
    if (waiting_frame) {
        pending_requests_ = std::move(waiting_requests);
        deferred_frame_ = std::move(waiting_frame);
    }
    return answered;
}

auto server::process_requests(std::ostream& out, std::ostream& err) -> bool {
    const auto terminal = [&]() {
        connection_failed();
        pending_requests_.reset();
        deferred_frame_.reset();
        err << "MCP: protocol output failed; closing connection\n";
        return false;
    };
    if (!pending_requests_ || !deferred_frame_) { return terminal(); }
    while (const auto envelope = pending_requests_->next()) {
        const auto waiting = pending_response_.has_value();
        const auto entry = rpc::apply_strict_policy(*envelope);
        const auto request = std::get_if<rpc::request>(&entry);
        const auto response =
            request ? mcp_dispatch(*request)
                    : rpc::make_error(
                          {.id = {.json = "null"}, .code = std::get<rpc::error_code>(entry)});
        if (!response || !append_fitting(*deferred_frame_, request, *response)) {
            return terminal();
        }
        // A later batch member is never read inside the native widget the deferred input opens: its
        // cursor and response prefix wait for the next input boundary.
        if (!waiting && pending_response_) { return true; }
    }
    pending_requests_.reset();
    auto frame = std::move(*deferred_frame_);
    deferred_frame_.reset();
    auto bytes = std::move(frame).finish();
    if (!bytes || !rpc::write_frame(out, std::move(*bytes)) || !after_response(out)) {
        return terminal();
    }
    return true;
}

auto server::mcp_dispatch(const rpc::request& request) -> reply {
    const auto fail = [&](const rpc::error_code code) {
        return rpc::make_error({.id = request.id, .code = code});
    };
    const auto& method = request.method;
    // MCP notifications have no effect but completing the handshake.
    if (!request.id.json) {
        if (method == "notifications/initialized") { initialized_ = initialize_requested_; }
        return std::nullopt;
    }
    // An unknown method is unknown before the handshake too.
    if (!std::ranges::contains(mcp_methods, method)) { return call_method(request); }
    auto calling_tool = false;
    try {
        const auto params = nlohmann::json::parse(request.params.value_or("{}"));
        if (method == "initialize") {
            const auto result = nlohmann::ordered_json{
                {"protocolVersion",
                 params.value("protocolVersion", "") == "2025-06-18" ? "2025-06-18" : "2025-11-25"},
                {"capabilities",
                 {{"tools", {{"listChanged", false}}},
                  {"resources", nlohmann::ordered_json::object()}}},
                {"serverInfo", {{"name", "cataclysm-bright-nights"}, {"version", "development"}}},
                {"instructions", instructions_}};
            const auto response = rpc::make_result(request, to_wire(result));
            if (response) { initialize_requested_ = true; }
            return response;
        }
        if (!initialized_ && method != "ping") { return fail(rpc::error_code::not_initialized); }
        if (method == "ping") { return rpc::make_result(request, "{}"); }
        if (method == "tools/list") {
            return rpc::make_result(request, R"({"tools":[)" + tools_ + "]}");
        }
        if (method == "resources/list") {
            return rpc::make_result(request, R"({"resources":[)" + resources_ + "]}");
        }
        if (method == "resources/read") {
            rpc::members(params, {"uri"}, {"_meta"});
            const auto uri = params.at("uri").get<std::string>();
            const auto value = read_resource(uri);
            if (!value) { return fail(rpc::error_code::invalid_params); }
            if (!value->error.empty()) { return fail(rpc::error_code::internal_error); }
            const auto content = nlohmann::
                ordered_json{{"uri", uri}, {"mimeType", "application/json"}, {"text", value->json}};
            const auto response = rpc::make_result(
                request, to_wire({{"contents", nlohmann::ordered_json::array({content})}}));
            // A result too large for one frame fails its request, not the session.
            if (!response && response.error() == rpc::output_error::resource_limit) {
                return fail(rpc::error_code::internal_error);
            }
            return response;
        }
        rpc::members(params, {"name"}, {"arguments", "_meta"});
        const auto name = params.at("name").get<std::string>();
        const auto arguments = params.value("arguments", nlohmann::json::object());
        calling_tool = true;
        return call_tool({request, name, arguments});
    } catch (const rpc::params_error&) {
    } catch (const nlohmann::json::exception&) {}
    // A tool's own failure, such as an argument outside its schema, is a result the agent reads.
    if (calling_tool) {
        return tool_response(
            request, {.error = "The arguments do not match the tool's input schema"});
    }
    return fail(rpc::error_code::invalid_params);
}

auto server::call_tool(const tool_call& call) -> reply {
    const auto& [request, name, arguments] = call;
    if (name == "bn.observe") {
        rpc::members(arguments, {});
        return tool_response(request, observe());
    }
    if (name == "bn.actions") {
        rpc::members(arguments, {});
        return tool_response(request, {.json = serialize_actions()});
    }
    if (name != "bn.press") {
        return rpc::make_error({.id = request.id, .code = rpc::error_code::invalid_params});
    }
    // One input at a time: a rejected key could not tell which waiting call it belongs to.
    if (pending_response_) {
        return tool_response(request, {.error = _("Another command is still running.")});
    }
    // Input answers at the next input boundary, with the screen it leads to.
    const auto screen = [](const std::string& error) {
        auto shown = observe();
        shown.error = error;
        return shown;
    };
    return defer(
        request,
        {.answer = screen,
         .error = host_.submit(read_keys(arguments)) ? "" : "Input batch was rejected"});
}

} // namespace bn::mcp
