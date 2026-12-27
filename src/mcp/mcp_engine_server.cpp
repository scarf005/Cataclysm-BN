#include "mcp/mcp_engine_server.h"

#include "avatar.h"
#include "engine_client/autosave.h"
#include "engine_client/engine_client_component.h"
#include "engine_client/engine_client_panels.h"
#include "engine_client/engine_client_wire.h"
#include "engine_client/engine_client_world.h"
#include "engine_client/profile_options.h"
#include "engine_client/squad_followers.h"
#include "engine_client/tile_description.h"
#include "engine_client/world_profile.h"
#include "game.h"
#include "game/map_constants.h"
#include "game/save_progress.h"
#include "game_client/client_input.h"
#include "game_client/client_memory.h"
#include "game_client/loading_ui_client.h"
#include "game_ui.h"
#include "input.h"
#include "map/map.h"
#include "npc.h"
#include "npc/squad_deploy.h"
#include "npctalk.h"
#include "overmap/exploration.h"
#include "overmap/overmap_notes.h"
#include "overmap/overmap_ui.h"
#include "replay/replay.h"
#include "translations.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <limits>
#include <ranges>
#include <utility>

namespace bn::mcp {
namespace {

namespace rpc = jsonrpc;

constexpr auto engine_tools = R"json(,
{"name":"bn.state","description":"Capture the world state the engine publishes to its clients: what the avatar sees and knows. The header counts the parts that hold the map cells; part reads one of them.",
 "inputSchema":{"type":"object","properties":{"part":{"type":"integer","minimum":0}}}},
{"name":"bn.interaction","description":"Describe the top screen at the current input boundary: its components and the affordances bn.interact invokes.",
 "inputSchema":{"type":"object"}},
{"name":"bn.interact","description":"Invoke one affordance of the top screen, as bn.command.submit does, and return the next top screen.",
 "inputSchema":{"type":"object","required":["affordance_id"],"properties":{
  "affordance_id":{"type":"string"},
  "args":{"type":"object","description":"The arguments the affordance states: row, count, text, pos, or pane."}}}})json";

constexpr auto engine_resources = R"json(,
{"uri":"bn://state","name":"state","description":"The header of the world state the engine publishes to its clients.","mimeType":"application/json"})json";

using outcome = std::expected<tool_result, engine_client::error>;

/// Whether `value` is an object with no other members than `known`.
auto only_members(const nlohmann::json& value, const std::initializer_list<std::string_view> known)
    -> bool {
    if (!value.is_object()) { return false; }
    for (const auto& member : value.items()) {
        if (!std::ranges::contains(known, std::string_view{member.key()})) { return false; }
    }
    return true;
}

struct int_range {
    int low;
    int high;
};

auto integer_in(const nlohmann::json& object, const char* name, const int_range range) -> bool {
    const auto member = object.find(name);
    if (member == object.end() || !member->is_number_integer()) { return false; }
    if (member->is_number_unsigned() && !std::in_range<int>(member->get<std::uint64_t>())) {
        return false;
    }
    const auto value = member->get<std::int64_t>();
    return value >= range.low && value <= range.high;
}

/// The `change` of a note request, in one of the three forms of `notes.change`.
auto is_note_change(const nlohmann::json& change) -> bool {
    if (change == "delete") { return true; }
    if (!change.is_object() || change.size() != 1) { return false; }
    if (const auto set = change.find("set"); set != change.end()) {
        return set->is_string() && !set->get_ref<const std::string&>().empty();
    }
    const auto danger = change.find("danger");
    return danger != change.end() && only_members(*danger, {"on", "radius"})
        && danger->contains("on") && danger->at("on").is_boolean()
        && integer_in(*danger, "radius", {.low = 0, .high = std::numeric_limits<int>::max()});
}

/// Both map edits address an absolute overmap square in the current session.
auto overmap_square(const nlohmann::json& frame) -> std::optional<tripoint_abs_omt> {
    if (!frame.contains("epoch") || !frame.at("epoch").is_string() || !frame.contains("at")) {
        return std::nullopt;
    }
    constexpr auto across = int_range{.low = -(1 << 24), .high = 1 << 24};
    const auto& at = frame.at("at");
    if (!only_members(at, {"dim", "x", "y", "z"}) || !at.contains("dim")
        || !at.at("dim").is_string() || !integer_in(at, "x", across) || !integer_in(at, "y", across)
        || !integer_in(at, "z", {.low = -OVERMAP_DEPTH, .high = OVERMAP_HEIGHT})) {
        return std::nullopt;
    }
    return tripoint_abs_omt(at.at("x").get<int>(), at.at("y").get<int>(), at.at("z").get<int>());
}

/// What a tool shows: `value`, or the text of the error that kept the engine from reading it.
/// Pass `error` when the tool failed and `value` is the screen it left.
auto shown(const outcome& value, const std::string& error = {}) -> tool_result {
    if (!value) { return {.error = engine_client::error_text(value.error())}; }
    auto result = *value;
    result.error = error;
    return result;
}

/// The top screen of the published boundary, as the `stack` of the contract holds it.
auto top_screen_of(const engine_client::session& authority) -> outcome {
    const auto state = authority.boundary();
    if (!state) { return std::unexpected(state.error()); }
    const auto boundary = nlohmann::ordered_json::parse(engine_client::serialize_boundary(*state));
    return tool_result{.json = engine_client::to_wire(boundary.at("stack").back())};
}

/// The published world state: its header, or with `part` the part of that index.
auto world_of(const engine_client::session& authority, const std::optional<std::int64_t> part)
    -> outcome {
    const auto current = authority.current();
    if (!current) { return std::unexpected(current.error()); }
    const auto wire = engine_client::serialize_snapshot(*current);
    if (!wire) { return std::unexpected(wire.error()); }
    if (!part) { return tool_result{.json = wire->header}; }
    if (*part >= static_cast<std::int64_t>(wire->parts.size())) {
        return std::unexpected(engine_client::error::invalid_arguments);
    }
    return tool_result{.json = wire->parts[*part]};
}

using squad_json = nlohmann::ordered_json;

struct squad_integer_range {
    int min = 0;
    int max = 4;
};

auto squad_integer(const squad_json& value, const squad_integer_range range = {})
    -> std::optional<int> {
    if (!value.is_number_integer()
        || (value.is_number_unsigned()
            && value.get<std::uint64_t>() > static_cast<std::uint64_t>(range.max))) {
        return std::nullopt;
    }
    const auto number = value.get<std::int64_t>();
    if (number < range.min || number > range.max) { return std::nullopt; }
    return static_cast<int>(number);
}

/// The part of a member's status that a deployment decides.
struct deployment_view {
    squad_json deployment;
    squad_json task;
    squad_json reason;
};

