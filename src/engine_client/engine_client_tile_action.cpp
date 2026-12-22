#include "action.h"
#include "avatar.h"
#include "engine_client/tile_description.h"
#include "engine_client_contract.h"
#include "game.h"
#include "game_client/client_input.h"
#include "input.h"
#include "item.h"
#include "known_square.h"
#include "map/map.h"
#include "math/line.h"
#include "math/point.h"
#include "mutation.h"
#include "npc.h"
#include "npctalk.h"
#include "translations.h"
#include "travel/travel_destination.h"
#include "vehicle/vehicle.h"
#include "vehicle/vpart_position.h"

#include <algorithm>
#include <ranges>

static const auto trait_SHELL2 = trait_id("SHELL2");

namespace engine_client {
namespace {
constexpr auto tile_schema = std::string_view{"tile_action"};

/// The native action of the map's input context, named and keyed as that context has it.
auto native_action(const input_context& context, const action_id act, const std::string& group)
    -> tile_action {
    const auto id = action_ident(act);
    return {.id = id,
            .label = context.get_action_name(id),
            .keys = key_names(inp_mngr.get_input_for_action(id, "DEFAULTMODE")),
            .group = group};
}

/// Marks the first of `ids` that `actions` offers as the primary one and lists it first.
auto make_primary(std::vector<tile_action>& actions, const std::vector<std::string>& ids) -> void {
    for (const auto& id : ids) {
        const auto found = std::ranges::find(actions, id, &tile_action::id);
        if (found == actions.end()) { continue; }
        found->primary = true;
        std::rotate(actions.begin(), found, std::next(found));
        return;
    }
}

/// Whether `act` works on a part of the vehicle at `at`, whatever the ground below it holds.
auto can_use_vehicle(const action_id act, const tripoint_bub_ms& at) -> bool {
    const auto& here = get_map();
    const auto part = here.veh_at(at);
    if (!part || !can_interact_at(act, at)) { return false; }
    const auto& vehicle = part->vehicle();
    const auto outside = veh_pointer_or_null(here.veh_at(get_avatar().bub_pos())) != &vehicle;
    switch (act) {
        case ACTION_OPEN:
            return vehicle.next_part_to_open(part->part_index(), outside) >= 0;
        case ACTION_CLOSE:
            return vehicle.next_part_to_close(part->part_index(), outside) >= 0;
        case ACTION_EXAMINE:
        case ACTION_CONTROL_VEHICLE:
            return true;
        default:
            return false;
    }
}

/// Whether the avatar knows of something at `at` that `act` works on, from however far.
auto can_use(const known_square& known, const action_id act, const tripoint_bub_ms& at) -> bool {
    // In its shell the avatar is refused each of these actions.
    if (get_avatar().has_active_mutation(trait_SHELL2)) { return false; }
    if (known.ground) { return can_interact_at(act, at); }
    if (known.vehicle && can_use_vehicle(act, at)) { return true; }
    // The native examine finds no hallucination, and takes a trap the avatar only knows of.
    const auto* const creature = known.creature();
    return act == ACTION_EXAMINE
        && ((creature != nullptr && !creature->is_hallucination()) || get_avatar().knows_trap(at));
}
} // namespace

auto tile_actions(const tripoint_bub_ms& at) -> std::vector<tile_action> {
    const auto& you = get_avatar();
    const auto& here = get_map();
    if (!here.inbounds(at)) { return {}; }
    const auto context = get_default_mode_input_context();
    const auto self = at == you.bub_pos();
    const auto near =
        at.z() == you.bub_pos().z() && square_dist(at.xy(), you.bub_pos().xy()) <= 1
        && !here.obstructed_by_vehicle_rotation(you.bub_pos(), at);
    const auto known = known_square_at(at);
    const auto* const person = known.person;
    // As the native mouse, steps and routes do not steer a vehicle the avatar drives. In its shell
    // it takes none.
    const auto walks = !you.controlling_vehicle && !you.has_active_mutation(trait_SHELL2);
    auto result = std::vector<tile_action>{};
    const auto native = [&](const action_id act, const std::string& group = "use") {
        result.push_back(native_action(context, act, group));
    };
    if (walks && known.foe && near && !self) {
        result.push_back({.id = "attack", .label = _("Attack"), .group = "combat"});
    }
    if (known.beast != nullptr && you.primary_weapon().is_gun()) { native(ACTION_FIRE, "combat"); }
    if (person != nullptr && !self && can_chat_with(you, *person)) {
        result.push_back({.id = "talk", .label = _("Talk"), .group = "talk"});
    }
    if (near && !self && can_use(known, ACTION_OPEN, at)) { native(ACTION_OPEN); }
    if (near && !self && can_use(known, ACTION_CLOSE, at)) { native(ACTION_CLOSE); }
    if (near && can_use(known, ACTION_PICKUP, at)) { native(ACTION_PICKUP); }
    if (near && can_use(known, ACTION_EXAMINE, at)) { native(ACTION_EXAMINE); }
    if (near && can_use(known, ACTION_CONTROL_VEHICLE, at)) { native(ACTION_CONTROL_VEHICLE); }
    if (walks && !self && avatar_knows_travel_destination(you, at)) {
        result.push_back({.id = "travel", .label = _("Travel here"), .group = "move"});
    }
    native(ACTION_LOOK, "look");
    // One click acts only beside or under the avatar: a farther one still plans its route first.
    if (self) {
        make_primary(result, {action_ident(ACTION_PICKUP), action_ident(ACTION_EXAMINE)});
    } else if (near && !known.foe && known.beast == nullptr) {
        if (person != nullptr) {
            make_primary(result, {"talk"});
        } else if (known.ground && here.impassable(at)) {
            make_primary(result, {action_ident(ACTION_OPEN), action_ident(ACTION_EXAMINE)});
        } else {
            make_primary(result, {action_ident(ACTION_OPEN), "travel"});
        }
    }
    return result;
}

auto blocked_tile_actions(const tripoint_bub_ms& at) -> std::vector<blocked_action> {
    const auto& you = get_avatar();
    const auto& here = get_map();
    if (!here.inbounds(at) || at.z() != you.bub_pos().z()
        || square_dist(at.xy(), you.bub_pos().xy()) <= 1) {
        return {};
    }
    const auto known = known_square_at(at);
    // What a creature in the dark is good for is no matter of reach.
    if (!known.ground) { return {}; }
    const auto context = get_default_mode_input_context();
    return std::vector{ACTION_OPEN, ACTION_CLOSE, ACTION_PICKUP, ACTION_EXAMINE,
                       ACTION_CONTROL_VEHICLE}
         | std::views::filter([&](const action_id act) { return can_use(known, act, at); })
         | std::views::transform([&](const action_id act) {
               const auto offered = native_action(context, act, {});
               return blocked_action{
                   .label = offered.label, .keys = offered.keys, .reason = _("Too far away.")};
           })
         | std::ranges::to<std::vector>();
}

auto click_chooses(const tripoint_bub_ms& at, const std::vector<tile_action>& actions) -> bool {
    return at != get_avatar().bub_pos() && std::ranges::none_of(actions, &tile_action::primary)
        && known_square_at(at).hostile;
}

auto tile_operation_event(const tile_operation& operation) -> std::optional<input_event> {
    const auto target = to_bubble(operation.target, current_bubble_frame());
    if (!target || !g->click_cell_of(tripoint_bub_ms(target->x, target->y, target->z))) {
        return std::nullopt;
    }
    auto result = input_event{};
    result.type = input_event_t::interaction;
    result.interaction = game_client::interaction_event{
        .operation = game_client::interaction_operation::set_target,
        .schema_id = std::string(tile_schema),
        .target_id = operation.action_id,
        .position = target,
    };
    return result;
}

auto tile_operation_of(const input_event& event) -> std::optional<tile_command> {
    const auto& semantic = event.interaction;
    if (!semantic || semantic->schema_id != tile_schema || !semantic->position) {
        return std::nullopt;
    }
    const auto& at = *semantic->position;
    return tile_command{.action_id = semantic->target_id, .at = tripoint_bub_ms(at.x, at.y, at.z)};
}
} // namespace engine_client
