#include "engine_client/engine_client_contract.h"

#include "action.h"
#include "activity_actor_definitions.h"
#include "avatar.h"
#include "avatar_action.h"
#include "catacharset.h"
#include "catalua/catalua_icallback_actor.h"
#include "character_martial_arts.h"
#include "engine_client/engine_client_component.h"
#include "engine_client/engine_client_state.h"
#include "engine_client/engine_client_world.h"
#include "engine_client/lua_attitude_record.h"
#include "engine_client/screen_lookup.h"
#include "engine_client/tile_description.h"
#include "game.h"
#include "game_client/client_input.h"
#include "game_client/client_interaction_validation.h"
#include "game_client/client_memory.h"
#include "input.h"
#include "item.h"
#include "item/stow_weapon.h"
#include "itype.h"
#include "map/map.h"
#include "math/rng_scope.h"
#include "messages.h"
#include "monster.h"
#include "pickup_token.h"
#include "player_activity.h"
#include "translations.h"
#include "utils/string_formatter.h"
#include "utils/string_to_double.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <limits>
#include <random>
#include <ranges>
#include <string_view>
#include <type_traits>
#include <utility>

namespace engine_client {
namespace {
static_assert(
    std::is_nothrow_move_constructible_v<command_request>
    && std::is_nothrow_move_assignable_v<command_request>);
static_assert(
    std::is_nothrow_move_constructible_v<command_result>
    && std::is_nothrow_move_assignable_v<command_result>);
static_assert(
    std::is_nothrow_constructible_v<std::expected<command_result, error>, command_result&&>);
static_assert(std::is_nothrow_constructible_v<std::expected<input_event, error>, input_event&&>);

/// The schema of the semantic inputs `item_operation_event` makes is this and the verb's name; no
/// screen has them.
constexpr auto item_schema = std::string_view{"item_operation:"};

auto terminal(const command_stage stage) -> bool {
    return stage == command_stage::rejected || stage == command_stage::completed
        || stage == command_stage::interrupted;
}
auto valid_id(const std::string& value) -> bool {
    return !value.empty() && value.size() <= maximum_id_bytes;
}
auto live_boundary_id(const std::string& epoch) -> std::string {
    return game_client::
        opaque_interaction_id("boundary", {epoch, std::to_string(game_client::current_input_id())});
}
auto validate_shape(const command_request& request) -> bool {
    const auto& expect = request.expect;
    // A screen expectation names no boundary.
    if (!valid_id(request.epoch)
        || !valid_id(expect.screen_id ? *expect.screen_id : expect.boundary_id)) {
        return false;
    }
    if (const auto invoke = std::get_if<invoke_operation>(&request.operation)) {
        return valid_id(invoke->affordance_id);
    }
    const auto semantic = std::get_if<semantic_operation>(&request.operation);
    if (semantic == nullptr) {
        if (const auto item = std::get_if<item_operation>(&request.operation)) {
            return valid_id(item->item_id) && item->count > 0 && item->count <= maximum_safe_integer
                && (item->verb != item_verb::act || valid_id(item->action_id));
        }
        if (const auto tile = std::get_if<tile_operation>(&request.operation)) {
            return valid_id(tile->action_id);
        }
        if (const auto mode = std::get_if<mode_operation>(&request.operation)) {
            return valid_id(mode->mode) && valid_id(mode->value);
        }
        const auto action = std::get_if<registered_action>(&request.operation);
        return action == nullptr || valid_id(action->id);
    }
    const auto& command = semantic->command;
    if (command.target_id.size() > maximum_id_bytes
        || (command.count && *command.count > maximum_safe_integer)) {
        return false;
    }
    switch (command.operation) {
        case game_client::interaction_operation::choose:
            return !command.target_id.empty() && command.value.empty() && !command.submit
                && !command.count && !command.position && !semantic->target;
        case game_client::interaction_operation::fill:
            return !command.target_id.empty() && command.submit.has_value() && !command.count
                && !command.position && !semantic->target;
        case game_client::interaction_operation::set_count:
            return !command.target_id.empty() && command.count.has_value() && command.value.empty()
                && !command.submit && !command.position && !semantic->target;
        case game_client::interaction_operation::set_target:
            return command.value.empty() && !command.submit && !command.count && !command.position
                && semantic->target;
        case game_client::interaction_operation::cancel:
            return command.target_id.empty() && command.value.empty() && !command.submit
                && !command.count && !command.position && !semantic->target;
        // A client invokes an affordance with `invoke_operation`; the lifecycle makes the event.
        case game_client::interaction_operation::invoke:
            return false;
    }
    return false;
}
} // namespace

auto error_name(const error value) -> std::string {
    switch (value) {
        case error::negotiation_failed:
            return "negotiation_failed";
        case error::not_ready:
            return "not_ready";
        case error::stale_epoch:
            return "stale_epoch";
        case error::stale_revision:
            return "stale_revision";
        case error::stale_boundary:
            return "stale_boundary";
        case error::validation_failed:
            return "validation_failed";
        case error::command_busy:
            return "command_busy";
        case error::unknown_command:
            return "unknown_command";
        case error::invalid_lifecycle:
            return "invalid_lifecycle";
        case error::resync_required:
            return "resync_required";
        case error::resource_limit:
            return "resource_limit";
        case error::read_only:
            return "read_only";
        case error::invalid_arguments:
            return "invalid_arguments";
        case error::unknown_affordance:
            return "unknown_affordance";
        case error::stale_screen:
            return "stale_screen";
    }
    return "validation_failed";
}
auto error_text(const error value) -> std::string {
    switch (value) {
        case error::negotiation_failed:
            return _("The protocol version is not supported.");
        case error::not_ready:
            return _("The game is not ready.");
        case error::stale_epoch:
            return _("The world changed.");
        case error::stale_revision:
        case error::stale_boundary:
            return _("The screen changed, try again.");
        case error::validation_failed:
            return _("Not possible here.");
        case error::command_busy:
            return _("Another command is still running.");
        case error::unknown_command:
            return _("Unknown command.");
        case error::invalid_lifecycle:
            return _("The command cannot run now.");
        case error::resync_required:
            return _("Resynchronizing with the game.");
        case error::resource_limit:
            return _("Too much data was requested.");
        case error::read_only:
            return _("This connection can only watch the game.");
        case error::invalid_arguments:
            return _("That needs other details.");
        case error::unknown_affordance:
            return _("That is not possible on this screen.");
        case error::stale_screen:
            return _("That screen has closed.");
    }
    return _("Not possible here.");
}
auto stage_name(const command_stage stage) -> std::string {
    switch (stage) {
        case command_stage::received:
            return "received";
        case command_stage::validated:
            return "validated";
        case command_stage::executing:
            return "executing";
        case command_stage::rejected:
            return "rejected";
        case command_stage::completed:
            return "completed";
        case command_stage::interrupted:
            return "interrupted";
    }
    return "interrupted";
}
auto stage_text(const command_stage stage) -> std::string {
    switch (stage) {
        case command_stage::received:
            //~ A command's stage: the game has it.
            return _("Received.");
        case command_stage::validated:
            //~ A command's stage: the game will carry it out.
            return _("Accepted.");
        case command_stage::executing:
            //~ A command's stage: the game is carrying it out.
            return _("Under way.");
        case command_stage::rejected:
            //~ A command's stage: the game did not carry it out.
            return _("Refused.");
        case command_stage::completed:
            //~ A command's stage: the game carried it out.
            return _("Done.");
        case command_stage::interrupted:
            //~ A command's stage: the game stopped it before it was done.
            return _("Interrupted.");
    }
    return _("Interrupted.");
}
auto new_session_epoch() -> std::expected<std::string, error> {
    try {
        auto entropy = std::random_device{};
        auto result = std::string{"epoch:"};
        constexpr auto digits = "0123456789abcdef";
        for ([[maybe_unused]] const auto part : std::views::iota(0, 4)) {
            const auto value = entropy();
            for (const auto shift : std::views::iota(0, 8)) {
                result += digits[(value >> (shift * 4)) & 15U];
            }
        }
        return result;
    } catch (const std::exception&) { return std::unexpected(error::resource_limit); }
}

auto current_bubble_frame() -> bubble_frame {
    if (game_client::active_input_context().category == "OVERMAP") { return {.omt = true}; }
    const auto origin = bub_to_abs(tripoint_bub_ms::zero());
    return {.dim = g->get_current_dimension_id().str(), .x = origin.x(), .y = origin.y()};
}

auto to_bubble(const position& target, const bubble_frame& frame)
    -> std::optional<game_client::interaction_position> {
    constexpr auto limits = std::numeric_limits<int>{};
    const auto x = std::int64_t{target.x} - frame.x;
    const auto y = std::int64_t{target.y} - frame.y;
    if (target.dim != frame.dim || x < limits.min() || x > limits.max() || y < limits.min()
        || y > limits.max()) {
        return std::nullopt;
    }
    return game_client::
        interaction_position{.x = static_cast<int>(x), .y = static_cast<int>(y), .z = target.z};
}

auto travel_click(const travel_operation& operation) -> std::optional<game_client::input_command> {
    const auto target = to_bubble(operation.target, current_bubble_frame());
    if (!target) { return std::nullopt; }
    const auto at = tripoint_bub_ms(target->x, target->y, target->z);
    // Checked first: a client may name any square, and only one the view shows can be reckoned
    // with.
    const auto cell = g->click_cell_of(at);
    if (!cell) { return std::nullopt; }
    const auto& you = get_avatar();
    const auto& here = get_map();
    const auto inside = !here.is_outside(you.bub_pos());
    const auto step = at - you.bub_pos();
    // The route planner takes no step into a closed door; native movement opens it, or says that it
    // is locked or that a rider opens nothing. Whether only riding keeps the avatar from opening it
    // is asked for the mount, which no ride holds back.
    if (operation.button == "left" && step.z() == 0
        && square_dist(at.xy().raw(), you.bub_pos().xy().raw()) == 1
        && (here.can_open_door(&you, at, inside) || here.ter(at)->has_flag("LOCKED")
            || (you.is_mounted() && here.impassable(at)
                && here.can_open_door(you.mounted_creature.get(), at, inside)))) {
        return game_client::input_command{
            .action = action_ident(get_movement_action_from_delta(step, iso_rotate::yes)),
            .input_id = game_client::current_input_id()};
    }
    return game_client::input_command{.mouse_position = *cell, .mouse_button = operation.button};
}

auto item_operation_input() -> game_client::input_command {
    return {.key = "TIMEOUT", .input_id = game_client::current_input_id()};
}

auto item_operation_event(const item_operation& operation) -> input_event {
    auto result = input_event{};
    result.type = input_event_t::interaction;
    result.interaction = game_client::interaction_event{
        .operation = game_client::interaction_operation::set_count,
        .schema_id = std::string(item_schema)
                   + std::string(item_verb_names[static_cast<std::size_t>(operation.verb)]),
        .target_id = operation.item_id,
        .value = operation.action_id,
        .count = operation.count,
    };
    return result;
}

auto item_verb_named(const std::string_view name) -> std::optional<item_verb> {
    const auto found = std::ranges::find(item_verb_names, name);
    if (found == item_verb_names.end()) { return std::nullopt; }
    return static_cast<item_verb>(found - item_verb_names.begin());
}

auto item_operation_of(const input_event& event) -> std::optional<item_operation> {
    const auto& semantic = event.interaction;
    if (!semantic || semantic->operation != game_client::interaction_operation::set_count
        || !semantic->count || !semantic->schema_id.starts_with(item_schema)) {
        return std::nullopt;
    }
    const auto verb = item_verb_named(
        std::string_view{semantic->schema_id}.substr(item_schema.size()));
    if (!verb) { return std::nullopt; }
    return item_operation{
        .verb = *verb,
        .item_id = semantic->target_id,
        .count = *semantic->count,
        .action_id = semantic->value};
}

namespace {
/// The row of the avatar's items or of those on its square that has the id `item_id`.
auto stack_named(const std::string& item_id) -> std::optional<world::item_stack> {
    auto stacks = world::item_stacks(get_map(), get_avatar());
    for (auto* rows : {&stacks.inventory, &stacks.ground}) {
        const auto row = std::ranges::find(*rows, item_id, [](const auto& stack) {
            return stack.row.id;
        });
        if (row != rows->end()) { return std::move(*row); }
    }
    return std::nullopt;
}
} // namespace

auto item_operation_stack(const item_operation& operation) -> std::optional<world::item_stack> {
    auto row = stack_named(operation.item_id);
    if (!row || operation.count > row->row.count.value_or(0)) { return std::nullopt; }
    const auto offered =
        operation.verb == item_verb::act
            ? can_run_item_action(*row, operation.action_id)
            : std::ranges::contains(
                  row->row.actions, item_verb_names[static_cast<std::size_t>(operation.verb)]);
    return offered ? std::move(row) : std::nullopt;
}

auto describe_item(const item_menu_request& request, const std::string& epoch)
    -> std::expected<std::vector<item_action>, error> {
    if (request.epoch != epoch) { return std::unexpected(error::stale_epoch); }
    if (request.boundary_id != live_boundary_id(epoch)) {
        return std::unexpected(error::stale_boundary);
    }
    const auto row = stack_named(request.item_id);
    if (!row) { return std::unexpected(error::validation_failed); }
    return item_actions(*row);
}

namespace {
/// As the wield key, but the weapon in hand goes into the inventory without a question when that
/// takes nothing to decide: a client's drop on the carried items has already said where to.
auto wield_or_store(avatar& you, item& thing) -> void {
    auto& held = you.primary_weapon();
    const auto unwields = you.is_wielding(thing);
    const auto draws = !unwields && thing.get_use("holster") && !thing.contents.empty();
    // The native action refuses, with its message, what may not be done.
    if (!you.is_armed() || !you.can_unwield(held).success() || !stores_without_choice(you, held)
        || (!unwields && !draws && !you.can_wield(thing).success())) {
        avatar_action::wield(thing);
        return;
    }
    // The native action would hear the new item's script only after the old one is put away.
    const auto* const script = thing.type->iwieldable_callbacks;
    if (!unwields && !draws && script != nullptr && !script->call_can_wield(you, thing)) { return; }
    if (!stow_weapon(you)) { return; }
    if (!unwields) {
        avatar_action::wield(thing);
    } else if (!you.martial_arts_data->selected_is_none()) {
        you.martial_arts_data->martialart_use_message(you);
    }
}
} // namespace

auto run_item_operation(const item_operation& operation) -> bool {
    const auto stack = item_operation_stack(operation);
    if (!stack) { return false; }
    auto& you = get_avatar();
    auto& first = *stack->items.front();
    const auto count = static_cast<int>(operation.count);
    switch (operation.verb) {
        case item_verb::drop: {
            // What is worn or wielded, with the refusals of the inventory's drop key; a charges
            // item in charges.
            if (stack->row.slot != "carried" || first.count_by_charges()) {
                you.drop_with_refusals(drop_location(first, count), you.bub_pos());
                break;
            }
            // Each item by itself: a count of the first would take its neighbours in the
            // inventory's stack, which may belong to another row.
            auto chosen = drop_locations{};
            for (auto* thing : stack->items | std::views::take(count)) {
                chosen.emplace_back(*thing, 1);
            }
            you.drop(chosen, you.bub_pos());
            break;
        }
        case item_verb::wield:
        case item_verb::unwield:
            wield_or_store(you, first);
            break;
        case item_verb::act:
            run_item_action(*stack, operation.action_id);
            break;
        case item_verb::wear:
            // The native wear menu takes nothing it would refuse into the inventory.
            if (const auto can = you.can_wear(first); !can.success()) {
                add_msg(m_info, "%s", can.c_str());
                break;
            }
            // Obtaining may hand back another item than the one asked for.
            you.wear_possessed(first.obtain(you));
            break;
        case item_verb::take_off:
            // The native menu offers nothing that may not come off, so no moves go into it.
            if (const auto can = you.can_takeoff(first); !can.success()) {
                add_msg(m_info, "%s", can.c_str());
                break;
            }
            avatar_action::takeoff(you, first);
            break;
        case item_verb::pickup: {
            // As the native pickup menu: the stack's items in order until `count` is taken, a
            // charges item in charges.
            auto items = std::vector<item*>{};
            auto quantities = std::vector<int>{};
            for (auto left = count; auto* thing : stack->items) {
                if (left <= 0) { break; }
                const auto taken = std::min(left, thing->count());
                items.push_back(thing);
                quantities.push_back(thing->count_by_charges() ? taken : 0);
                left -= taken;
            }
            auto targets = pickup::optimize_pickup(items, quantities);
            you.assign_activity(std::make_unique<player_activity>(
                std::make_unique<pickup_activity_actor>(targets, you.bub_pos())));
            break;
        }
    }
    return true;
}

auto map_reads_input() -> bool {
    // The direction chooser reads under the map's category; only the map view takes its actions.
    const auto input = game_client::active_input_context();
    return input.category == "DEFAULTMODE" && input.context != nullptr
        && std::ranges::contains(input.context->get_registered_actions_copy(), "inventory");
}

auto describe_tile(const describe_request& request, const std::string& epoch)
    -> std::expected<tile_description, error> {
    if (request.epoch != epoch) { return std::unexpected(error::stale_epoch); }
    if (request.boundary_id != live_boundary_id(epoch)) {
        return std::unexpected(error::stale_boundary);
    }
    const auto target = to_bubble(request.target, current_bubble_frame());
    const auto at = target ? tripoint_bub_ms(target->x, target->y, target->z) : tripoint_bub_ms();
    if (!target || !g->click_cell_of(at)) { return std::unexpected(error::validation_failed); }
    const auto read_only = lua_attitude_scope(lua_attitude_scope::use::recorded);
    auto actions = tile_actions(at);
    const auto chooses = click_chooses(at, actions);
    return tile_description{
        .parts = tile_parts(at),
        .actions = std::move(actions),
        .blocked = blocked_tile_actions(at),
        .click_chooses = chooses};
}

/// What a view without a structured interaction offers: the view's registered actions on the
/// composed screen, which a client is shown as it is drawn. The map itself is not a screen.
auto screen_interaction(const std::string& context)
    -> std::optional<game_client::interaction_snapshot> {
    if (context.empty() || context == "DEFAULTMODE") { return std::nullopt; }
    // A terminal that shows nothing is no screen.
    if (game_client::memory::snapshot().text.find_first_not_of(" \n") == std::string::npos) {
        return std::nullopt;
    }
    return game_client::interaction_snapshot{
        .schema_id = game_client::opaque_interaction_id("screen", {context}),
        .context = context,
        .kind = game_client::interaction_kind::custom,
        .structured = true,
        .actions_only = true,
    };
}

auto key_names(const std::vector<input_event>& bindings) -> std::vector<std::string> {
    return bindings | std::views::filter([](const auto& event) {
               return event.type == input_event_t::keyboard && event.sequence.size() == 1;
           })
         | std::views::transform([](const auto& event) {
               return inp_mngr.get_keyname(event.sequence.front(), event.type, true);
           })
         | std::ranges::to<std::vector>();
}

/// `key_names` of the actions of the last boundary, by their place. Most boundaries offer what the
/// one before did.
class offered_keys {
public:
    auto names(const std::size_t place, const std::vector<input_event>& bindings)
        -> const std::vector<std::string>& {
        if (place >= offers_.size()) { offers_.resize(place + 1); }
        auto& offer = offers_[place];
        if (offer.bindings != bindings) {
            offer = {.bindings = bindings, .names = key_names(bindings)};
        }
        return offer.names;
    }

private:
    struct offer {
        std::vector<input_event> bindings = {};
        std::vector<std::string> names = {};
    };
    std::vector<offer> offers_;
};

auto capture_boundary(const capture_options& options) -> std::expected<boundary_state, error> {
    if (options.epoch.empty()) { return std::unexpected(error::resource_limit); }
    // What a client is shown takes nothing from the random numbers of the game, as with a redraw.
    const auto scope = rng_scope(rng_gfx_engine());
    auto result = boundary_state{};
    result.ready = options.ready;
    result.id = live_boundary_id(options.epoch);
    result.epoch = options.epoch;
    result.frame = current_bubble_frame();
    static auto offered = offered_keys{};
    game_client::for_each_input_action([&](game_client::input_action_view entry) {
        // A key the screen would refuse is not offered, so a client does not send it.
        const auto taken = [&](const auto& event) {
            return game_client::takes_key(entry.id, event);
        };
        auto keys =
            std::ranges::all_of(entry.bindings, taken)
                ? offered.names(result.actions.size(), entry.bindings)
                : key_names(
                      entry.bindings | std::views::filter(taken) | std::ranges::to<std::vector>());
        result.actions.push_back(
            {.id = std::move(entry.id), .name = std::move(entry.name), .keys = std::move(keys)});
    });
    const auto open_screens = [&]() {
        return std::make_shared<const std::vector<screen_view>>(interaction_stack(result));
    };
    // A value over the byte bound keeps fewer rows; the list's `total` still states the full count.
    for (auto limit = maximum_rows; limit > 0; limit /= 2) {
        auto interaction = game_client::current_interaction({.offset = 0, .limit = limit});
        if (!interaction.structured) {
            // A view with no structured interaction still shows its composed screen to the client.
            result.interaction = screen_interaction(
                std::string(game_client::active_input_context().category));
            result.stack = open_screens();
            break;
        }
        result.interaction = std::move(interaction);
        result.stack = open_screens();
        result.written = std::make_shared<const written_screens>(
            written_screens{.of = result.stack, .text = serialize_screens(result)});
        if (serialize_boundary(result).size() <= maximum_inline_bytes) { break; }
        if (limit == 1) { return std::unexpected(error::resource_limit); }
    }
    if (const auto valid = validate_boundary(result); !valid) {
        return std::unexpected(valid.error());
    }
    return result;
}
auto live_boundary_of(const std::string& epoch) -> std::string { return live_boundary_id(epoch); }
auto validate_boundary(const boundary_state& state) -> std::expected<void, error> {
    constexpr auto phases = std::
        array{"starting", "menu", "loading", "waiting_for_input", "executing", "shutting_down"};
    if (std::ranges::find(phases, state.ready.phase) == phases.end() || !valid_id(state.id)
        || !std::ranges::all_of(state.actions, [](const auto& entry) {
               return valid_id(entry.id);
           })) {
        return std::unexpected(error::validation_failed);
    }
    if (!state.interaction) { return {}; }
    const auto& value = *state.interaction;
    if (value.choice_total > maximum_safe_integer || value.choices.size() > maximum_rows) {
        return std::unexpected(error::resource_limit);
    }
    if (!value.structured || !valid_id(value.schema_id) || value.choice_offset != 0
        || value.choices.size() > value.choice_total) {
        return std::unexpected(error::validation_failed);
    }
    for (const auto& choice : value.choices) {
        if (!valid_id(choice.id)) { return std::unexpected(error::validation_failed); }
        if (choice.editor
            && (!valid_id(choice.editor->type)
                || !std::ranges::all_of(choice.editor->values, [](const auto& entry) {
                       return valid_id(entry.id);
                   }))) {
            return std::unexpected(error::validation_failed);
        }
        if ((choice.available_count && *choice.available_count > maximum_safe_integer)
            || (choice.selected_count && *choice.selected_count > maximum_safe_integer)
            || (choice.minimum_count && *choice.minimum_count > maximum_safe_integer)) {
            return std::unexpected(error::resource_limit);
        }
    }
    if ((value.field
         && (!valid_id(value.field->id)
             || (value.field->type != "text" && value.field->type != "integer"
                 && value.field->type != "key")))
        || (value.target && !std::ranges::all_of(value.target->candidates, [](const auto& entry) {
                return valid_id(entry.id);
            }))) {
        return std::unexpected(error::validation_failed);
    }
    return {};
}
auto same_boundary(const boundary_state& left, const boundary_state& right) -> bool {
    // Every input has its own boundary, so most differ here without writing out both screens.
    if (left.id != right.id) { return false; }
    // The open screens are part of what a client reads: a change of theirs alone is a change.
    return serialize_boundary(left) == serialize_boundary(right);
}
auto square_id(const grid_point at) -> std::string {
    return "square:" + std::to_string(at.x) + "," + std::to_string(at.y);
}

auto blank_square(const grid_body& body, const grid_cell& cell) -> bool {
    if (!body.blank) { return false; }
    auto blank = *body.blank;
    blank.at = cell.at;
    blank.id = cell.id;
    return blank == cell;
}

auto cell_of(const grid_body& body, const std::string_view row) -> const grid_cell* {
    const auto named = std::ranges::find(body.cells, row, &grid_cell::id);
    if (named != body.cells.end()) { return &*named; }
    // Only a grid that leaves squares to its blank cell names them by place.
    if (!body.blank || !row.starts_with("square:")) { return nullptr; }
    const auto at = row.substr(std::string_view("square:").size());
    const auto comma = at.find(',');
    auto square = grid_point{};
    const auto read = [&](const std::string_view text, int& value) {
        const auto [end, failed] = std::from_chars(text.data(), text.data() + text.size(), value);
        return failed == std::errc{} && end == text.data() + text.size();
    };
    if (comma == std::string_view::npos || !read(at.substr(0, comma), square.x)
        || !read(at.substr(comma + 1), square.y)) {
        return nullptr;
    }
    const auto found = std::ranges::find(body.cells, square, &grid_cell::at);
    return found == body.cells.end() ? nullptr : &*found;
}

namespace {
/// Whether the form field offers the value: a bool or select only its values, a number whole digits
/// (an integer) or a decimal within its bounds, a text within its length.
auto offers(const form_field& field, const std::string& value) -> bool {
    if (field.type == "bool") { return value == "true" || value == "false"; }
    if (field.type == "select") {
        return std::ranges::contains(field.options, value, &form_option::id);
    }
    if (field.type == "integer" || field.type == "float") {
        auto number = std::optional<double>{};
        if (field.type == "float") {
            number = string_utils::string_to_double(value);
        } else {
            auto whole = 0LL;
            const auto* const end = value.data() + value.size();
            const auto result = std::from_chars(value.data(), end, whole);
            if (result.ec == std::errc{} && result.ptr == end) {
                number = static_cast<double>(whole);
            }
        }
        return number && std::isfinite(*number) && (!field.min || *number >= *field.min)
            && (!field.max || *number <= *field.max);
    }
    // A text is as long as the cells it fills: a letter with its combining marks is one, a wide
    // letter two.
    return field.max_length < 0 || utf8_width(value) <= field.max_length;
}

/// What `field` takes, as the sentence that turns away a value it does not.
auto takes(const form_field& field) -> std::string {
    // A label that leads into its value, such as "Name:", names the field without the colon.
    const auto name = field.label.substr(0, field.label.find_last_not_of(": ") + 1);
    const auto number = [&](const double value) {
        return field.type == "integer"
                 ? std::to_string(std::llround(value))
                 : string_format("%g", value);
    };
    if (field.type == "integer" || field.type == "float") {
        if (field.min && field.max) {
            return field.type == "integer"
                     ?
                     //~ A form field turns away a value: %1$s is the field's name, %2$s and %3$s
                     // its bounds.
                       string_format(_("%1$s takes a whole number from %2$s to %3$s."), name,
                                     number(*field.min), number(*field.max))
                     :
                     //~ A form field turns away a value: %1$s is the field's name, %2$s and %3$s
                     // its bounds.
                       string_format(_("%1$s takes a number from %2$s to %3$s."), name,
                                     number(*field.min), number(*field.max));
        }
        if (field.min) {
            return field.type == "integer"
                     ?
                     //~ A form field turns away a value: %1$s is the field's name, %2$s its least
                     // value.
                       string_format(_("%1$s takes a whole number of at least %2$s."), name,
                                     number(*field.min))
                     :
                     //~ A form field turns away a value: %1$s is the field's name, %2$s its least
                     // value.
                       string_format(
                           _("%1$s takes a number of at least %2$s."), name, number(*field.min));
        }
        if (field.max) {
            return field.type == "integer"
                     ?
                     //~ A form field turns away a value: %1$s is the field's name, %2$s its
                     // greatest value.
                       string_format(_("%1$s takes a whole number of at most %2$s."), name,
                                     number(*field.max))
                     :
                     //~ A form field turns away a value: %1$s is the field's name, %2$s its
                     // greatest value.
                       string_format(
                           _("%1$s takes a number of at most %2$s."), name, number(*field.max));
        }
        return field.type == "integer"
                 ?
                 //~ A form field turns away a value: %s is the field's name.
                   string_format(_("%s takes a whole number."), name)
                 :
                 //~ A form field turns away a value: %s is the field's name.
                   string_format(_("%s takes a number."), name);
    }
    if (field.type == "bool" || field.type == "select") {
        //~ A form field turns away a value: %s is the field's name.
        return string_format(_("%s takes one of its choices."), name);
    }
    //~ A form field turns away a text: %1$s is the field's name, %2$d how many characters it takes
    // at most.
    return string_format(
        vgettext("%1$s takes at most %2$d character.", "%1$s takes at most %2$d characters.",
                 field.max_length),
        name, field.max_length);
}

/// Why the prompt that is open does not take the text, or nothing if its length is not the reason.
auto too_long(
    const game_client::interaction_snapshot& prompt, const game_client::interaction_command& given)
    -> std::string {
    if (given.operation != game_client::interaction_operation::fill || !prompt.field
        || prompt.field->id != given.target_id || prompt.field->type == "key"
        || prompt.field->max_length <= 0) {
        return {};
    }
    const auto width = utf8_width(given.value);
    if (width <= prompt.field->max_length) { return {}; }
    //~ A prompt turns away a text: %1$d is how many columns it fills, %2$d how many fit.
    return string_format(
        _("The text is too long: it fills %1$d columns, and %2$d fit.  A wide letter fills two."),
        width, prompt.field->max_length);
}

/// The field of the form `shape` names by row whose value `args` gives and it does not take;
/// nullptr when there is none.
auto refused_field(const screen_view& view, const arg_shape& shape, const invoke_args& args)
    -> const form_field* {
    if (!shape.text || !shape.row || !shape.text->field_id.empty() || !args.text || !args.row) {
        return nullptr;
    }
    const auto* const form = body_in<form_body>(view, shape.row->component_id);
    if (form == nullptr) { return nullptr; }
    const auto field = std::ranges::find(form->fields, *args.row, &form_field::id);
    return field == form->fields.end() || offers(*field, *args.text) ? nullptr : &*field;
}

struct resolve_options {
    const boundary_state& state;
    const screen_view& top;
    const affordance& found;
    const invoke_args& args;
};
/// Every member of the shape is supplied and no other; named rows are rows of their component.
auto matches_shape(const resolve_options& opts) -> bool {
    const auto& view = opts.top;
    const auto& shape = opts.found.args;
    const auto& args = opts.args;
    const auto& frame = opts.state.frame;
    const auto present = [](const auto& wanted, const auto& given) {
        return wanted.has_value() == given.has_value();
    };
    if (!present(shape.row, args.row) || !present(shape.count, args.count)
        || !present(shape.text, args.text) || !present(shape.pos, args.pos)
        || !present(shape.pane, args.pane)) {
        return false;
    }
    // The avatar's rows and a paged list's unread rows are checked natively.
    const auto holds = [&](const std::string& component_id, const std::string& row) {
        if (component_id == ground_rows || component_id == inventory_rows) { return true; }
        const auto* const found = part_of(view, component_id);
        if (found == nullptr) { return false; }
        const auto ids = row_ids(*found);
        // A grid's square is named by its position too, as the wire lists no cell for a blank one.
        const auto* const grid = std::get_if<grid_body>(&found->body);
        const auto* const cell = grid ? cell_of(*grid, row) : nullptr;
        return !ids || std::ranges::contains(*ids, row) || (cell && cell->enabled);
    };
    if (shape.row && (!valid_id(*args.row) || !holds(shape.row->component_id, *args.row))) {
        return false;
    }
    if (shape.count
        && ((shape.count->min && *args.count < *shape.count->min)
            || (shape.count->max && *args.count > *shape.count->max))) {
        return false;
    }
    if (shape.text && args.text->size() > maximum_inline_bytes) { return false; }
    // The text for the field a form names by row is a value that field offers.
    if (refused_field(view, shape, args) != nullptr) { return false; }
    if (shape.pane) {
        const auto* const parent = part_of(view, shape.pane->component_id);
        if (parent == nullptr || !find_component(*parent, *args.pane)) { return false; }
    }
    if (shape.pos && !shape.pos->component_id.empty()) {
        const auto* const body = body_in<map_body>(view, shape.pos->component_id);
        const auto at = to_bubble(*args.pos, frame);
        if (body == nullptr || !body->target || !at
            || !game_client::target_bounds_contain(*body->target, *at)) {
            return false;
        }
    }
    return true;
}
auto semantic_of(const game_client::interaction_operation kind) -> semantic_operation {
    return {.command = {.operation = kind}};
}

/// The native operation the invoke of an offered affordance stands for.
/// The id the native command names for `row` of `component_id`: a row the screen lists by another
/// identity answers with its native id, and a row off the page is looked up in the whole native
/// list.
auto native_row(const screen_view& top, const std::string& component_id, const std::string& row_id)
    -> std::string {
    const auto* const body = body_in<list_body>(top, component_id);
    if (body == nullptr) { return row_id; }
    const auto entry = std::ranges::find(body->rows, row_id, &row::id);
    if (entry == body->rows.end()) { return shown_row_native_id(row_id).value_or(row_id); }
    return entry->native_id.empty() ? row_id : entry->native_id;
}
auto resolve_affordance(const resolve_options& opts) -> std::expected<command_operation, error> {
    const auto& state = opts.state;
    const auto& found = opts.found;
    const auto& args = opts.args;
    if (!matches_shape(opts)) { return std::unexpected(error::invalid_arguments); }
    // Readiness gates as in the 0.1 lifecycle; `enabled` is the screen's own availability.
    const auto registered =
        found.runs == invoke_kind::action || found.runs == invoke_kind::travel
        || found.runs == invoke_kind::context || found.runs == invoke_kind::pickup
        || found.runs == invoke_kind::drop || found.runs == invoke_kind::key;
    if (!(registered ? state.ready.accepts_registered_actions
                     : state.ready.accepts_interaction_commands)) {
        return std::unexpected(error::not_ready);
    }
    if (!found.enabled) { return std::unexpected(error::validation_failed); }
    using game_client::interaction_operation;
    switch (found.runs) {
        case invoke_kind::choose: {
            auto result = semantic_of(interaction_operation::choose);
            result.command.target_id =
                args.row ? native_row(opts.top, found.args.row->component_id, *args.row)
                         : found.target;
            return result;
        }
        case invoke_kind::fill:
        case invoke_kind::submit: {
            auto result = semantic_of(interaction_operation::fill);
            const auto& field = found.args.text->field_id;
            result.command.target_id =
                field.empty()
                    ? native_row(opts.top, found.args.row->component_id, *args.row)
                    : field;
            result.command.value = *args.text;
            result.command.submit = found.runs == invoke_kind::submit;
            return result;
        }
        case invoke_kind::set_count: {
            auto result = semantic_of(interaction_operation::set_count);
            result.command.target_id =
                native_row(opts.top, found.args.row->component_id, *args.row);
            result.command.count = static_cast<std::uint64_t>(*args.count);
            return result;
        }
        case invoke_kind::cancel:
            return semantic_of(interaction_operation::cancel);
        case invoke_kind::action:
            return registered_action{.id = found.target};
        case invoke_kind::travel:
        case invoke_kind::context:
            return travel_operation{
                .target = *args.pos,
                .button = found.runs == invoke_kind::travel ? "left" : "right"};
        case invoke_kind::pickup:
        case invoke_kind::drop:
            return item_operation{
                .verb = found.runs == invoke_kind::drop ? item_verb::drop : item_verb::pickup,
                .item_id = *args.row,
                .count = static_cast<std::uint64_t>(*args.count)};
        case invoke_kind::screen: {
            auto named = args;
            // A screen reads the id of the cell at a grid square a client names by its position.
            if (named.row) {
                const auto* const grid = body_in<grid_body>(opts.top, found.args.row->component_id);
                const auto* const cell = grid ? cell_of(*grid, *named.row) : nullptr;
                if (cell) { named.row = cell->id; }
            }
            return invoke_operation{.affordance_id = found.id, .args = std::move(named)};
        }
        case invoke_kind::key: {
            // One character is typed text; anything longer is a key's name, such as `RETURN`.
            auto command = game_client::input_command{};
            (utf8_wrapper(*args.text).length() == 1 ? command.text : command.key) = *args.text;
            return raw_input{.command = std::move(command)};
        }
    }
    return std::unexpected(error::unknown_affordance);
}

/// The invoke's arguments as the screen's loop reads them, with the position in the bubble; nullopt
/// when the position is in another dimension or outside the native range.
auto arguments_of(const invoke_args& args, const bubble_frame& frame)
    -> std::optional<game_client::interaction_arguments> {
    auto result = game_client::interaction_arguments{
        .row = args.row, .count = args.count, .text = args.text, .pane = args.pane};
    if (args.pos) {
        result.position = to_bubble(*args.pos, frame);
        if (!result.position) { return std::nullopt; }
    }
    return result;
}

/// The affordance `id` of `top`, or `not_ready` before the game offers anything, as in 0.1.
auto offered(const boundary_state& state, const screen_view& top, const std::string& id)
    -> std::expected<const affordance*, error> {
    const auto found = std::ranges::find(top.affordances, id, &affordance::id);
    if (found != top.affordances.end()) { return &*found; }
    const auto offers =
        state.ready.accepts_interaction_commands || state.ready.accepts_registered_actions;
    return std::unexpected(offers ? error::unknown_affordance : error::not_ready);
}
} // namespace

auto scope_name(const expect_scope scope) -> std::string {
    return scope == expect_scope::screen ? "screen" : "boundary";
}

auto resolve_invoke(const boundary_state& state, const invoke_operation& invoke)
    -> std::expected<command_operation, error> {
    const auto top = shown_top(state);
    const auto found = offered(state, *top, invoke.affordance_id);
    if (!found) { return std::unexpected(found.error()); }
    return resolve_affordance({.state = state, .top = *top, .found = **found, .args = invoke.args});
}

command_lifecycle::command_lifecycle(std::string epoch, const command_authority& authority)
    : epoch_(std::move(epoch)),
      authority_(authority) {}

auto command_lifecycle::receive(const command_request& request)
    -> std::expected<command_result, error> {
    if (const auto semantic = std::get_if<semantic_operation>(&request.operation);
        semantic && semantic->command.value.size() > maximum_inline_bytes) {
        return std::unexpected(error::resource_limit);
    }
    if (!validate_shape(request)) { return std::unexpected(error::validation_failed); }
    if (next_command_ == std::numeric_limits<counter>::max() || !valid_id(epoch_)) {
        return std::unexpected(error::resource_limit);
    }
    ++next_command_;
    return command_result{
        .epoch = epoch_,
        .command_id =
            game_client::opaque_interaction_id("command", {epoch_, std::to_string(next_command_)}),
    };
}
auto command_lifecycle::busy() const -> bool { return result_ && !terminal(result_->stage); }
auto command_lifecycle::submit(command_request request) -> std::expected<command_result, error> {
    if (busy()) { return std::unexpected(error::command_busy); }
    auto received = receive(request);
    if (!received) { return received; }
    request_ = std::move(request);
    result_ = *received;
    return received;
}
auto command_lifecycle::enqueue(command_request request) -> std::expected<command_result, error> {
    if (!busy()) { return std::unexpected(error::invalid_lifecycle); }
    // Only a screen expectation can outlive the boundary it was made at.
    if (!std::holds_alternative<invoke_operation>(request.operation) || !request.expect.screen_id
        || queue_.size() >= maximum_queued_commands) {
        return std::unexpected(error::command_busy);
    }
    auto received = receive(request);
    if (!received) { return received; }
    queue_.push_back({.result = *received, .request = std::move(request)});
    return received;
}
auto command_lifecycle::promote() -> std::optional<promoted_command> {
    if (busy() || queue_.empty()) { return std::nullopt; }
    auto next = std::move(queue_.front());
    queue_.pop_front();
    request_ = next.request;
    result_ = next.result;
    return next;
}
auto command_lifecycle::drain(const error reason) -> std::vector<command_result> {
    auto ended = std::vector<command_result>{};
    for (auto& entry : std::exchange(queue_, {})) {
        entry.result.stage = command_stage::interrupted;
        entry.result.failure = reason;
        ended.push_back(std::move(entry.result));
    }
    return ended;
}
auto command_lifecycle::validate(
    const clock_point& at, const boundary_state& current, const point screen_size)
    -> std::expected<input_event, error> {
    if (!result_ || result_->stage != command_stage::received) {
        return std::unexpected(error::invalid_lifecycle);
    }
    const auto reject =
        [&](const error reason, std::string message = {}) -> std::expected<input_event, error> {
        result_->stage = command_stage::rejected;
        result_->failure = reason;
        result_->message = std::move(message);
        request_.reset();
        return std::unexpected(reason);
    };
    const auto& request = *request_;
    if (request.epoch != epoch_ || at.epoch != epoch_) { return reject(error::stale_epoch); }
    const auto& expect = request.expect;
    // The native operation to run: the request's own, or the one an invoke resolves to.
    auto operation = request.operation;
    const auto* const invoke = std::get_if<invoke_operation>(&request.operation);
    if (expect.screen_id && !invoke) { return reject(error::invalid_arguments); }
    const auto top = invoke ? shown_top(current) : nullptr;
    // A screen expectation holds while its screen is on top, however the boundary has moved since.
    if (expect.screen_id) {
        if (*expect.screen_id != top->screen_id) { return reject(error::stale_screen); }
    } else {
        if (expect.revision != at.revision) { return reject(error::stale_revision); }
        if (expect.boundary_id != current.id || current.id != live_boundary_id(epoch_)) {
            return reject(error::stale_boundary);
        }
    }
    if (invoke) {
        const auto found = offered(current, *top, invoke->affordance_id);
        if (!found) { return reject(found.error()); }
        if ((scope_of(**found) == expect_scope::screen) != expect.screen_id.has_value()) {
            return reject(error::invalid_arguments);
        }
        auto native = resolve_affordance(
            {.state = current, .top = *top, .found = **found, .args = invoke->args});
        if (!native) {
            // A value a form field does not take is turned away with what the field takes.
            const auto* const field =
                native.error() == error::invalid_arguments
                    ? refused_field(*top, (*found)->args, invoke->args)
                    : nullptr;
            return reject(native.error(), field ? takes(*field) : std::string{});
        }
        operation = std::move(*native);
    }
    const auto permissions = authority_.current_permissions();
    // The map takes these while it reads input, and all but travel while the avatar lives.
    const auto map_takes = [&](const bool alive) {
        return permissions.accepts_registered_actions && map_reads_input()
            && (!alive || !get_avatar().is_dead_state());
    };
    auto resolved = std::expected<input_event, std::string>{input_event{}};
    if (const auto semantic = std::get_if<semantic_operation>(&operation)) {
        if (!permissions.accepts_interaction_commands || !current.interaction) {
            return reject(error::not_ready);
        }
        auto command = semantic->command;
        command.input_id = game_client::current_input_id();
        // A client names a row by the id the screen shows. An invoke has already resolved it.
        if (!top
            && (command.operation == game_client::interaction_operation::choose
                || command.operation == game_client::interaction_operation::set_count)) {
            auto native = shown_row_native_id(command.target_id);
            if (!native) { return reject(error::validation_failed); }
            command.target_id = std::move(*native);
        }
        if (semantic->target) {
            // Absolute target to the live bubble; the native bounds and range still decide.
            command.position = to_bubble(*semantic->target, current_bubble_frame());
            if (!command.position) { return reject(error::validation_failed); }
        }
        auto checked = game_client::resolve_checked_interaction({
            .command = command,
            .target_space =
                semantic->target
                    ? std::optional<
                          std::string_view>{current_bubble_frame().omt ? "omt" : "bubble_ms"}
                    : std::nullopt,
        });
        if (!checked) {
            return reject(
                checked.error().kind == game_client::interaction_rejection::stale_boundary
                    ? error::stale_boundary
                    : error::validation_failed,
                too_long(*current.interaction, command));
        }
        resolved->type = input_event_t::interaction;
        resolved->interaction = std::move(*checked);
    } else if (const auto travel = std::get_if<travel_operation>(&operation)) {
        if (!map_takes(false)) { return reject(error::not_ready); }
        const auto click = travel_click(*travel);
        if (!click) {
            return reject(
                error::validation_failed,
                _("Travel rejected: that square is outside the map window the engine can resolve."));
        }
        resolved = game_client::resolve_input_command(*click, screen_size);
        if (!resolved) { return reject(error::validation_failed); }
    } else if (const auto item = std::get_if<item_operation>(&operation)) {
        if (!map_takes(true)) { return reject(error::not_ready); }
        if (!item_operation_stack(*item)) {
            return reject(
                error::validation_failed,
                item->verb == item_verb::drop ? _("You do not have that many of that item to drop.")
                : item->verb == item_verb::pickup
                    ? _("There are not that many of that item here to pick up.")
                    : _("That cannot be done with this item now."));
        }
        resolved = item_operation_event(*item);
    } else if (const auto tile = std::get_if<tile_operation>(&operation)) {
        if (!map_takes(true)) { return reject(error::not_ready); }
        const auto event = tile_operation_event(*tile);
        const auto command = event ? tile_operation_of(*event) : std::nullopt;
        if (!command) {
            return reject(error::validation_failed,
                          _("That square is outside the map window the engine can resolve."));
        }
        const auto offered = tile_actions(command->at);
        if (!std::ranges::contains(offered, tile->action_id, &tile_action::id)) {
            return reject(error::validation_failed, _("That cannot be done on this square now."));
        }
        resolved = *event;
    } else if (const auto mode = std::get_if<mode_operation>(&operation)) {
        if (!map_takes(true)) { return reject(error::not_ready); }
        if (const auto checked = mode_operation_check(*mode); !checked) {
            return reject(error::validation_failed, checked.error());
        }
        resolved = mode_operation_event(*mode);
    } else if (const auto screen = std::get_if<invoke_operation>(&operation)) {
        // An affordance the screen runs itself reaches its loop as a recorded input.
        if (!permissions.accepts_interaction_commands) { return reject(error::not_ready); }
        auto arguments = arguments_of(screen->args, current_bubble_frame());
        if (!arguments) { return reject(error::validation_failed); }
        resolved->type = input_event_t::interaction;
        // The invoke names no schema: the screen's context stands in, so a recording says where it
        // was made.
        resolved->interaction = game_client::interaction_event{
            .operation = game_client::interaction_operation::invoke,
            .schema_id = top->context.empty() ? top->role : top->context,
            .target_id = screen->affordance_id,
            .arguments = std::move(*arguments),
        };
    } else if (const auto raw = std::get_if<raw_input>(&operation)) {
        if (!permissions.accepts_registered_actions) { return reject(error::not_ready); }
        resolved = game_client::resolve_input_command(raw->command, screen_size);
        if (!resolved) { return reject(error::validation_failed, resolved.error()); }
    } else {
        if (!permissions.accepts_registered_actions) { return reject(error::not_ready); }
        auto native = game_client::input_command{};
        native.action = std::get<registered_action>(operation).id;
        native.input_id = game_client::current_input_id();
        resolved = game_client::resolve_input_command(native, screen_size);
        if (!resolved) { return reject(error::validation_failed); }
    }
    result_->stage = command_stage::validated;
    boundary_ = current.id;
    return std::move(*resolved);
}
auto command_lifecycle::execution_started() -> std::expected<void, error> {
    if (!result_ || result_->stage != command_stage::validated) {
        return std::unexpected(error::invalid_lifecycle);
    }
    result_->stage = command_stage::executing;
    return {};
}
auto command_lifecycle::complete_at_boundary(const clock_point& at, const boundary_state& current)
    -> std::expected<void, error> {
    if (!result_ || result_->stage != command_stage::executing || !request_
        || current.id == boundary_) {
        return std::unexpected(error::invalid_lifecycle);
    }
    if (at.epoch != epoch_) { return std::unexpected(error::stale_epoch); }
    result_->stage = command_stage::completed;
    result_->at = at;
    request_.reset();
    return {};
}
auto command_lifecycle::interrupt(const error reason) -> std::expected<void, error> {
    if (!result_ || terminal(result_->stage)) { return std::unexpected(error::invalid_lifecycle); }
    result_->stage = command_stage::interrupted;
    result_->failure = reason;
    request_.reset();
    return {};
}
auto command_lifecycle::result(const std::string& command_id) const
    -> std::expected<command_result, error> {
    if (result_ && result_->command_id == command_id) { return *result_; }
    // A waiting command has only its receipt.
    const auto waiting = std::ranges::find(queue_, command_id, [](const auto& entry) {
        return entry.result.command_id;
    });
    if (waiting == queue_.end()) { return std::unexpected(error::unknown_command); }
    return waiting->result;
}
} // namespace engine_client