auto view_of(const squad_deploy::deployment& order) -> deployment_view {
    using squad_deploy::progress;
    const auto at = engine_client::squad_position(order.target);
    const auto target = squad_json{{"x", at.x}, {"y", at.y}, {"z", at.z}, {"dim", at.dim}};
    const auto holding = order.state == progress::holding;
    const auto blocked = order.state == progress::blocked;
    return {
        .deployment =
            {{"target", target},
             {"state",
              holding   ? "holding"
              : blocked ? "blocked"
                        : "moving"},
             {"detail", order.detail}},
        .task = {{"kind", "deploy"}, {"target", target}},
        .reason =
            blocked
                ? squad_json{{"kind", "order_blocked"}, {"label", "Deploy"}, {"detail", order.detail}}
                : squad_json{{"kind", "order"},
                             {"label", holding ? "Hold" : "Deploy"},
                             {"queued", 1}},
    };
}

auto squad_status(const bool ready) -> std::string {
    auto members = squad_json::array();
    if (ready && g) {
        for (const auto* member : engine_client::squad_followers()) {
            const auto id = member->getID().get_value();
            const auto at = engine_client::squad_position(
                map_local_to_abs(g->m, member->bub_pos()));
            const auto guarding = member->is_guarding();
            auto reason = squad_json{{"kind", "idle"}, {"first", nullptr}};
            if ((guarding && member->guard_pos != tripoint_abs_ms::min()
                 && member->guard_pos != member->abs_pos())
                || member->fetching_item || member->goto_to_this_pos) {
                reason =
                    {{"kind", "order"},
                     {"label", engine_client::squad_route_label(*member)},
                     {"queued", 1}};
            } else if (guarding || member->is_following()) {
                reason =
                    {{"kind", "task"},
                     {"id", id},
                     {"work", guarding ? "guard" : "follow"},
                     {"priority", 2}};
            }
            auto task = squad_json(nullptr);
            auto deployment = std::optional<squad_json>{};
            if (const auto order = squad_deploy::current(*member)) {
                auto view = view_of(*order);
                deployment.emplace(std::move(view.deployment));
                task = std::move(view.task);
                reason = std::move(view.reason);
            }
            members.push_back({
                {"npc_id", id},
                {"actor", member->name},
                {"at", {{"x", at.x}, {"y", at.y}, {"z", at.z}, {"dim", at.dim}}},
                {"priorities",
                 {
                     {"follow", member->rules.has_flag(ally_rule::follow_distance_2) ? 4 : 2},
                     {"guard", guarding ? 2 : 0},
                     {"haul", member->rules.has_flag(ally_rule::allow_pick_up) ? 2 : 0},
                     {"build", 0},
                     {"combat", std::min(4, static_cast<int>(member->rules.engagement))},
                     {"rest", member->rules.has_flag(ally_rule::allow_sleep) ? 2 : 0},
                 }},
                {"current_task", std::move(task)},
                {"reason", std::move(reason)},
            });
            const auto why = squad_deploy::unavailable(*member);
            if (deployment) {
                members.back()["deployment"] = std::move(*deployment);
                members.back()["can_hold"] = !why;
            } else if (why) {
                members.back()["draft_blocked"] = *why;
            }
        }
    }
    return engine_client::to_wire(squad_json{{"members", std::move(members)}});
}

struct squad_destination {
    std::string kind;
    tripoint_abs_ms at;
};

auto squad_order(const std::string_view params) -> bool {
    const auto args = squad_json::parse(params, nullptr, false);
    if (!args.is_object() || !args.contains("npc_id")) { return false; }
    const auto id =
        squad_integer(args["npc_id"], {.min = 1, .max = std::numeric_limits<int>::max()});
    if (!id) { return false; }
    const auto followers = engine_client::squad_followers();
    const auto found = std::ranges::find_if(followers, [&](const auto* member) {
        return member->getID().get_value() == *id;
    });
    if (found == followers.end()) { return false; }
    auto& member = **found;
    const auto priorities = args.value("priorities", squad_json::object());
    const auto orders = args.value("orders", squad_json::array());
    if (!priorities.is_object() || !orders.is_array()) { return false; }
    for (const auto& [key, level] : priorities.items()) {
        if (!squad_integer(level)
            || (key != "follow" && key != "guard" && key != "haul" && key != "build"
                && key != "combat" && key != "rest")) {
            return false;
        }
    }
    auto destination = std::optional<squad_destination>{};
    for (const auto& order : orders) {
        if (!order.is_object() || order.size() != 1) { return false; }
        const auto& kind = order.begin().key();
        const auto& pos = order.begin().value();
        if ((kind != "guard_at" && kind != "move_to" && kind != "pickup_at") || !pos.is_object()
            || !pos.contains("dim") || pos["dim"] != squad_json(g->m.get_bound_dimension().str())) {
            return false;
        }
        const auto coord = [&](const char* key) {
            return squad_integer(
                pos.value(key, squad_json{}),
                {.min = std::numeric_limits<int>::min(), .max = std::numeric_limits<int>::max()});
        };
        const auto x = coord("x");
        const auto y = coord("y");
        const auto z = coord("z");
        if (!x || !y || !z) { return false; }
        const auto at = tripoint_abs_ms(*x, *y, *z);
        if (!g->m.inbounds(at)) { return false; }
        destination = {.kind = kind, .at = at};
    }

    // Two orders cannot both decide where the member stands. The player releases them first.
    if (squad_deploy::current(member)
        && (destination || (priorities.contains("guard") && priorities["guard"].get<int>() > 0))) {
        return false;
    }

    // Refuse an unreachable post before changing priorities or losing the previous order.
    auto route = std::vector<tripoint_bub_ms>{};
    if (destination && destination->kind != "pickup_at" && destination->at != member.abs_pos()) {
        route = g->m.route(
            member.bub_pos(), abs_to_map_local(g->m, destination->at),
            member.get_legacy_pathfinding_settings(false), member.get_legacy_path_avoid());
        if (route.empty()) { return false; }
    }

    const auto set_flag = [&](const ally_rule flag, const bool enabled) {
        if (enabled) {
            member.rules.set_flag(flag);
        } else {
            member.rules.clear_flag(flag);
        }
    };
    if (priorities.contains("haul")) {
        set_flag(ally_rule::allow_pick_up, priorities["haul"].get<int>() > 0);
    }
    if (priorities.contains("rest")) {
        set_flag(ally_rule::allow_sleep, priorities["rest"].get<int>() > 0);
    }
    if (priorities.contains("follow")) {
        set_flag(ally_rule::follow_distance_2, priorities["follow"].get<int>() >= 3);
    }
    if (priorities.contains("combat")) {
        const auto level = priorities["combat"].get<int>();
        if (level != std::min(4, static_cast<int>(member.rules.engagement))) {
            member.rules.engagement = static_cast<combat_engagement>(level);
        }
    }
    if (!destination && priorities.contains("guard")) {
        const auto guard = priorities["guard"].get<int>() > 0;
        if (guard && !member.is_guarding()) {
            member.goto_to_this_pos.reset();
            member.path.clear();
            talk_function::assign_guard(member);
        }
        if (!guard && member.is_guarding()) {
            talk_function::stop_guard(member);
            member.path.clear();
        }
    }
    // Native followers hold one destination. The last explicit destination replaces the earlier
    // ones.
    if (destination) {
        const auto local = abs_to_map_local(g->m, destination->at);
        member.goto_to_this_pos.reset();
        member.fetching_item = destination->kind == "pickup_at";
        if (destination->kind == "guard_at") {
            if (!member.is_guarding()) { talk_function::assign_guard(member); }
            member.set_mission(NPC_MISSION_GUARD_ALLY);
            member.guard_pos = destination->at;
        } else {
            if (member.is_guarding()) { talk_function::stop_guard(member); }
            member.guard_pos = tripoint_abs_ms::min();
            if (member.fetching_item) {
                member.rules.set_flag(ally_rule::allow_pick_up);
                member.wanted_item_pos = local;
                member.path.clear();
                member.update_path(local);
                return true;
            }
            // Use the same one-shot destination as the spoken movement command.
            if (!member.is_walking_with()) { member.set_attitude(NPCATT_FOLLOW); }
            if (member.abs_pos() != destination->at) { member.goto_to_this_pos = destination->at; }
        }
        member.path = std::move(route);
    }
    return true;
}

