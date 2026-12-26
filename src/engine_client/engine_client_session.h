#pragma once

#include "engine_client/engine_client_event.h"
#include "engine_client/engine_client_wire.h"
#include "engine_client/message_feed.h"

#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace engine_client {

/// Something the connection must push at its next flush, in publication order.
struct resync_notice {
    std::string epoch = {};
    std::string reason = {};
    counter lost_after = 0;
};
struct event_push {
    std::string epoch = {};
    public_event event;
};
using push_item = std::variant<event_push, command_result, resync_notice>;

/// What one connection reads of the session's publications: every item posted after the reader
/// was opened, in order. A reader that is dropped stops receiving.
class push_reader {
public:
    /// Everything published since the last call; the connection decides what to send.
    auto take() -> std::vector<push_item>;

private:
    friend class session;
    std::shared_ptr<std::vector<push_item>> inbox_ = std::make_shared<std::vector<push_item>>();
};

/// World capture hook. Called on the game thread at every input boundary and returns
/// everything the avatar currently knows (coverage, cells, entities, avatar, environment).
/// The session diffs it against the previous capture; the hook never produces events and must
/// not change game state, RNG or memory. Unset means no world is known (menus).
using world_capture_fn = auto (*)() -> world_state;
/// A cheaper way to publish the world at a boundary than `world_capture_fn`, which captures all of
/// it. The session asks it first at every boundary after the first one.
class world_publisher {
public:
    virtual ~world_publisher() = default;
    /// Publishes to `stream` the change from its state to the world now. `boundary` gives the
    /// interaction and the command, and its world is empty. Returns the events, none when nothing
    /// changed. Returns nullopt when it cannot publish the change. The session then captures the
    /// whole world.
    virtual auto publish(event_stream& stream, const publish_request& boundary)
        -> std::optional<std::vector<public_event>> = 0;
};

/// What a step that did anything changes: where the avatar stands and the turn it is.
struct avatar_standing {
    std::optional<position> at = std::nullopt;
    std::string turn = {};
    auto operator<=>(const avatar_standing&) const = default;
};

/// Game-thread authority shared by connections. Reads and hello never reset its clock.
class session final: public command_authority {
public:
    session();
    auto epoch() const -> const std::string&;
    auto current_permissions() const -> command_permissions override;
    auto set_phase(std::string phase) -> void;
    auto set_world_capture(world_capture_fn capture) -> void;
    /// Asks `publisher` before the capture of `set_world_capture`, which stays the fallback.
    auto set_world_publisher(std::shared_ptr<world_publisher> publisher) -> void;
    /// Writes every publication to `path` as one JSON line: the events it published and the
    /// snapshot it left, `{published: {epoch, events}, snapshot: {header, parts}}`. An engine-side
    /// consumer that a client's reconstruction is compared with; costs a snapshot per publication.
    /// Throws when the file cannot be created.
    auto record_to(const std::string& path) -> void;
    /// World replacement interrupts the old receipt, queues `resync` and installs a new epoch.
    auto replace_world() -> void;
    /// Capture the live boundary and publish its change as one event. A step inside a running
    /// activity (`settles` false) is not an input boundary: the executing command stays open.
    auto publish_boundary(bool settles = true) -> std::expected<void, error>;
    /// Finishes what the last publication left to do, once its events are sent. Whoever reads the
    /// state before that waits for it instead.
    auto settle() const -> void;
    /// Atomic with respect to publication: the game thread is the only writer.
    auto current() const -> std::expected<snapshot, error>;
    /// The boundary last published, which the client has seen; `not_ready` before the first.
    auto boundary() const -> std::expected<boundary_state, error>;
    auto at() const -> std::optional<clock_point>;
    /// The avatar's standing in the state last published; empty before the first publication.
    auto standing() const -> avatar_standing;
    auto submit(command_request request) -> std::expected<receipt, error>;
    auto prepare_input(point screen_size) -> std::expected<game_client::input_command, error>;
    /// Return the core-validated event at the actual backend delivery seam.
    auto delivered(input_event fallback) -> input_event;
    auto interrupt(error reason) -> void;
    /// The game refused the command it carries out now, and its message log says why. The command
    /// ends as interrupted by `validation_failed` at the next input boundary, after the events of
    /// that boundary, so that the client can name it in its next command.
    auto refuse() -> void;
    auto has_received() const -> bool;
    auto result(const result_request& request) const -> std::expected<command_result, error>;
    /// A reader of what is published from now on. Every connection has its own.
    auto open_push() -> push_reader;

private:
    std::string epoch_;
    std::string phase_ = "starting";
    world_capture_fn world_capture_ = nullptr;
    std::shared_ptr<world_publisher> world_publisher_;
    std::unique_ptr<std::ofstream> recording_;
    std::vector<public_event> recorded_;
    std::unique_ptr<command_lifecycle> lifecycle_;
    std::optional<command_result> active_;
    std::optional<command_result> retired_;
    /// The game refused the executing command.
    bool refused_ = false;
    std::optional<command_request> input_;
    std::optional<input_event> validated_input_;
    std::optional<event_stream> stream_;
    std::vector<std::weak_ptr<std::vector<push_item>>> readers_;
    /// What the stream has already announced of the native message log.
    Messages::feed_cursor message_cursor_;
    auto post(push_item item) -> void;
    auto capture() const -> std::expected<state_value, error>;
    auto capture_interaction() const -> std::expected<boundary_state, error>;
    /// Writes the events posted since the last publication with the snapshot this one left.
    auto record() -> void;
    auto restart_epoch(std::string_view reason) -> void;
    auto refresh_result() -> void;
    auto publish_presentation(const std::optional<std::string>& command) -> void;
    auto publish_messages(const std::optional<std::string>& command) -> void;
};

auto process_session() -> session&;
/// Build string and loaded mod IDs for `bn.hello`.
auto describe_engine() -> engine_info;

} // namespace engine_client
