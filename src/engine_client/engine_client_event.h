#pragma once

#include "engine_client/boundary.h"
#include "engine_client/engine_client_presentation.h"
#include "engine_client/engine_client_state.h"
#include "game_client/loading_ui_client.h"

#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace engine_client {
class json_writer;

/// Everything a client reconstructs: the current boundary plus what the avatar knows.
struct state_value {
    boundary_state interaction;
    world_state world;
};
struct gone_entity {
    std::string id = {};
    std::string reason = "lost_sight";
    auto operator<=>(const gone_entity&) const = default;
};
/// The only state-bearing part of an event. Applied in member order (design 3.4):
/// coverage, view, cells, forgotten, entities, gone, then avatar/environment/route/interaction
/// replace.
struct changes {
    std::optional<bounds> coverage = std::nullopt;
    /// Replaces the clickable view.
    std::optional<bounds> view = std::nullopt;
    std::vector<cell> cells = {};
    std::vector<position> forgotten = {};
    std::vector<entity> entities = {};
    std::vector<gone_entity> gone = {};
    shared_value<avatar_value> avatar = std::nullopt;
    shared_value<environment_value> environment = std::nullopt;
    /// Replaces the whole route; empty clears it.
    std::optional<std::vector<position>> route = std::nullopt;
    std::optional<boundary_state> interaction = std::nullopt;
    /// The wire leaves out the `actions` of `interaction` when they equal the previous boundary's;
    /// a client keeps its own. Never set on a snapshot.
    bool actions_unchanged = false;
    /// The members of `avatar` that equal the previous avatar's and are not empty: the wire leaves
    /// them out and names them in `keep`, so a step does not resend the sidebar and the stats.
    std::vector<std::string> avatar_kept = {};
    auto empty() const -> bool;
};
/// The changes that turn `from` into `to`. A cell or entity that left perception is
/// republished (`remembered`) or listed as forgotten/gone, so nothing visible survives implicitly.
auto diff(const state_value& from, const state_value& to) -> changes;
/// `diff` without the cells of either state. Call it to compare the cells yourself.
auto diff_sections(const state_value& from, const state_value& to) -> changes;
/// Whether `to` lacks a coverage, view, avatar or environment that `from` has. Changes cannot
/// express that. Call `event_stream::rebase` to adopt such a state.
auto removes_value(const world_state& from, const world_state& to) -> bool;
/// Fails without partial effects when the changes do not fit `value` (unknown id, cell outside
/// the coverage, duplicate entry).
auto apply(state_value& value, const changes& delta) -> std::expected<void, error>;
auto same_state(const state_value& left, const state_value& right) -> bool;

/// `message.logged`: one line of the native message log. A repeat of the last line is published
/// again with the same `id` and a higher `count`, replacing the line the client shows.
struct message_value {
    counter id = 0;
    std::string text = {};
    /// Native message type name: good, bad, mixed, warning, info, neutral or debug.
    std::string kind = {};
    /// Native color name of the type for a new message.
    std::string color = {};
    counter count = 1;
    /// The game turn the line was logged on, or last repeated on.
    counter turn = 0;
    /// The line the way the native log prints it: `text`, with the native repeat suffix from
    /// `count` 2 on.
    std::string label = {};
};
enum class disclosure { withheld, publish };
struct event_value {
    counter sequence = 0;
    counter revision = 0;
    std::string type = {};
    std::optional<counter> cause = std::nullopt;
    std::optional<std::string> command = std::nullopt;
    changes delta = {};
    /// Present exactly for `message.logged`, which changes no state.
    std::optional<message_value> message = std::nullopt;
    /// Present exactly for the presentation types (`projectile.moved`, `explosion.*`,
    /// `combat_text.shown`), which change no state.
    std::optional<presentation_value> presentation = std::nullopt;
};
/// A value with read-only access after construction, which the copies of the event share.
class public_event {
public:
    explicit public_event(event_value value);
    auto value() const -> const event_value&;
    /// The event as the sole event of its own `bn.events` params, serialized once when it was
    /// published; empty for an event that never went through a stream.
    auto wire() const -> const std::string&;
    /// The event's own value inside `wire`, which a batch of several events takes as it is; empty
    /// with it.
    auto element() const -> std::string_view;

private:
    friend class event_stream;
    /// Serializes the event once for the wire; false when it would not fit a frame in the form any
    /// connection reads. Only an interaction change differs between forms: 0.2 adds the screen
    /// stack.
    auto seal(const std::string& epoch) -> bool;
    struct body {
        event_value value;
        std::string wire = {};
        /// Where the event's value begins in `wire`.
        std::size_t element_at = 0;
    };
    /// Only the stream that makes the event writes it, before anyone else holds it.
    std::shared_ptr<body> body_;
};
struct event_batch {
    std::string epoch = {};
    std::vector<public_event> events = {};
};
struct snapshot {
    clock_point at = {};
    state_value value = {};
    /// The newest `maximum_log_lines` message lines, oldest first. Not state: lines take no
    /// revision, but a receiver that applies the stream's `message.logged` events holds exactly
    /// this log, so a fresh subscribe equals it.
    std::vector<message_value> log = {};
};
/// Adds a line to a log: a repeat replaces the line with the same id, the oldest line falls off.
auto remember(std::vector<message_value>& log, const message_value& line) -> void;