/// The parameters of `exp.squad.deploy`.
enum class squad_action { draft, hold, deploy, release };

struct deploy_request {
    squad_action action;
    std::string epoch;
    std::string revision;
    std::vector<int> npc_ids = {};
    /// Where to go. A release has none.
    std::optional<tripoint_abs_ms> target = {};
    std::string dimension = {};
};

auto decode_deploy_request(const std::string_view params) -> std::optional<deploy_request> {
    const auto args = nlohmann::json::parse(params, nullptr, false);
    if (!only_members(args, {"epoch", "revision", "npc_ids", "action", "target"})) {
        return std::nullopt;
    }
    for (const auto* name : {"epoch", "revision", "action"}) {
        if (!args.contains(name) || !args.at(name).is_string()) { return std::nullopt; }
    }
    const auto deploys = args.at("action") == "deploy";
    const auto drafts = args.at("action") == "draft";
    const auto holds = args.at("action") == "hold";
    if ((!deploys && !drafts && !holds && args.at("action") != "release")
        || args.contains("target") != deploys || !args.contains("npc_ids")
        || !args.at("npc_ids").is_array() || args.at("npc_ids").empty()) {
        return std::nullopt;
    }
    constexpr auto any = std::numeric_limits<int>{};
    auto result = deploy_request{
        .action =
            deploys  ? squad_action::deploy
            : holds  ? squad_action::hold
            : drafts ? squad_action::draft
                     : squad_action::release,
        .epoch = args.at("epoch").get<std::string>(),
        .revision = args.at("revision").get<std::string>()};
    for (const auto& id : args.at("npc_ids")) {
        const auto number = squad_integer(id, {.min = 1, .max = any.max()});
        if (!number) { return std::nullopt; }
        result.npc_ids.push_back(*number);
    }
    std::ranges::sort(result.npc_ids);
    if (std::ranges::adjacent_find(result.npc_ids) != result.npc_ids.end()) { return std::nullopt; }
    if (deploys) {
        const auto& at = args.at("target");
        const auto across = int_range{.low = -(1 << 24), .high = 1 << 24};
        if (!only_members(at, {"x", "y", "z", "dim"}) || !at.contains("dim")
            || !at.at("dim").is_string() || !integer_in(at, "x", across)
            || !integer_in(at, "y", across)
            || !integer_in(at, "z", {.low = -OVERMAP_DEPTH, .high = OVERMAP_HEIGHT})) {
            return std::nullopt;
        }
        result.target =
            tripoint_abs_ms(at.at("x").get<int>(), at.at("y").get<int>(), at.at("z").get<int>());
        result.dimension = at.at("dim").get<std::string>();
    }
    return result;
}

/// Deploys or releases all members of the request, or changes nothing and says why.
auto squad_deployment(const deploy_request& request) -> std::expected<void, std::string> {
    const auto followers = engine_client::squad_followers();
    auto members = std::vector<npc*>{};
    for (const auto id : request.npc_ids) {
        const auto found = std::ranges::find_if(followers, [&](const auto* member) {
            return member->getID().get_value() == id;
        });
        if (found == followers.end()) {
            return std::unexpected(std::string{_("Someone in the squad is not here.")});
        }
        members.push_back(*found);
    }
    if (request.action == squad_action::hold) { return squad_deploy::hold(members); }
    if (request.action == squad_action::draft) { return squad_deploy::draft(members); }
    if (request.action == squad_action::release) { return squad_deploy::release(members); }
    if (request.dimension != g->m.get_bound_dimension().str()) {
        return std::unexpected(std::string{_("Nobody can stand there.")});
    }
    return squad_deploy::deploy(members, *request.target);
}

} // namespace

engine_server::engine_server(mcp_host host, engine_options options)
    : server(std::move(host)),
      options_(std::move(options)),
      session_(options_.authority ? *options_.authority : engine_client::process_session()) {
    tools_ += engine_tools;
    resources_ += engine_resources;
    instructions_ =
        "Read the screen with bn.observe and play with bn.press, or read bn.interaction and play with bn.interact.";
}

auto engine_server::begin_boundary(std::ostream& out) -> bool {
    const auto published = publish_boundary(out);
    const auto state = session_.boundary();
    const auto wait = std::chrono::milliseconds{
        state && state->stack && !state->stack->empty() ? state->stack->back().refresh_ms : 0};
    refresh_at_.reset();
    if (wait.count() > 0) { refresh_at_ = std::chrono::steady_clock::now() + wait; }
    return published;
}

auto engine_server::between_frames(std::ostream& out) -> bool {
    // A direct command is not queued until its complete bounded receipt frame is written.
    if (session_.has_received()) {
        // A rejected command hands over to the one that waited behind it: go on until one is
        // queued or none is left, for no request may arrive to move the queue.
        auto queued = false;
        while (!queued && session_.has_received()) { queued = deliver_input().has_value(); }
        if (!flush_push(out)) { return false; }
    }
    if (walk_ && !host_.has_input()) { step_walk(); }
    if (refresh_at_ && host_.wait_input && !host_.has_input()) {
        const auto left = std::chrono::ceil<std::chrono::milliseconds>(
            *refresh_at_ - std::chrono::steady_clock::now());
        if (!host_.wait_input(static_cast<int>(left.count()))) {
            return host_.submit({{.key = "TIMEOUT", .input_id = game_client::current_input_id()}});
        }
    }
    return true;
}

