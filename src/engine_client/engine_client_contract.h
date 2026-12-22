#pragma once

#include "coordinates.h"
#include "engine_client/boundary.h"
#include "engine_client/engine_client_mode.h"
#include "engine_client/item_actions.h"
#include "engine_client/map_position.h"
#include "game_client/client_command.h"
#include "game_client/client_interaction.h"

#include <array>
#include <cstdint>
#include <deque>
#include <expected>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace engine_client::world {
struct item_stack;
} // namespace engine_client::world

namespace engine_client {

/// The version a hello may negotiate; it names the schema and the boundaries carry the `stack`.
inline constexpr auto contract_version = "0.3";
/// The same, but that a cell of an event may stand for several squares, which a client offers
/// beside it.
inline constexpr auto alike_cells_version = "0.3.1";
/// Screen-scoped invokes a controller may have waiting behind the running command.
inline constexpr auto maximum_queued_commands = std::size_t{8};
inline constexpr auto maximum_rows = std::size_t{200};
inline constexpr auto maximum_inline_bytes = std::size_t{262144};
/// The most bytes of rows one list puts on the wire, in the boundary and in a page of
/// `bn.interaction.choices`; `total` states the rest, which the client pages. The first row always
/// goes.
inline constexpr auto maximum_list_bytes = maximum_inline_bytes / 8;
/// Delivery credits a client may hold, each paying for one pushed `bn.events` or `bn.command`
/// frame.
inline constexpr auto maximum_credits = std::size_t{256};
/// The most frames per second a client may ask activity publication for; a display refreshes no
/// faster.
inline constexpr auto maximum_frame_rate = std::size_t{240};
/// What the engine keeps for a client that holds no credits: past either bound it drops all of it
/// and sends `bn.resync` instead.
inline constexpr auto maximum_held_frames = std::size_t{256};
inline constexpr auto maximum_held_bytes = std::size_t{1048576};
inline constexpr auto maximum_frame_bytes = std::size_t{1048576};
inline constexpr auto cells_per_part = std::size_t{512};
/// The newest message log lines a snapshot carries.
inline constexpr auto maximum_log_lines = std::size_t{100};
inline constexpr auto cells_per_query = std::size_t{4096};
inline constexpr auto maximum_safe_integer = std::uint64_t{9007199254740991};
inline constexpr auto maximum_id_bytes = std::size_t{256};

struct item_menu_request {
    std::string epoch = {};
    std::string boundary_id = {};
    std::string item_id = {};
};
/// Passive read of what the native item menu offers for the row `item_id`; nothing is done to it.
/// Rejected with `validation_failed` when there is no such row.
auto describe_item(const item_menu_request& request, const std::string& epoch)
    -> std::expected<std::vector<item_action>, error>;

struct cells_request {
    std::string epoch = {};
    position min;
    position max;
};

struct registered_action {
    std::string id = {};
};
/// Native semantic fields retain their exact semantics. `target` is absolute; the native
/// bounds and range checks apply after it is mapped into the bubble.
struct semantic_operation {
    game_client::interaction_command command;
    std::optional<position> target = std::nullopt;
};
/// A left click on an absolute map square, handled as in Tiles and curses: the first click plans
/// the native route (`world_state::route`), a second click on its end starts native auto-move.
struct travel_operation {
    position target;
    /// `left` is Tiles' SELECT; `right` is SEC_SELECT, which examines, closes, picks up or fires.
    std::string button = "left";
};
/// The native input that travels to `operation.target`: its click, or for a left click on a closed
/// door beside the avatar the move into it, which opens it. Nullopt when another dimension or
/// level, or a square outside the terrain window.
auto travel_click(const travel_operation& operation) -> std::optional<game_client::input_command>;
/// What a client does with a row of `avatar.ground` or `avatar.inventory`, as the native key for
/// it.
enum class item_verb : std::uint8_t {
    pickup,
    drop,
    wield,
    unwield,
    wear,
    take_off,
    /// Runs `item_operation::action_id`, one of the `item_actions` that are no verb.
    act
};
/// The names of `item_verb` in its order: `operation.kind` on the wire, and but for the last one
/// the entries of `inventory_entry::actions`.
inline constexpr auto item_verb_names = std::array<
    std::string_view, 7>{"pickup", "drop", "wield", "unwield", "wear", "take_off", "item_action"};
auto item_verb_named(std::string_view name) -> std::optional<item_verb>;
/// Runs `verb` on the row `item_id`. `count` is in the row's native units (charges of a charges
/// item, else items) and only a pickup or a drop takes more than one.
struct item_operation {
    item_verb verb = item_verb::pickup;
    std::string item_id = {};
    std::uint64_t count = 1;
    /// Set exactly for `item_verb::act`.
    std::string action_id = {};
};
/// The input that wakes the native read for an item or tile operation; the session hands the game
/// `item_operation_event` or `tile_operation_event` in its place.
auto item_operation_input() -> game_client::input_command;
/// The input the map view reads for an item operation and carries out (`game::handle_action`);
/// replay records and plays it back like any other input.
auto item_operation_event(const item_operation& operation) -> input_event;
/// The item operation `event` carries; nullopt for any other input.
auto item_operation_of(const input_event& event) -> std::optional<item_operation>;
/// The row `operation` names, with the items it stands for; nullopt when no such row offers the
/// verb and holds that much.
auto item_operation_stack(const item_operation& operation) -> std::optional<world::item_stack>;
/// Does `operation` with the native functions its keys use; false when its row is gone, no longer
/// offers the verb or holds less.
auto run_item_operation(const item_operation& operation) -> bool;
/// Whether the map view itself reads input, so that no prompt or screen holds part of the game.
auto map_reads_input() -> bool;
/// Takes one of the `tile_actions` of an absolute map square, as the native action on that square
/// does.
struct tile_operation {
    std::string action_id = {};
    position target;
};
/// The input the map view reads for a tile operation and carries out (`game::handle_action`);
/// replay records and plays it back like any other input. Nullopt when the square is outside the
/// terrain window.
auto tile_operation_event(const tile_operation& operation) -> std::optional<input_event>;
/// The tile operation `event` carries: its action id and the square in the bubble.
struct tile_command {
    std::string action_id = {};
    tripoint_bub_ms at;
};
auto tile_operation_of(const input_event& event) -> std::optional<tile_command>;
/// The arguments of a 0.2 invoke; `pos` is absolute.
struct invoke_args {
    std::optional<std::string> row = std::nullopt;
    std::optional<std::int64_t> count = std::nullopt;
    std::optional<std::string> text = std::nullopt;
    std::optional<position> pos = std::nullopt;
    std::optional<std::string> pane = std::nullopt;
};
/// The one 0.2 operation: an affordance of the top screen, by id. It also stands for an affordance
/// the screen runs itself, which reaches the screen's loop as a recorded `invoke` input.
struct invoke_operation {
    std::string affordance_id = {};
    invoke_args args = {};
};
/// What a command is conditional on: the boundary and its revision, or for an invoke whose
/// affordance's scope says so (`scope_of`), `screen_id` alone.
struct expectation {
    counter revision = 0;
    std::string boundary_id = {};
    /// Set: the command expects this screen on top of the stack, and `revision` and `boundary_id`
    /// are unused.
    std::optional<std::string> screen_id = std::nullopt;
};
/// A key an invoke stands for; never on the wire.
struct raw_input {
    game_client::input_command command = {};
};
using command_operation = std::variant<
    semantic_operation, registered_action, travel_operation, item_operation, tile_operation,
    mode_operation, invoke_operation, raw_input>;
struct command_request {
    std::string epoch = {};
    expectation expect = {};
    command_operation operation;
};
/// The native operation an invoke stands for at `state`: `unknown_affordance` when the top screen
/// offers no such affordance, `invalid_arguments` when `args` does not match its shape or names a
/// row the component does not hold, `not_ready` when readiness refuses it, `validation_failed` when
/// it is disabled. Pure; validation of the result against the live widget is the lifecycle's. An
/// affordance its screen runs itself resolves to the invoke.
auto resolve_invoke(const boundary_state& state, const invoke_operation& invoke)
    -> std::expected<command_operation, error>;
enum class command_stage { received, validated, executing, rejected, completed, interrupted };
auto stage_name(command_stage stage) -> std::string;
/// The player's words for `stage`, localized.
auto stage_text(command_stage stage) -> std::string;
struct command_result {
    std::string epoch = {};
    std::string command_id = {};
    command_stage stage = command_stage::received;
    std::optional<error> failure = std::nullopt;
    /// Why, localized, where the engine knows more than the error kind; empty otherwise.
    std::string message = {};
    /// Endpoint of the boundary that completed the command.
    std::optional<clock_point> at = std::nullopt;
};

struct command_permissions {
    bool accepts_interaction_commands = false;
    bool accepts_registered_actions = false;
};
/// Engine-session-owned policy, read on the game thread at validation time.
class command_authority {
public:
    virtual ~command_authority() = default;
    virtual auto current_permissions() const -> command_permissions = 0;
};

/// A waiting command that has become the running one.
struct promoted_command {
    command_result result;
    command_request request;
};

/// One outstanding command and one replaceable terminal result, not a history map; behind it wait
/// at most `maximum_queued_commands` screen-scoped invokes, each validated only when it runs.
class command_lifecycle {
public:
    command_lifecycle(std::string epoch, const command_authority& authority);
    auto submit(command_request request) -> std::expected<command_result, error>;
    /// A command is running and has not ended.
    auto busy() const -> bool;
    /// Queues a screen-scoped invoke behind the running command, with the receipt it will keep.
    /// `command_busy` for any other request or when the queue is full, `invalid_lifecycle` when no
    /// command is running (it is submitted instead).
    auto enqueue(command_request request) -> std::expected<command_result, error>;
    /// The oldest waiting command takes over once the running one has ended; nullopt otherwise.
    auto promote() -> std::optional<promoted_command>;
    /// Ends every waiting command as interrupted by `reason` and returns what became of each.
    auto drain(error reason) -> std::vector<command_result>;
    /// Pure native resolution, not callback invocation or execution.
    auto validate(const clock_point& at, const boundary_state& current, point screen_size)
        -> std::expected<input_event, error>;
    /// Call only when delivering the resolved input to the native widget.
    auto execution_started() -> std::expected<void, error>;
    /// Next *distinct* native input boundary; this is not long-activity completion.
    auto complete_at_boundary(const clock_point& at, const boundary_state& current)
        -> std::expected<void, error>;
    /// The reason is the result's `failure`; `stale_epoch` for a replaced world, `not_ready` for a
    /// closing connection, `validation_failed` for input the game refused.
    auto interrupt(error reason) -> std::expected<void, error>;
    auto result(const std::string& command_id) const -> std::expected<command_result, error>;

private:
    std::string epoch_ = {};
    const command_authority& authority_;
    counter next_command_ = 0;
    std::optional<command_request> request_ = std::nullopt;
    std::optional<command_result> result_ = std::nullopt;
    /// The boundary the command was validated at; it completes at the next distinct one.
    std::string boundary_ = {};
    std::deque<promoted_command> queue_ = {};
    /// The receipt of a request that passes the shape and limit checks, with its id taken.
    auto receive(const command_request& request) -> std::expected<command_result, error>;
};

/// The wire text of `value`. A byte that is not UTF-8, which game text may hold, becomes U+FFFD
/// instead of an error that would stop the engine.
auto to_wire(const nlohmann::ordered_json& value) -> std::string;
auto serialize_clock(const clock_point& at) -> std::string;
/// The boundary with the `stack` of its screens.
auto serialize_boundary(const boundary_state& state) -> std::string;
/// The `stack` member of `serialize_boundary`.
auto serialize_screens(const boundary_state& state) -> std::string;
/// The `overmap` value of the 0.2 schema: the squares, with the positions absolute.
auto serialize_overmap(const game_client::interaction_overmap& squares) -> std::string;
/// Params of `bn.command` and result of `bn.command.result`.
auto serialize_command_result(const command_result& value) -> std::string;

} // namespace engine_client
