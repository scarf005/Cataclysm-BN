#include "engine_client/engine_client_event.h"

#include "engine_client/engine_client_contract.h"
#include "engine_client/engine_client_json_writer.h"
#include "profile.h"

#include <algorithm>
#include <cstdint>
#include <iterator>
#include <limits>
#include <ranges>
#include <set>
#include <type_traits>
#include <utility>

namespace engine_client {
namespace {
// The MSVC standard library's node containers do not promise noexcept move assignment.
#if !defined(_MSC_VER)
static_assert(std::is_nothrow_move_assignable_v<state_value>);
static_assert(std::is_nothrow_move_assignable_v<snapshot>);
#endif

/// One event must fit a frame with room for its siblings in the same notification.
constexpr auto maximum_event_bytes = maximum_frame_bytes / 2;

auto valid_event(const event_value& value) -> bool {
    const auto message = value.type == "message.logged";
    const auto transient = message || value.presentation.has_value();
    return value.sequence != 0 && (value.revision != 0 || transient) && !value.type.empty()
        && message == value.message.has_value() && (!transient || value.delta.empty())
        && (!value.presentation || (!message && value.presentation->type == value.type))
        && (!value.message
            || (value.message->id != 0 && !value.message->text.empty() && value.message->count != 0
                && !value.message->label.empty()))
        && (!value.cause || (*value.cause != 0 && *value.cause < value.sequence))
        && (!value.command
            || (!value.command->empty() && value.command->size() <= maximum_id_bytes));
}
/// Knowledge decides which facts a value may carry (design 3.3): remembered cells only their
/// memory, sensed cells and entities no appearance. A capture that violates it never publishes.
auto valid_cell(const cell& of) -> bool {
    if (!of.facts) { return false; }
    const auto& value = *of.facts;
    const auto live =
        value.terrain || value.furniture || !value.fields.empty() || !value.traps.empty()
        || !value.items.empty() || value.vehicle || value.light || value.glow || value.reviving
        || value.cargo || value.roofed;
    switch (value.known) {
        case knowledge::remembered:
            return !live && value.memory;
        case knowledge::visible:
            return true;
        case knowledge::sensed:
            return !live && !value.memory;
    }
    return false;
}
auto valid_entity(const entity& value) -> bool {
    switch (value.known) {
        case knowledge::visible:
            return !value.sense;
        case knowledge::sensed:
            return !value.appearance && !value.name && value.overlays.empty()
                && value.traits.empty() && !value.attitude && !value.aware && !value.health
                && value.statuses.empty();
        case knowledge::remembered:
            return false;
    }
    return false;
}
auto valid_world(const world_state& world) -> bool {
    return std::ranges::
               all_of(world.cells, [](const auto& entry) { return valid_cell(entry.second); })
        && std::ranges::all_of(world.entities, [](const auto& entry) {
               return valid_entity(entry.second);
           });
}
auto validate_state(const state_value& value) -> std::expected<void, error> {
    if (!valid_world(value.world)) { return std::unexpected(error::validation_failed); }
    return validate_boundary(value.interaction);
}
} // namespace

auto inside(const bounds& area, const position& at) -> bool {
    return at.dim == area.min.dim && at.x >= area.min.x && at.x <= area.max.x && at.y >= area.min.y
        && at.y <= area.max.y && at.z >= area.min.z && at.z <= area.max.z;
}
auto removes_value(const world_state& from, const world_state& to) -> bool {
    return (from.coverage && !to.coverage) || (from.view && !to.view) || (from.avatar && !to.avatar)
        || (from.environment && !to.environment);
}

auto changes::empty() const -> bool {
    return !coverage && !view && cells.empty() && forgotten.empty() && entities.empty()
        && gone.empty() && !avatar && !environment && !route && !interaction;
}
auto same_state(const state_value& left, const state_value& right) -> bool {
    return left.world == right.world && same_boundary(left.interaction, right.interaction);
}

namespace {
/// Whether a cell or entity at `at` is still inside the coverage `delta` moves to, if it does.
auto survives(const changes& delta, const position& at) -> bool {
    return !delta.coverage || inside(*delta.coverage, at);
}
/// The members of `after` the wire leaves out of an avatar that replaces `before`: those that equal
/// `before`'s and are not empty (`changes::avatar_kept`).
auto kept_members(const avatar_value& before, const avatar_value& after)
    -> std::vector<std::string> {
    auto kept = std::vector<std::string>{};
    const auto keep = [&](const char* member, const bool same, const bool empty) {
        if (same && !empty) { kept.emplace_back(member); }
    };
    keep("look", before.appearance == after.appearance, !after.appearance);
    keep("overlays", before.overlays == after.overlays, after.overlays.empty());
    keep("traits", before.traits == after.traits, after.traits.empty());
    keep("stats", before.stats == after.stats, after.stats.empty());
    keep("inventory", before.inventory == after.inventory, after.inventory.empty());
    keep("sidebar", before.sidebar == after.sidebar, false);
    keep("modes", before.modes == after.modes, after.modes.empty());
    keep("ground", before.ground == after.ground, after.ground.empty());
    return kept;
}
} // namespace

auto diff_sections(const state_value& from, const state_value& to) -> changes {
    const auto& world = to.world;
    const auto& interaction = to.interaction;
    auto result = changes{};
    if (world.coverage && world.coverage != from.world.coverage) {
        result.coverage = world.coverage;
    }
    if (world.view && world.view != from.world.view) { result.view = world.view; }
    for (const auto& [id, value] : world.entities) {
        const auto old = from.world.entities.find(id);
        if (old == from.world.entities.end() || old->second != value) {
            result.entities.push_back(value);
        }
    }
    for (const auto& [id, value] : from.world.entities) {
        if (survives(result, value.at) && !world.entities.contains(id)) {
            result.gone.push_back({.id = id});
        }
    }
    if (world.avatar && world.avatar != from.world.avatar) {
        result.avatar = world.avatar;
        if (from.world.avatar) {
            result.avatar_kept = kept_members(*from.world.avatar, *world.avatar);
        }
    }
    if (world.environment && world.environment != from.world.environment) {
        result.environment = world.environment;
    }
    if (world.route != from.world.route) { result.route = world.route; }
    if (!same_boundary(from.interaction, interaction)) {
        result.interaction = interaction;
        result.actions_unchanged = from.interaction.actions == interaction.actions;
    }
    return result;
}

auto diff(const state_value& from, const state_value& to) -> changes {
    auto result = diff_sections(from, to);
    // Cells and entities outside a new coverage are dropped by the coverage itself.
    for (const auto& [at, value] : to.world.cells) {
        const auto old = from.world.cells.find(at);
        if (old == from.world.cells.end() || old->second != value) {
            result.cells.push_back(value);
        }
    }
    for (const auto& [at, value] : from.world.cells) {
        if (survives(result, at) && !to.world.cells.contains(at)) {
            result.forgotten.push_back(at);
        }
    }
    return result;
}

auto apply(state_value& value, const changes& delta) -> std::expected<void, error> {
    auto next = value;
    auto& world = next.world;
    if (delta.coverage) {
        world.coverage = delta.coverage;
        std::erase_if(world.cells, [&](const auto& entry) {
            return !inside(*delta.coverage, entry.first);
        });
        std::erase_if(world.entities, [&](const auto& entry) {
            return !inside(*delta.coverage, entry.second.at);
        });
    }
    if (delta.view) { world.view = delta.view; }
    auto seen_cells = std::set<position>{};
    for (const auto& entry : delta.cells) {
        if (!world.coverage || !inside(*world.coverage, entry.at)
            || !seen_cells.insert(entry.at).second) {
            return std::unexpected(error::resync_required);
        }
        world.cells[entry.at] = entry;
    }
    for (const auto& at : delta.forgotten) {
        if (world.cells.erase(at) == 0) { return std::unexpected(error::resync_required); }
    }
    auto seen_entities = std::set<std::string>{};
    for (const auto& entry : delta.entities) {
        if (!seen_entities.insert(entry.id).second) {
            return std::unexpected(error::resync_required);
        }
        world.entities[entry.id] = entry;
    }
    for (const auto& entry : delta.gone) {
        if (world.entities.erase(entry.id) == 0) { return std::unexpected(error::resync_required); }
    }
    if (delta.avatar) { world.avatar = delta.avatar; }
    if (delta.environment) { world.environment = delta.environment; }
    if (delta.route) { world.route = *delta.route; }
    if (delta.interaction) { next.interaction = *delta.interaction; }
    value = std::move(next);
    return {};
}

auto classify(const changes& delta) -> std::string {
    if (delta.coverage) { return "coverage.moved"; }
    if (!delta.cells.empty() || !delta.forgotten.empty() || !delta.entities.empty()
        || !delta.gone.empty() || delta.avatar || delta.route || delta.view) {
        return "cells.seen";
    }
    if (delta.environment) { return "turn.passed"; }
    return "interaction.changed";
}

auto remember(std::vector<message_value>& log, const message_value& line) -> void {
    const auto old = std::ranges::find(log, line.id, &message_value::id);
    if (old != log.end()) {
        *old = line;
        return;
    }
    log.push_back(line);
    if (log.size() > maximum_log_lines) { log.erase(log.begin()); }
}

public_event::public_event(event_value value)
    : body_(std::make_shared<body>(body{.value = std::move(value)})) {}
auto public_event::value() const -> const event_value& { return body_->value; }
auto public_event::wire() const -> const std::string& { return body_->wire; }
auto public_event::element() const -> std::string_view {
    // The wire is the event inside `{"epoch":...,"events":[` and `]}`.
    const auto& [value, wire, element_at] = *body_;
    return wire.empty()
             ? std::string_view{}
             : std::string_view(wire).substr(element_at, wire.size() - element_at - 2);
}

event_stream::event_stream(snapshot initial): current_(std::move(initial)) {}
auto event_stream::create(std::string epoch, state_value initial)
    -> std::expected<event_stream, error> {
    if (epoch.empty() || epoch.size() > maximum_id_bytes) {
        return std::unexpected(error::validation_failed);
    }
    if (const auto valid = validate_state(initial); !valid) {
        return std::unexpected(valid.error());
    }
    return event_stream{snapshot{.at = {.epoch = std::move(epoch)}, .value = std::move(initial)}};
}
auto event_stream::seed_log(std::vector<message_value> lines) -> void {
    for (const auto& line : lines) { remember(current_.log, line); }
}
auto event_stream::current() const -> const snapshot& {
    settle();
    return current_;
}
auto event_stream::current_but_cells() const -> const snapshot& { return current_; }
auto event_stream::settle() const -> void {
    if (const auto rest = std::exchange(rest_, {})) { rest(current_.value); }
}

auto public_event::seal(const std::string& epoch) -> bool {
    ZoneScopedN("engine_client_serialize_event");
    // The params of a batch of this event alone, without a copy of the event for the batch.
    auto out = json_writer{};
    out.object([&] {
        out.key("epoch");
        out.value(epoch);
        out.key("events");
        out.array([&] {
            body_->element_at = out.size();
            serialize_event(out, body_->value);
        });
    });
    body_->wire = out.take();
    return body_->wire.size() <= maximum_event_bytes;
}

auto event_stream::issue(
    changes delta, std::optional<std::string> command, std::optional<counter> cause)
    -> std::expected<std::vector<public_event>, error> {
    if (delta.empty()) { return std::vector<public_event>{}; }
    if (current_.at.revision == std::numeric_limits<counter>::max()
        || current_.at.sequence == std::numeric_limits<counter>::max()) {
        return std::unexpected(error::resource_limit);
    }
    auto type = classify(delta);
    auto event = public_event{{
        .sequence = current_.at.sequence + 1,
        .revision = current_.at.revision + 1,
        .type = std::move(type),
        .cause = cause,
        .command = command,
        .delta = std::move(delta),
    }};
    if (!valid_event(event.value())) { return std::unexpected(error::validation_failed); }
    // Many cells are counted first: an event that cannot hold them is not worth writing.
    constexpr auto many = std::size_t{1024};
    const auto& cells = event.value().delta.cells;
    const auto fits = cells.size() < many || least_bytes(cells) <= maximum_event_bytes;
    if (fits && event.seal(current_.at.epoch)) {
        current_.at.sequence = event.value().sequence;
        current_.at.revision = event.value().revision;
        return std::vector{std::move(event)};
    }
    // A delta too large for one event goes out as two, the latter half of its cells (or, with too
    // few cells, of its forgotten squares) after the rest, so a receiver applies the change without
    // a snapshot.
    auto whole = std::move(event.body_->value.delta);
    const auto latter_half = [](auto& squares) {
        const auto half = squares.size() / 2;
        auto latter =
            squares | std::views::drop(half) | std::views::as_rvalue
            | std::ranges::to<std::vector>();
        squares.resize(half);
        return latter;
    };
    auto rest = changes{};
    if (whole.cells.size() >= 2) {
        rest.cells = latter_half(whole.cells);
    } else if (whole.forgotten.size() >= 2) {
        rest.forgotten = latter_half(whole.forgotten);
    } else {
        return std::unexpected(error::resource_limit);
    }
    const auto at = current_.at;
    auto events = issue(std::move(whole), command, cause);
    auto after = events ? issue(std::move(rest), std::move(command), cause) : events;
    if (!after) {
        current_.at = at;
        return after;
    }
    std::ranges::move(*after, std::back_inserter(*events));
    return events;
}

auto event_stream::publish(publish_request request)
    -> std::expected<std::vector<public_event>, error> {
    if (request.decision == disclosure::withheld) { return std::vector<public_event>{}; }
    if (const auto valid = validate_boundary(request.next.interaction); !valid) {
        return std::unexpected(valid.error());
    }
    if (removes_value(current_.value.world, request.next.world)) {
        return std::unexpected(error::resync_required);
    }
    auto delta = [&] {
        ZoneScopedN("engine_client_diff");
        return diff(current().value, request.next);
    }();
    return publish_delta(
        {.delta = std::move(delta),
         .command = std::move(request.command),
         .cause = request.cause,
         .adopt = [&](state_value& value, const std::vector<public_event>& /*events*/) {
             value = std::move(request.next);
             return delta_request::rest{};
         }});
}

auto event_stream::publish_delta(delta_request request)
    -> std::expected<std::vector<public_event>, error> {
    // Every other cell and entity of the next state is one of the current state, which is valid.
    if ((request.cause && (*request.cause == 0 || *request.cause > current_.at.sequence))
        || !std::ranges::all_of(request.delta.cells, valid_cell)
        || !std::ranges::all_of(request.delta.entities, valid_entity)) {
        return std::unexpected(error::validation_failed);
    }
    auto events = issue(std::move(request.delta), std::move(request.command), request.cause);
    if (events && !events->empty()) {
        settle();
        rest_ = request.adopt(current_.value, *events);
    }
    return events;
}

auto event_stream::publish_message(message_request request) -> std::expected<public_event, error> {
    if (current_.at.sequence == std::numeric_limits<counter>::max()) {
        return std::unexpected(error::resource_limit);
    }
    auto event = public_event{{
        .sequence = current_.at.sequence + 1,
        .revision = current_.at.revision,
        .type = "message.logged",
        .command = std::move(request.command),
        .message = std::move(request.message),
    }};
    if (!valid_event(event.value())) { return std::unexpected(error::validation_failed); }
    if (!event.seal(current_.at.epoch)) { return std::unexpected(error::resource_limit); }
    current_.at.sequence = event.value().sequence;
    remember(current_.log, *event.value().message);
    return event;
}

auto event_stream::publish_presentation(presentation_request request)
    -> std::expected<public_event, error> {
    if (current_.at.sequence == std::numeric_limits<counter>::max()) {
        return std::unexpected(error::resource_limit);
    }
    auto event = public_event{{
        .sequence = current_.at.sequence + 1,
        .revision = current_.at.revision,
        .type = request.fact.type,
        .command = std::move(request.command),
        .presentation = std::move(request.fact),
    }};
    if (!valid_event(event.value())) { return std::unexpected(error::validation_failed); }
    if (!event.seal(current_.at.epoch)) { return std::unexpected(error::resource_limit); }
    current_.at.sequence = event.value().sequence;
    return event;
}

auto event_stream::rebase(state_value next) -> std::expected<void, error> {
    if (const auto valid = validate_state(next); !valid) { return valid; }
    if (current_.at.revision == std::numeric_limits<counter>::max()) {
        return std::unexpected(error::resource_limit);
    }
    rest_ = {};
    current_.value = std::move(next);
    ++current_.at.revision;
    return {};
}

auto apply_event(snapshot& receiver, const std::string& epoch, const public_event& event)
    -> std::expected<void, error> {
    const auto& value = event.value();
    if (!valid_event(value)) { return std::unexpected(error::resync_required); }
    if (epoch != receiver.at.epoch || receiver.at.sequence == std::numeric_limits<counter>::max()
        || value.sequence != receiver.at.sequence + 1
        || value.revision != receiver.at.revision + (value.delta.empty() ? 0 : 1)) {
        return std::unexpected(error::resync_required);
    }
    auto next = receiver.value;
    if (const auto applied = apply(next, value.delta); !applied) { return applied; }
    receiver.value = std::move(next);
    if (value.message) { remember(receiver.log, *value.message); }
    receiver.at.sequence = value.sequence;
    receiver.at.revision = value.revision;
    return {};
}
auto apply_batch(snapshot& receiver, const event_batch& batch) -> std::expected<void, error> {
    auto candidate = receiver;
    for (const auto& event : batch.events) {
        if (const auto applied = apply_event(candidate, batch.epoch, event); !applied) {
            return applied;
        }
    }
    receiver = std::move(candidate);
    return {};
}
} // namespace engine_client