auto engine_server::connection_failed() -> void {
    session_.interrupt(engine_client::error::not_ready);
}

auto engine_server::delivered(input_event event) -> input_event {
    return session_.delivered(std::move(event));
}

auto engine_server::publish_step(std::ostream& out) -> bool {
    if (!on_own_thread("publish_step")) { return false; }
    if (failed_ || eof_) { return false; }
    // The walk goes on after this step: its command completes at the boundary where input is
    // awaited.
    if (!publish_boundary(out, false)) {
        failed_ = true;
        eof_ = true;
        return false;
    }
    return true;
}

auto engine_server::publish_activity(std::ostream& out) -> bool {
    if (!on_own_thread("publish_activity")) { return false; }
    if (failed_ || eof_) { return false; }
    if (!credits_) { return true; }
    const auto now = options_.now ? options_.now : []() {
        return std::chrono::steady_clock::now();
    };
    const auto began = now();
    if (began < next_activity_publish_) { return true; }
    if (!publish_boundary(out, false)) {
        failed_ = true;
        eof_ = true;
        return false;
    }
    // Publishing may take a fifth of the activity's time, so a long one costs a client little more
    // than none; a client that capped its frame rate gets no more than that, whichever is sparser.
    const auto ended = now();
    next_activity_publish_ = std::max(ended + 4 * (ended - began), began + activity_period_);
    return true;
}

auto engine_server::finish(std::ostream& out) -> bool {
    if (!on_own_thread("finish")) { return false; }
    session_.interrupt(engine_client::error::not_ready);
    return flush_push(out);
}

auto engine_server::notify_loading(const game_client::loading_progress& progress, std::ostream& out)
    -> void {
    if (!on_own_thread("notify_loading")) { return; }
    if (!hello_ || failed_) { return; }
    notifications_.push_back(rpc::make_notification(
        "bn.loading", engine_client::serialize_loading(session_.epoch(), progress)));
    if (!after_response(out)) { failed_ = true; }
}

auto engine_server::open_panel(const std::string& screen) -> void {
    if (!on_own_thread("open_panel")) { return; }
    if (!hello_ || failed_) { return; }
    notifications_.push_back(rpc::make_notification(
        "bn.panel.open",
        nlohmann::json{{"epoch", session_.epoch()}, {"screen", nlohmann::json::parse(screen)}}
            .dump()));
}

auto engine_server::heartbeat(std::ostream& out) -> void {
    if (!on_own_thread("heartbeat")) { return; }
    if (!hello_ || failed_) { return; }
    notifications_.push_back(
        rpc::make_notification("bn.progress", nlohmann::json{{"epoch", session_.epoch()}}.dump()));
    if (!after_response(out)) { failed_ = true; }
}

auto engine_server::held_frames() const -> std::size_t { return held_.size(); }

auto engine_server::held_bytes() const -> std::size_t { return held_bytes_; }

auto engine_server::reject_pending(std::string error) -> void {
    session_.interrupt(engine_client::error::validation_failed);
    server::reject_pending(std::move(error));
}

auto engine_server::publish_boundary(std::ostream& out, const bool settles) -> bool {
    // Every load, journey and change of character is followed by a boundary. Tell the server
    // before the client sees the new state.
    overmap_notes::tell_viewer();
    if (!session_.publish_boundary(settles)) {
        session_.interrupt(engine_client::error::not_ready);
        return false;
    }
    const auto written = flush_push(out);
    session_.settle();
    return written;
}

auto engine_server::after_response(std::ostream& out) -> bool {
    for (auto& frame : std::exchange(notifications_, {})) {
        if (!rpc::write_frame(out, std::move(frame))) { return false; }
    }
    if (!write_held(out)) { return false; }
    if (held_.size() <= engine_client::maximum_held_frames
        && held_bytes_ <= engine_client::maximum_held_bytes) {
        return true;
    }
    // A client without credits does not get an ever longer queue: it starts over from a snapshot.
    auto resync = rpc::make_notification(
        "bn.resync",
        engine_client::serialize_resync(session_.epoch(), "backpressure", delivered_through_));
    drop_held_events();
    // Only a client that left more stages unpaid than the bounds hold loses the oldest of them.
    while (
        !held_.empty()
        && (held_.size() >= engine_client::maximum_held_frames
            || held_bytes_ + resync.size() > engine_client::maximum_held_bytes)) {
        held_bytes_ -= held_.front().bytes.size();
        held_.pop_front();
    }
    subscribed_ = false;
    held_bytes_ += resync.size();
    // The resync costs nothing, so it goes ahead of the stages that wait for credits.
    held_.push_front({.bytes = std::move(resync), .credited = false});
    return write_held(out);
}

auto engine_server::write_held(std::ostream& out) -> bool {
    while (!held_.empty() && (!held_.front().credited || credits_.value_or(0) > 0)) {
        auto& next = held_.front();
        const auto size = next.bytes.size();
        if (!rpc::write_frame(out, std::move(next.bytes))) { return false; }
        if (next.credited) { --*credits_; }
        delivered_through_ = std::max(delivered_through_, next.through);
        held_bytes_ -= size;
        held_.pop_front();
    }
    return true;
}

auto engine_server::drop_held_events() -> void {
    using namespace std::views;
    std::erase_if(held_, [](const auto& frame) { return !frame.command; });
    const auto size = [](const auto& frame) { return frame.bytes.size(); };
    held_bytes_ = std::ranges::fold_left(held_ | transform(size), std::size_t{0}, std::plus<>{});
}

auto engine_server::flush_push(std::ostream& out) -> bool {
    queue_push();
    return after_response(out);
}