struct message_request {
    message_value message = {};
    std::optional<std::string> command = std::nullopt;
};
struct presentation_request {
    presentation_value fact = {};
    std::optional<std::string> command = std::nullopt;
};
struct publish_request {
    disclosure decision = disclosure::publish;
    state_value next = {};
    std::optional<std::string> command = std::nullopt;
    std::optional<counter> cause = std::nullopt;
};
/// The changes that the caller found between the current state of a stream and its next state.
struct delta_request {
    changes delta = {};
    std::optional<std::string> command = std::nullopt;
    std::optional<counter> cause = std::nullopt;
    /// What is left to do to a state, if anything.
    using rest = std::function<auto(state_value&)->void>;
    /// Turns the current state into the next state. It gets the events that carry `delta`, and
    /// must leave the state that `apply` of `delta` gives a receiver. It may leave the cells of
    /// that state to the rest it returns, which runs before anyone reads them.
    std::function<auto(state_value&, const std::vector<public_event>&)->rest> adopt;
};
/// The one ordered stream of an epoch. A failed publication consumes no sequence, revision or ID
/// and leaves the state unchanged.
class event_stream {
public:
    static auto create(std::string epoch, state_value initial)
        -> std::expected<event_stream, error>;
    auto current() const -> const snapshot&;
    /// `current`, whose cells may still be those of a state before.
    auto current_but_cells() const -> const snapshot&;
    /// Finishes what the last publication left to do, which `current` does otherwise. For the
    /// time after its events are sent.
    auto settle() const -> void;
    /// Puts lines the game wrote before this stream existed into its log: a snapshot carries them,
    /// and they take no sequence, since no subscriber can have missed an event.
    auto seed_log(std::vector<message_value> lines) -> void;
    /// Nothing is published when the state did not change; a change too large for one event is
    /// published as several, in order, each naming some of its cells.
    /// `resync_required`: the state drops a coverage, avatar or environment, which no event
    /// can express; the caller rebases and tells subscribers to start over.
    auto publish(publish_request request) -> std::expected<std::vector<public_event>, error>;
    /// Publishes `request.delta` as `publish` of the next state would. Call it when the whole next
    /// state costs too much to build. `validation_failed`: a changed cell or entity is not valid.
    /// `request.adopt` runs only when events were published.
    /// Example: `stream.publish_delta({.delta = diff(stream.current().value, next), .adopt =
    /// [&](auto& value, auto&) { value = next; return delta_request::rest{}; }})` publishes `next`.
    auto publish_delta(delta_request request) -> std::expected<std::vector<public_event>, error>;
    /// A transient event: consumes a sequence, never a revision. resource_limit when it cannot fit
    /// a frame.
    auto publish_message(message_request request) -> std::expected<public_event, error>;
    /// A transient animation fact: consumes a sequence, never a revision.
    auto publish_presentation(presentation_request request) -> std::expected<public_event, error>;
    /// Engine-boundary recovery when an event cannot be encoded: adopt `next` and advance the
    /// revision only. Subscribers must be told `resync` and take a fresh snapshot.
    auto rebase(state_value next) -> std::expected<void, error>;

private:
    explicit event_stream(snapshot initial);
    /// The events of a delta, with their sequences and revisions taken; none when the delta is
    /// empty, and more than one when it does not fit one. The caller then adopts the state the
    /// delta leads to.
    auto issue(changes delta, std::optional<std::string> command, std::optional<counter> cause)
        -> std::expected<std::vector<public_event>, error>;
    mutable snapshot current_;
    mutable delta_request::rest rest_;
};

/// Transactional reconstruction. Epoch, gap, duplicate, revision or changes violations leave the
/// receiver unchanged; an invalid suffix applies no prefix.
auto apply_event(snapshot& receiver, const std::string& epoch, const public_event& event)
    -> std::expected<void, error>;
auto apply_batch(snapshot& receiver, const event_batch& batch) -> std::expected<void, error>;

/// `type` for a published change set, e.g. `cells.seen`.
auto classify(const changes& delta) -> std::string;

/// What the avatar knows inside a box of one level, as of `at`.
struct cells_page {
    clock_point at = {};
    std::vector<cell> cells = {};
    /// Squares of the box inside the loaded coverage that the avatar knows nothing about.
    std::vector<position> forgotten = {};
};
auto serialize_cells(const cells_page& page) -> std::string;
/// Whether the events written from now on name squares of the same facts as one cell. The
/// controller decides it for everyone, and begins a subscription with a snapshot, which names every
/// square.
auto set_alike_cells(bool joined) -> void;
/// The least bytes `cells` take in an event, found without writing them.
auto least_bytes(const std::vector<cell>& cells) -> std::size_t;

/// Params of `bn.events`, with the `stack` of each boundary an event carries.
auto serialize_events(const event_batch& batch) -> std::string;
/// `serialize_events` of a batch of `event` alone, when its stream wrote it already and nothing in
/// it is read from the open screens; empty otherwise.
auto written_batch(const public_event& event) -> std::string_view;
/// One event as it stands among the `events` of a batch.
auto serialize_event(const event_value& value) -> std::string;
auto serialize_event(json_writer& out, const event_value& value) -> void;
/// A snapshot as it goes on the wire: the `bn.subscribe` result, then one `bn.snapshot.part`
/// params value per part. Every piece fits maximum_inline_bytes; parts hold at most
/// cells_per_part cells and are split by size, so none is empty.
struct snapshot_wire {
    std::string header = {};
    std::vector<std::string> parts = {};
};
/// resource_limit when the header (entities, inventory) or a single cell cannot fit one piece.
auto serialize_snapshot(const snapshot& value) -> std::expected<snapshot_wire, error>;
/// Params of `bn.loading`: one loading step, or `done` once the screen is gone.
auto serialize_loading(const std::string& epoch, const game_client::loading_progress& progress)
    -> std::string;
auto serialize_resync(const std::string& epoch, std::string_view reason, counter lost_after)
    -> std::string;

} // namespace engine_client
