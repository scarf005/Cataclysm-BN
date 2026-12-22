#pragma once

#include "engine_client/map_position.h"
#include "game_client/client_interaction.h"

#include <compare>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <string>
#include <vector>

struct input_event;

namespace engine_client {

using counter = std::uint64_t;

/// Stable machine-readable errors. Details from native resolvers are intentionally not exported.
enum class error {
    negotiation_failed,
    not_ready,
    stale_epoch,
    stale_revision,
    stale_boundary,
    validation_failed,
    command_busy,
    unknown_command,
    invalid_lifecycle,
    resync_required,
    resource_limit,
    read_only,
    /// 0.2: an invoke's arguments do not match its affordance's shape.
    invalid_arguments,
    /// 0.2: the boundary offers no affordance with the invoked id.
    unknown_affordance,
    /// 0.2: a command expecting a screen found another on top of the stack.
    stale_screen,
};
auto error_name(error value) -> std::string;
/// The error in words for a player, localized.
auto error_text(error value) -> std::string;

/// Invoke once for each new authoritative session/world/process, never on a read.
auto new_session_epoch() -> std::expected<std::string, error>;

/// `(epoch, sequence, revision)`: the state includes every event up to `sequence`.
struct clock_point {
    std::string epoch = {};
    counter sequence = 0;
    counter revision = 0;
    auto operator<=>(const clock_point&) const = default;
};

struct readiness {
    std::string phase = "starting";
    bool game_ready = false;
    bool accepts_interaction_commands = false;
    bool accepts_registered_actions = false;
};
struct action {
    std::string id = {};
    std::string name = {};
    /// Portable names of the single keys that run this action in the active input context.
    std::vector<std::string> keys = {};
    auto operator<=>(const action&) const = default;
};
/// Where the reality bubble sits in absolute coordinates. Native interaction positions are
/// bubble-relative; they become absolute only on the wire.
struct bubble_frame {
    std::string dim = {};
    int x = 0;
    int y = 0;
    /// The overmap is open: native squares are overmap terrain squares, already absolute.
    bool omt = false;
};
auto current_bubble_frame() -> bubble_frame;
/// Absolute square to bubble coordinates; nullopt in another dimension or when the result does
/// not fit the native int range.
auto to_bubble(const position& target, const bubble_frame& frame)
    -> std::optional<game_client::interaction_position>;

struct screen_view;
/// The wire text of the screens `of`.
struct written_screens {
    std::shared_ptr<const std::vector<screen_view>> of = nullptr;
    std::string text = {};
};
/// What the player may do at one native input boundary. The numeric native input_id stays internal.
struct boundary_state {
    std::string id = {};
    /// The session epoch the boundary belongs to; names the map screen.
    std::string epoch = {};
    readiness ready = {};
    std::vector<action> actions = {};
    std::optional<game_client::interaction_snapshot> interaction = std::nullopt;
    bubble_frame frame = {};
    /// The open screens as `capture_boundary` found them, so that what is published stays what the
    /// client saw. Null for a state not captured: serialization then reads the live screens.
    std::shared_ptr<const std::vector<screen_view>> stack = nullptr;
    /// The text `capture_boundary` measured, written again as it is while it is that of `stack`.
    std::shared_ptr<const written_screens> written = nullptr;
};
struct capture_options {
    std::string epoch = {};
    readiness ready = {};
};
/// The portable names of the single keyboard keys among `bindings`.
auto key_names(const std::vector<input_event>& bindings) -> std::vector<std::string>;
/// Only call at a stable native input boundary. Reads choices `[0, 200)`, fewer when the
/// value would exceed maximum_inline_bytes; the list's `total` always states the full count.
/// This does not publish anything.
auto capture_boundary(const capture_options& options) -> std::expected<boundary_state, error>;
/// The id the boundary has now, whatever was published last.
auto live_boundary_of(const std::string& epoch) -> std::string;
auto validate_boundary(const boundary_state& state) -> std::expected<void, error>;
auto same_boundary(const boundary_state& left, const boundary_state& right) -> bool;

/// A page of the rows of a `list` of the top screen.
struct choices_request {
    std::string epoch = {};
    std::string boundary_id = {};
    std::string component_id = {};
    std::size_t offset = 0;
    std::size_t limit = 100;
};
/// Which expectation an invoke of an affordance carries; the engine assigns it by the arguments.
enum class expect_scope { screen, boundary };
auto scope_name(expect_scope scope) -> std::string;

} // namespace engine_client