auto engine_server::queue_push() -> void {
    using namespace engine_client;
    // Without credit delivery a frame is written at once; with it, when the client can be paid.
    const auto notify =
        [this](const std::string_view method, const std::string_view params,
               const counter through = 0) {
            auto frame = rpc::make_notification(method, params);
            if (!credits_) {
                notifications_.push_back(std::move(frame));
                return;
            }
            held_bytes_ += frame.size();
            held_.push_back(
                {.bytes = std::move(frame),
                 .credited = method != "bn.resync",
                 .command = method == "bn.command",
                 .through = through});
        };
    auto batch = event_batch{};
    auto batch_bytes = std::size_t{0};
    /// The params of the batch's first event, which are the whole batch's while it holds no other;
    /// empty when the stream wrote them.
    auto first_params = std::string{};
    const auto flush_batch = [&]() {
        if (batch.events.empty()) { return; }
        const auto through = batch.events.back().value().sequence;
        if (batch.events.size() > 1) {
            notify("bn.events", serialize_events(batch), through);
        } else {
            notify("bn.events",
                   first_params.empty()
                       ? written_batch(batch.events.front())
                       : std::string_view(first_params),
                   through);
        }
        batch.events.clear();
        first_params.clear();
        batch_bytes = 0;
    };
    // A resync ends the events that follow it, not the command stages: no snapshot carries them.
    for (auto& item : push_.take()) {
        if (!(std::holds_alternative<command_result>(item) ? commands_ : subscribed_)) { continue; }
        if (const auto* pushed = std::get_if<event_push>(&item)) {
            const auto written = written_batch(pushed->event);
            auto params =
                written.empty()
                    ? serialize_events({.epoch = pushed->epoch, .events = {pushed->event}})
                    : std::string{};
            const auto bytes = written.size() + params.size();
            if (batch.epoch != pushed->epoch || batch_bytes + bytes > maximum_inline_bytes) {
                flush_batch();
            }
            batch.epoch = pushed->epoch;
            if (batch.events.empty()) { first_params = std::move(params); }
            batch.events.push_back(pushed->event);
            batch_bytes += bytes;
            continue;
        }
        flush_batch();
        if (const auto* command = std::get_if<command_result>(&item)) {
            notify("bn.command", serialize_command_result(*command));
        } else {
            const auto& notice = std::get<resync_notice>(item);
            notify("bn.resync", serialize_resync(notice.epoch, notice.reason, notice.lost_after));
            subscribed_ = false;
        }
    }
    flush_batch();
}

auto engine_server::step_walk() -> bool {
    const auto state = session_.boundary();
    if (!state || engine_client::top_screen(*state).screen_id != walk_->screen_id) {
        walk_.reset();
        return false;
    }
    if (walk_->taken && (walk_->released || *walk_->taken == session_.standing())) {
        walk_.reset();
        return false;
    }
    // A request the client has already sent is read before the next step: it may be the release.
    if (walk_->taken && host_.wait_input && host_.wait_input(0)) { return false; }
    walk_->taken = session_.standing();
    if (host_.submit(
            {key_event{.action = walk_->action, .input_id = game_client::current_input_id()}})) {
        return true;
    }
    walk_.reset();
    return false;
}

auto engine_server::deliver_input() -> std::expected<void, engine_client::error> {
    const auto input = session_.prepare_input(game_client::memory::screen_size());
    if (!input) { return std::unexpected(input.error()); }
    if (!host_.submit({*input})) {
        session_.interrupt(engine_client::error::not_ready);
        return std::unexpected(engine_client::error::not_ready);
    }
    return {};
}
auto engine_server::call_method(const rpc::request& request) -> reply {
    using namespace engine_client;
    // The `bn.` namespace is the engine contract.
    const auto status = request.method == "exp.squad.status";
    const auto order = request.method == "exp.squad.order";
    const auto step = request.method == "exp.squad.step";
    const auto deploy = request.method == "exp.squad.deploy";
    const auto note = request.method == "exp.overmap.note";
    const auto explored = request.method == "exp.overmap.explored";
    const auto travel_path = request.method == "exp.overmap.path";
    const auto autosave = request.method == "exp.options.autosave";
    const auto profile = request.method == "exp.options.profile";
    if (!request.method.starts_with("bn.") && !status && !order && !step && !deploy && !note
        && !explored && !travel_path && !autosave && !profile) {
        return server::call_method(request);
    }
    const auto fail = [&](const error reason) {
        auto data = application_error{.kind = reason, .at = session_.at()};
        switch (reason) {
            case error::negotiation_failed:
                data.action = required_action::hello;
                break;
            case error::stale_epoch:
            case error::stale_revision:
            case error::stale_boundary:
            case error::resync_required:
                data.action = required_action::subscribe;
                break;
            case error::not_ready:
                data.action = required_action::retry;
                break;
            default:
                break;
        }
        const auto encoded = serialize_application_error(data);
        if (!encoded) { return rpc::make_error({.id = request.id}); }
        return rpc::make_error(
            {.id = request.id, .code = rpc::error_code::application_error, .data = *encoded});
    };
    const auto invalid = [&]() {
        return rpc::make_error({.id = request.id, .code = rpc::error_code::invalid_params});
    };
    const auto params = request.params ? std::string_view{*request.params} : std::string_view{};
    if (request.method == "bn.hello") {
        const auto decoded = decode_hello_request(params);
        if (!decoded) { return invalid(); }
        if (!std::ranges::contains(decoded->versions, contract_version)) {
            return fail(error::negotiation_failed);
        }
        // Input still waiting for native delivery or its deferred MCP response cannot transfer
        // authority mid-flight.
        if (pending_response_ || host_.has_input()) { return fail(error::command_busy); }
        engine_client::define_worlds();
        hello_ = true;
        walk_.reset();
        credits_ = decoded->credits;
        // A new negotiation drops what was held for the old one, so its stream restarts at a
        // snapshot.
        subscribed_ = false;
        commands_ = false;
        activity_period_ =
            decoded->max_hz
                ? std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                      std::chrono::nanoseconds{std::chrono::seconds{1}}
                      / static_cast<std::int64_t>(*decoded->max_hz))
                : std::chrono::steady_clock::duration{};
        held_.clear();
        held_bytes_ = 0;
        // The controller decides how the game is drawn for everyone.
        game_client::set_overmap_tiles(decoded->tiles);
        const auto alike_cells = std::ranges::contains(decoded->versions, alike_cells_version);
        engine_client::set_alike_cells(alike_cells);
        engine_client::world::set_tint_ids({decoded->tint_ids.begin(), decoded->tint_ids.end()});
        if (decoded->view && options_.resize_viewport) {
            options_.resize_viewport(decoded->view->cols, decoded->view->rows);
        } else if (!decoded->view && options_.forget_viewport) {
            options_.forget_viewport();
        }
        const auto grant =
            credits_
                ? std::optional{delivery_grant{.credits = *credits_, .max_hz = decoded->max_hz}}
                : std::nullopt;
        auto reply =
            hello_reply{.epoch = session_.epoch(), .engine = describe_engine(), .delivery = grant};
        if (alike_cells) { reply.version = alike_cells_version; }
        // The engine words all its text in its own language, whatever the hello asked for.
        reply.identity = {.locale = reply.engine.locale, .engine_locale = reply.engine.locale};
        return rpc::make_result(request, serialize_hello(reply));
    }
    if (!hello_) { return fail(error::negotiation_failed); }
    const auto refused = [&](const std::string& reason) -> reply {
        const auto data = serialize_application_error({.at = session_.at()});
        if (!data) { return std::unexpected(rpc::output_error::invalid_value); }
        return rpc::make_error(
            {.id = request.id,
             .code = rpc::error_code::application_error,
             .data = *data,
             .reason = reason});
    };
    if (autosave || profile) {
        const auto args = nlohmann::json::parse(params, nullptr, false);
        if (!args.is_object() || !args.contains("epoch") || !args.at("epoch").is_string()) {
            return invalid();
        }
        const auto change = args.size() != 1;
        if (change
            && (args.size() != (profile ? 4u : 3u) || !args.contains("was")
                || !args.contains("value"))) {
            return invalid();
        }
        if (change && profile
            && (!args.contains("id") || !args.at("id").is_string() || !args.at("was").is_string()
                || !args.at("value").is_string())) {
            return invalid();
        }
        if (change && autosave
            && (!args.at("was").is_boolean() || !args.at("value").is_boolean()
                || args.at("was") == args.at("value"))) {
            return invalid();
        }
        if (args.at("epoch").get<std::string>() != session_.epoch()) {
            return fail(error::stale_epoch);
        }
        const auto state = session_.boundary();
        if (!state) { return fail(state.error()); }
        // The old options window holds a copy it can restore on cancel. Its nested prompts and
        // other inputs also keep the profile read-only until the map or main menu is alone.
        const auto idle =
            has_profile_server() && !polling_ && !pending_response_ && !walk_ && !host_.has_input()
            && !session_.has_received() && state->ready.accepts_interaction_commands
            && state->ready.phase != "loading" && state->id == live_boundary_of(session_.epoch())
            && state->stack && state->stack->size() == 1;
        const auto title = idle && state->stack->back().kind == "main_menu";
        const auto writable = title || (idle && state->stack->back().kind == "map");
        if (change && !writable) { return fail(error::not_ready); }
        if (profile) {
            const auto view = profile_view{
                .epoch = session_.epoch(), .writable = writable, .title_screen = title};
            auto saved = std::string{};
            if (change) {
                const auto value = set_profile_option(view, args);
                if (!value) { return refused(value.error()); }
                saved = *value;
                if (const auto published = session_.publish_boundary(); !published) {
                    return fail(published.error());
                }
                queue_push();
            }
            auto result = profile_options(view);
            if (change) {
                result["id"] = args.at("id");
                result["value"] = saved;
            }
            return rpc::make_result(
                request, result.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace));
        }
        const auto option = autosave_setting();
        if (!option) { return fail(error::not_ready); }
        if (change) {
            if (!option->editable) { return fail(error::not_ready); }
            if (args.at("was") != option->enabled) { return fail(error::stale_revision); }
            if (const auto reason = set_autosave(args.at("value").get<bool>())) {
                return refused(*reason);
            }
        }
        const auto enabled = change ? args.at("value").get<bool>() : option->enabled;
        auto result = nlohmann::
            json{{"enabled", enabled}, {"title", option->title}, {"tooltip", option->tooltip}};
        if (writable && option->editable) {
            result["set"] = {{"epoch", session_.epoch()}, {"was", enabled}, {"value", !enabled}};
        }
        return rpc::make_result(request, result.dump());
    }
    if (status || order || step || deploy) {
        const auto state = session_.boundary();
        const auto ready = state && state->ready.game_ready && g;
        if (!order && !deploy && !decode_empty_request(params)) { return invalid(); }
        if (status) { return rpc::make_result(request, squad_status(ready)); }
        if (order) {
            if (!ready) { return fail(error::not_ready); }
            if (!squad_order(params)) { return invalid(); }
        } else if (deploy) {
            const auto decoded = decode_deploy_request(params);
            if (!decoded) { return invalid(); }
            if (decoded->epoch != session_.epoch()) { return fail(error::stale_epoch); }
            const auto at = session_.at();
            if (!ready || polling_ || !at || pending_response_ || walk_ || host_.has_input()
                || session_.has_received() || !state->ready.accepts_interaction_commands
                || state->ready.phase == "loading"
                || state->id != live_boundary_of(session_.epoch()) || !state->stack
                || state->stack->size() != 1 || state->stack->back().kind != "map") {
                return fail(error::not_ready);
            }
            if (decoded->revision != std::to_string(at->revision)) {
                return fail(error::stale_revision);
            }
            if (const auto done = squad_deployment(*decoded); !done) {
                return refused(done.error());
            }
            save_progress::mark_changed();
        } else {
            if (!ready || polling_) { return rpc::make_result(request, squad_status(ready)); }
            const auto followers = squad_followers();
            // A manual step by another member could push a drafted member out of position.
            if (std::ranges::any_of(followers, [](const npc* member) {
                    return squad_deploy::current(*member).has_value();
                })) {
                return rpc::make_result(request, squad_status(ready));
            }
            for (auto* member : followers) {
                if (member->fetching_item) {
                    member->pick_up_item();
                } else if (!member->path.empty()) {
                    member->move_to_next();
                    if (member->goto_to_this_pos == member->abs_pos()) {
                        member->goto_to_this_pos.reset();
                    }
                }
            }
        }
        if (const auto published = session_.publish_boundary(!polling_); !published) {
            return fail(published.error());
        }
        queue_push();
        return rpc::make_result(request, squad_status(ready));
    }
    if (request.method == "bn.viewport") {
        const auto decoded = decode_viewport_request(params);
        if (!decoded) { return invalid(); }
        if (options_.resize_viewport) { options_.resize_viewport(decoded->cols, decoded->rows); }
        // The new view is part of what the client reads, so it is published like any other change.
        // A running activity is no boundary: its command is not settled by a resize.
        if (const auto published = session_.publish_boundary(!polling_); !published) {
            return fail(published.error());
        }
        queue_push();
        return rpc::make_result(request, "{}");
    }
    if (request.method == "bn.interrupt") {
        if (!decode_empty_request(params)) { return invalid(); }
        // Sleep takes no key, as in BN, and a queued one would be played after waking. Trying to
        // fall asleep is an activity that a key may still stop.
        if (get_avatar().has_effect(efftype_id("sleep"))) {
            const auto refusal = serialize_application_error(
                {.kind = error::validation_failed,
                 .at = session_.at(),
                 .message = _("You can't interrupt sleep.")});
            if (!refusal) { return rpc::make_error({.id = request.id}); }
            return rpc::make_error(
                {.id = request.id, .code = rpc::error_code::application_error, .data = *refusal});
        }
        // Only an activity that is running can be interrupted; otherwise input is awaited and the
        // client answers it with a command.
        if (!polling_) { return fail(error::not_ready); }
        // The native interrupt key; the activity asks for confirmation as in Tiles.
        auto key = game_client::input_command{};
        key.action = "pause";
        if (!host_.submit({key})) { return fail(error::not_ready); }
        return rpc::make_result(request, "{}");
    }
    if (request.method == "bn.subscribe") {
        if (!decode_empty_request(params)) { return invalid(); }
        const auto current = session_.current();
        if (!current) { return fail(current.error()); }
        const auto wire = serialize_snapshot(*current);
        if (!wire) { return fail(wire.error()); }
        // The parts follow the response frame, before any event after `current->at`.
        for (const auto& part : wire->parts) {
            notifications_.push_back(rpc::make_notification("bn.snapshot.part", part));
        }
        // The snapshot supersedes the events still waiting for credits, not the command stages.
        drop_held_events();
        delivered_through_ = current->at.sequence;
        subscribed_ = true;
        commands_ = true;
        return rpc::make_result(request, wire->header);
    }
    if (request.method == "bn.credit") {
        const auto decoded = decode_credit_request(params);
        if (!decoded) { return invalid(); }
        if (!credits_) { return fail(error::negotiation_failed); }
        // The held frames follow the response, in the order they were published.
        credits_ = std::min(*credits_ + decoded->frames, maximum_credits);
        return rpc::make_result(request, nlohmann::json{{"credits", *credits_}}.dump());
    }
    if (request.method == "bn.save") {
        const auto decoded = decode_save_request(params);
        if (!decoded) { return invalid(); }
        const auto saves = host_.save && host_.save(decoded->close_prompts);
        return rpc::make_result(request, nlohmann::json{{"saves", saves}}.dump());
    }
    if (request.method == "bn.interaction.choices") {
        const auto decoded = decode_choices_request(params);
        if (!decoded) { return invalid(); }
        // The rows of a list of the top screen are read from the live screen, so the boundary must
        // be the live one.
        if (decoded->boundary_id != live_boundary_of(session_.epoch())) {
            return fail(error::stale_boundary);
        }
        const auto state = session_.boundary();
        if (!state) { return fail(state.error()); }
        const auto rows = read_rows(*decoded, *state);
        if (!rows) { return fail(rows.error()); }
        // A page that cannot be sent is recoverable: the client asks for fewer rows.
        auto wire = serialize_rows(*rows);
        if (wire.size() > maximum_inline_bytes) { return fail(error::resource_limit); }
        return rpc::make_result(request, wire);
    }
    if (request.method == "bn.world.describe") {
        const auto decoded = decode_describe_request(params);
        if (!decoded) { return invalid(); }
        const auto text = describe_tile(*decoded, session_.epoch());
        if (!text) { return fail(text.error()); }
        return rpc::make_result(request, serialize_description(*text));
    }
    if (request.method == "bn.item.describe") {
        const auto decoded = decode_item_menu_request(params);
        if (!decoded) { return invalid(); }
        const auto actions = describe_item(*decoded, session_.epoch());
        if (!actions) { return fail(actions.error()); }
        return rpc::make_result(request, serialize_item_actions(*actions));
    }
    if (request.method == "bn.overmap.cells") {
        const auto decoded = decode_cells_request(params);
        if (!decoded) { return invalid(); }
        const auto current = session_.current();
        if (!current) { return fail(current.error()); }
        if (decoded->epoch != current->at.epoch) { return fail(error::stale_epoch); }
        // The read names its own area; the controller's cursor is not what it reads.
        constexpr auto bound = 1 << 24;
        const auto& low = decoded->min;
        const auto& high = decoded->max;
        const auto inside = [&](const position& at) {
            return at.x >= -bound && at.x <= bound && at.y >= -bound && at.y <= bound
                && at.z >= -OVERMAP_DEPTH && at.z <= OVERMAP_HEIGHT;
        };
        if (!low.dim.empty() || !high.dim.empty() || low.z != high.z || low.x > high.x
            || low.y > high.y || !inside(low) || !inside(high)) {
            return fail(error::validation_failed);
        }
        const auto squares =
            (std::int64_t{high.x} - low.x + 1) * (std::int64_t{high.y} - low.y + 1);
        if (squares > static_cast<std::int64_t>(cells_per_query)) {
            return fail(error::resource_limit);
        }
        const auto wire = serialize_overmap(overmap_ui::known_squares(
            tripoint_abs_omt(low.x, low.y, low.z), tripoint_abs_omt(high.x, high.y, high.z),
            game_client::overmap_tiles()));
        if (wire.size() > maximum_inline_bytes) { return fail(error::resource_limit); }
        return rpc::make_result(request, wire);
    }
    if (note || explored || travel_path) {
        // The member that holds the mark, in the request and in the answer.
        const auto* const mark = travel_path ? "path" : "explored";
        const auto frame = nlohmann::json::parse(params, nullptr, false);
        const auto at = overmap_square(frame);
        if (!at) { return invalid(); }
        if (note) {
            // The server checks `was` against its notes and checks the limits of the radius.
            if (!only_members(frame, {"epoch", "at", "change", "was"}) || !frame.contains("change")
                || !is_note_change(frame.at("change"))
                || (frame.contains("was") && !frame.at("was").is_string())) {
                return invalid();
            }
        } else if (!only_members(frame, {"epoch", "at", mark})
                   || (frame.contains(mark) && !frame.at(mark).is_boolean())) {
            return invalid();
        }
        const auto current = session_.current();
        if (!current) { return fail(current.error()); }
        if (frame.at("epoch").get_ref<const std::string&>() != current->at.epoch) {
            return fail(error::stale_epoch);
        }
        if (!current->value.interaction.ready.game_ready) { return fail(error::not_ready); }
        const auto& position = frame.at("at");
        const auto dimension = position.at("dim").get<std::string>();
        auto wire = std::string{"{}"};
        if (note) {
            if (const auto reason = overmap_notes::apply(
                    {.dimension = dimension, .at = *at, .change = frame.at("change")})) {
                return refused(*reason);
            }
        } else {
            auto wanted = overmap_notes::mark_request{.dimension = dimension, .at = *at};
            if (frame.contains(mark)) { wanted.value = frame.at(mark).get<bool>(); }
            const auto result =
                travel_path ? overmap_notes::mark_path(wanted) : overmap_notes::explore(wanted);
            if (!result) { return refused(result.error()); }
            wire = nlohmann::json{{"at", position}, {mark, result->marked}}.dump();
            if (!result->changed) { return rpc::make_result(request, wire); }
        }
        // Refresh the open overmap screen too, without opening or closing any screen.
        if (const auto published = session_.publish_boundary(!polling_); !published) {
            return fail(published.error());
        }
        queue_push();
        return rpc::make_result(request, wire);
    }
    if (request.method == "bn.panel.view" || request.method == "bn.panel.act") {
        const auto decoded = decode_panel_request(params);
        if (!decoded || (request.method == "bn.panel.act") != !decoded->action.empty()) {
            return invalid();
        }
        const auto current = session_.current();
        if (!current) { return fail(current.error()); }
        if (decoded->epoch != current->at.epoch) { return fail(error::stale_epoch); }
        // The avatar of a menu is not one a panel can describe.
        if (!current->value.interaction.ready.game_ready) { return fail(error::not_ready); }
        const auto wire = panel_wire(*decoded);
        if (!wire) { return fail(wire.error()); }
        if (wire->size() > maximum_inline_bytes) { return fail(error::resource_limit); }
        return rpc::make_result(request, *wire);
    }
    if (request.method == "bn.command.submit") {
        const auto decoded = decode_command_request(params);
        if (!decoded) { return invalid(); }
        if (!pump_mode_) { return fail(error::not_ready); }
        if (decoded->epoch != session_.epoch()) { return fail(error::stale_epoch); }
        const auto received = session_.submit(*decoded);
        if (!received) { return fail(received.error()); }
        const auto encoded = serialize_receipt(*received);
        if (!encoded) {
            session_.interrupt(engine_client::error::not_ready);
            return fail(encoded.error());
        }
        return rpc::make_result(request, *encoded);
    }
    if (request.method == "bn.hold") {
        const auto decoded = decode_hold_request(params);
        if (!decoded) { return invalid(); }
        if (!pump_mode_) { return fail(error::not_ready); }
        if (decoded->epoch != session_.epoch()) { return fail(error::stale_epoch); }
        const auto state = session_.boundary();
        if (!state) { return fail(state.error()); }
        const auto top = top_screen(*state);
        if (decoded->screen_id != top.screen_id) { return fail(error::stale_screen); }
        const auto found =
            std::ranges::find(top.affordances, decoded->affordance_id, &affordance::id);
        if (found == top.affordances.end()) { return fail(error::unknown_affordance); }
        if (!found->holdable) { return fail(error::invalid_arguments); }
        walk_ = held_walk{.screen_id = top.screen_id, .action = found->target};
        return rpc::make_result(request, "{}");
    }
    if (request.method == "bn.release") {
        if (!decode_empty_request(params)) { return invalid(); }
        if (walk_) { walk_->released = true; }
        return rpc::make_result(request, "{}");
    }
    if (request.method == "bn.command.result") {
        const auto decoded = decode_result_request(params);
        if (!decoded) { return invalid(); }
        const auto current = session_.result(*decoded);
        if (!current) { return fail(current.error()); }
        return rpc::make_result(request, serialize_command_result(*current));
    }
    return server::call_method(request);
}

auto engine_server::read_resource(const std::string& uri) -> std::optional<tool_result> {
    return uri == "bn://state"
             ? shown(world_of(session_, std::nullopt))
             : server::read_resource(uri);
}

auto engine_server::call_tool(const tool_call& call) -> reply {
    using namespace engine_client;
    const auto& [request, name, arguments] = call;
    if (name == "bn.interaction") {
        rpc::members(arguments, {});
        return tool_response(request, shown(top_screen_of(session_)));
    }
    if (name == "bn.state") {
        rpc::members(arguments, {}, {"part"});
        const auto part =
            arguments.contains("part")
                ? std::optional{rpc::integer(
                      arguments, "part",
                      {.low = 0, .high = std::numeric_limits<std::int32_t>::max()})}
                : std::nullopt;
        return tool_response(request, shown(world_of(session_, part)));
    }
    if (name != "bn.press" && name != "bn.interact") { return server::call_tool(call); }
    // A client of the engine contract owns the input.
    if (hello_) {
        const auto data = serialize_application_error({.kind = error::invalid_lifecycle});
        if (!data) { return std::unexpected(rpc::output_error::invalid_value); }
        return rpc::make_error(
            {.id = request.id, .code = rpc::error_code::application_error, .data = *data});
    }
    if (name == "bn.press") { return server::call_tool(call); }
    const auto tool = [&](const outcome& value, const std::string& error = {}) {
        return tool_response(request, shown(value, error));
    };
    // One input at a time: a rejected key could not tell which waiting call it belongs to.
    if (pending_response_) { return tool(std::unexpected(error::command_busy)); }
    rpc::members(arguments, {"affordance_id"}, {"args"});
    const auto state = session_.boundary();
    const auto at = session_.at();
    if (!pump_mode_ || !state || !at) { return tool(std::unexpected(error::not_ready)); }
    const auto& affordances = top_screen(*state).affordances;
    const auto found = std::ranges::
        find(affordances, arguments.at("affordance_id").get<std::string>(), &affordance::id);
    const auto expect =
        found != affordances.end() && scope_of(*found) == expect_scope::boundary
            ? nlohmann::json{{"boundary_id", state->id}, {"revision", std::to_string(at->revision)}}
            : nlohmann::json{{"screen_id", top_screen(*state).screen_id}};
    auto operation = arguments;
    operation["kind"] = "invoke";
    const auto command = decode_command_request(
        nlohmann::json{{"epoch", session_.epoch()}, {"expect", expect}, {"operation", operation}}
            .dump());
    if (!command) { throw rpc::params_error{}; }
    const auto received = session_.submit(*command);
    if (!received) { return tool(top_screen_of(session_), error_text(received.error())); }
    const auto queued = deliver_input();
    if (!queued) { return tool(top_screen_of(session_), error_text(queued.error())); }
    // The answer is the top screen at the next input boundary.
    const auto answer =
        [this, sent = result_request{received->epoch, received->command_id}](std::string failure) {
            // A command that was rejected or interrupted on its way to this boundary says why.
            if (const auto ended = session_.result(sent);
                failure.empty() && (!ended || ended->failure)) {
                failure = error_text(ended ? *ended->failure : ended.error());
                if (ended && !ended->message.empty()) { failure += ": " + ended->message; }
            }
            return shown(top_screen_of(session_), failure);
        };
    return defer(request, {.answer = answer});
}

auto make_server(mcp_host host) -> std::unique_ptr<server> {
    auto options = engine_options{
        .resize_viewport =
            [](const int cols, const int rows) { game_ui::resize_terrain_window({cols, rows}); },
        .forget_viewport = [] { replay::declare_squares(std::nullopt); },
    };
    return std::make_unique<engine_server>(std::move(host), std::move(options));
}

} // namespace bn::mcp
