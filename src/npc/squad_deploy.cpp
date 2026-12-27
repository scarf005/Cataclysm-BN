#include "npc/squad_deploy.h"

#include "action_time_scale.h"
#include "calendar.h"
#include "catalua/catalua_coord.h"
#include "catalua/catalua_impl.h"
#include "catalua_sol.h"
#include "creature.h"
#include "creature_tracker.h"
#include "engine_client/calculation.h"
#include "game.h"
#include "game/map_constants.h"
#include "gun_mode.h"
#include "init.h"
#include "item.h"
#include "item_functions.h"
#include "map/map.h"
#include "map/utils/map_functions.h"
#include "math/line.h"
#include "mod_manager.h"
#include "monster.h"
#include "npc.h"
#include "npc/engagement.h"
#include "npc_class.h"
#include "player_activity.h"
#include "ranged.h"
#include "translations.h"
#include "type_id.h"
#include "utils/string_formatter.h"
#include "vehicle/vpart_position.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <exception>
#include <functional>
#include <iterator>
#include <limits>
#include <map>
#include <nlohmann/json.hpp>
#include <ranges>
#include <set>
#include <stdexcept>
#include <utility>

namespace {

using squad_deploy::deployment;
using squad_deploy::progress;

const auto effect_npc_suspend = efftype_id("npc_suspend");

using json = nlohmann::json;
enum class action { hold, advance, retry, defend };

struct rules {
    std::array<action, 16> actions;
    int radius;
    int max_misses;
    time_duration retry;
};

auto rule_integer(const json& value) -> int {
    if (!value.is_number_unsigned()
        || value.get<json::number_unsigned_t>() > std::numeric_limits<int>::max()) {
        throw std::runtime_error("expected a nonnegative integer");
    }
    return value.get<int>();
}

/// The server evaluates all combinations of the four facts. Only the immutable results are cached,
/// so a turn needs no round trip and Lua overrides remain reloadable.
auto server_rules() -> const rules& {
    static const auto shared = [] {
        auto result = rules{};
        calculation::demand("squad.rules/1", json::object(), [&](const json& answer) {
            const auto& actions = answer.at("actions");
            if (!actions.is_array() || actions.size() != result.actions.size()) {
                throw std::runtime_error("wrong squad action table size");
            }
            for (auto&& [entry, name] : std::views::zip(result.actions, actions)) {
                if (name == "hold") {
                    entry = action::hold;
                } else if (name == "advance") {
                    entry = action::advance;
                } else if (name == "retry") {
                    entry = action::retry;
                } else if (name == "defend") {
                    entry = action::defend;
                } else {
                    throw std::runtime_error("unknown squad action");
                }
            }
            result.radius = rule_integer(answer.at("radius"));
            result.max_misses = rule_integer(answer.at("max_misses"));
            result.retry = time_duration::from_turns(rule_integer(answer.at("retry")));
            if (result.radius > SEEX || result.max_misses == 0 || result.retry <= 0_turns) {
                throw std::runtime_error("invalid squad policy defaults");
            }
        });
        return result;
    }();
    return shared;
}

/// Read the policy once per order. The engine bounds the size of the search.
struct policy {
    int radius;
    int max_misses;
    time_duration retry;
    sol::protected_function assign;
};

auto active_policy() -> std::expected<policy, std::string> {
    auto* const state = DynamicDataLoader::get_instance().lua.get();
    if (!state) { return std::unexpected(std::string{_("Lua is not running.")}); }
    const auto core = mod_management::get_default_core_content_pack().str();
    const auto options =
        state->lua["game"]["cata_internal"]["mod_runtime"][core]["squad_deploy"]
            .get<sol::optional<sol::table>>();
    if (!options) { return std::unexpected(std::string{_("Missing squad deployment policy.")}); }
    const auto& defaults = server_rules();
    const auto setting = [&]<typename T>(const char* name, T fallback) -> sol::optional<T> {
        const auto value = options->get<sol::object>(name);
        if (!value.valid()) { return fallback; }
        return value.as<sol::optional<T>>();
    };
    const auto radius = setting("radius", defaults.radius);
    const auto misses = setting("max_misses", defaults.max_misses);
    const auto retry = setting("retry", defaults.retry);
    const auto assign = options->get<sol::optional<sol::protected_function>>("assign");
    // Never enumerate more than a submap in each direction or accept a nonpositive interval.
    if (!radius || *radius < 0 || *radius > SEEX || !misses || *misses <= 0 || !retry
        || *retry <= 0_turns || !assign) {
        return std::unexpected(std::string{_("Invalid squad deployment policy.")});
    }
    return policy{*radius, *misses, *retry, *assign};
}

/// Whether the NPC is in the state in which `deploy` accepts them. Every other order changes it:
/// guard, move, activity, companion mission and dismissal.
auto is_at_disposal(const npc& who) -> bool {
    return who.is_player_ally() && who.is_following() && !who.is_guarding()
        && !who.has_companion_mission() && !who.goto_to_this_pos && !who.sleep_at_this_pos
        && !who.fetching_item && !who.is_mounted();
}

/// Why this NPC cannot take a new order, or nothing.
auto problem_of(const npc& who) -> std::optional<std::string> {
    if (who.is_dead_state() || !who.is_player_ally()) {
        return string_format(_("%s does not take your orders."), who.name);
    }
    if (who.myclass.is_valid() && who.myclass.obj().lua_ai) {
        return string_format(_("%s decides on their own where to go."), who.name);
    }
    if (who.in_sleep_state() || who.has_effect(effect_npc_suspend)) {
        return string_format(_("%s is asleep."), who.name);
    }
    if (who.in_vehicle || who.is_mounted()) {
        return string_format(_("%s has to get off first."), who.name);
    }
    if (!is_at_disposal(who) || *who.activity || who.has_stashed_activity()
        || who.has_destination_activity()) {
        return string_format(_("%s is busy with something else."), who.name);
    }
    return std::nullopt;
}

/// The way to `to` without smashing or leaving the level. Empty if there is none.
struct route_request {
    tripoint_bub_ms to;
    const std::set<tripoint_bub_ms>& avoid;
};

auto route_of(const npc& who, const route_request& request) -> std::vector<tripoint_bub_ms> {
    const auto& to = request.to;
    auto route = get_map().route(
        who.bub_pos(), to, who.get_legacy_pathfinding_settings(true), request.avoid);
    const auto same_level = [&](const auto& step) { return step.z() == to.z(); };
    if (!route.empty() && (route.back() != to || !std::ranges::all_of(route, same_level))) {
        route.clear();
    }
    return route;
}

/// Squares to stand on around `spot`, the nearest first and always in the same order. Only those
/// that connect to it, so that nobody ends up behind a wall.
struct formation {
    const std::vector<npc*>& members;
    tripoint_bub_ms spot;
    const policy& rules;
};

auto free_squares(const formation& plan) -> std::vector<tripoint_bub_ms> {
    const auto& here = get_map();
    const auto& [members, spot, rules] = plan;
    auto claimed = std::set<tripoint_abs_ms>{};
    for (const auto& other : g->all_npcs()) {
        if (std::ranges::contains(members, &other)) { continue; }
        if (const auto order = squad_deploy::current(other)) { claimed.insert(order->target); }
    }
    const auto is_free = [&](const tripoint_bub_ms& at) {
        const auto* const critter = g->critter_at(at, true);
        const auto taken = critter && !std::ranges::contains(members, critter->as_npc());
        return !taken && !claimed.contains(map_local_to_abs(here, at)) && here.has_floor(at)
            && !here.veh_at(at) && !here.has_flag("DOOR", at) && !here.has_flag("DEEP_WATER", at)
            && !g->is_dangerous_tile(at);
    };
    auto found = std::vector<tripoint_bub_ms>{};
    auto seen = std::set<tripoint_bub_ms>{spot};
    auto edge = std::vector<tripoint_bub_ms>{spot};
    for (auto distance = 0; distance <= rules.radius && !edge.empty(); ++distance) {
        std::ranges::sort(edge, std::less<>{});
        std::ranges::copy_if(edge, std::back_inserter(found), is_free);
        auto next = std::vector<tripoint_bub_ms>{};
        for (const auto& at : edge) {
            for (const auto& offset : eight_horizontal_neighbors) {
                const auto beside = at + offset;
                if (here.inbounds(beside) && here.passable(beside) && seen.insert(beside).second) {
                    next.push_back(beside);
                }
            }
        }
        edge = std::move(next);
    }
    return found;
}

/// What Lua chooses from.
struct choices {
    std::vector<tripoint_bub_ms> slots;
    /// For each member, the steps to each slot that they can reach, by its index.
    std::vector<std::map<std::size_t, int>> costs;
};

/// Looks at squares from the nearest until each member can reach as many as there are members.
/// Then everyone gets one, whoever chooses first.
auto find_choices(const formation& plan) -> std::expected<choices, std::string> {
    auto result = choices{};
    const auto& members = plan.members;
    result.costs.resize(members.size());
    // Selected followers can vacate the corridor. The real step still checks occupancy.
    auto obstacles = std::vector<std::set<tripoint_bub_ms>>{};
    for (const auto* who : members) {
        auto& avoid = obstacles.emplace_back(who->get_legacy_path_avoid());
        for (const auto* other : members) { avoid.erase(other->bub_pos()); }
    }
    for (const auto& at : free_squares(plan)) {
        const auto slot = result.slots.size();
        result.slots.push_back(at);
        for (const auto& [who, costs, avoid] : std::views::zip(members, result.costs, obstacles)) {
            if (who->bub_pos() == at) {
                costs.emplace(slot, 0);
            } else if (const auto route = route_of(*who, {at, avoid}); !route.empty()) {
                costs.emplace(slot, static_cast<int>(route.size()));
            } else if (costs.empty() && std::ssize(result.slots) >= plan.rules.max_misses) {
                return std::unexpected(string_format(_("%s cannot get there."), who->name));
            }
        }
        if (std::ranges::all_of(result.costs, [&](const auto& costs) {
                return costs.size() >= members.size();
            })) {
            break;
        }
    }
    for (const auto& [who, costs] : std::views::zip(members, result.costs)) {
        if (costs.empty()) {
            return std::unexpected(string_format(_("%s cannot get there."), who->name));
        }
    }
    return result;
}

/// The request is in ascending NPC id order. Slots follow the offer order and start at one in Lua.
auto assign_posts(const formation& plan, const choices& offered) -> std::vector<int> {
    auto members = json::array();
    for (const auto& [who, costs] : std::views::zip(plan.members, offered.costs)) {
        auto row = json(offered.slots.size(), nullptr);
        for (const auto& [slot, steps] : costs) { row[slot] = steps; }
        members.push_back({{"npc_id", who->getID().get_value()}, {"costs", std::move(row)}});
    }
    auto result = std::vector<int>{};
    const auto input = json{{"members", std::move(members)}};
    calculation::demand("squad.assign/1", input, [&](const json& answer) {
        const auto& assigned = answer.at("assigned");
        if (assigned.is_null()) { return; }
        if (!assigned.is_array() || assigned.size() != plan.members.size()) {
            throw std::runtime_error("invalid squad assignment length");
        }
        for (const auto& [item, costs] : std::views::zip(assigned, offered.costs)) {
            const auto slot = rule_integer(item);
            if (slot < 1 || !costs.contains(static_cast<std::size_t>(slot - 1))
                || std::ranges::contains(result, slot)) {
                throw std::runtime_error("invalid squad post");
            }
            result.push_back(slot);
        }
    });
    return result;
}

/// Asks the current Lua code of the game which slot each member takes. A reload replaces it.
auto ask_lua(const formation& plan, const choices& offered)
    -> std::expected<std::vector<std::size_t>, std::string> {
    const auto failed = [](const std::string& reason) {
        return std::unexpected(string_format(_("The squad has no plan: %s"), reason));
    };
    const auto posts = assign_posts(plan, offered);
    auto& lua = DynamicDataLoader::get_instance().lua->lua;
    const auto& members = plan.members;
    try {
        auto lua_members = lua.create_table();
        for (const auto& [who, costs] : std::views::zip(members, offered.costs)) {
            auto lua_costs = lua.create_table();
            for (const auto& [slot, steps] : costs) { lua_costs[slot + 1] = steps; }
            lua_members.add(
                lua.create_table_with("npc_id", who->getID().get_value(), "costs", lua_costs));
        }
        auto slots = lua.create_table();
        for (const auto& at : offered.slots) {
            slots.add(cata::detail::lua_coords::to_lua(map_local_to_abs(get_map(), at)));
        }
        auto params = lua.create_table_with("members", lua_members, "slots", slots);
        if (!posts.empty()) { params["assigned"] = sol::as_table(posts); }
        auto answer = sol::protected_function_result{plan.rules.assign(params)};
        check_func_result(answer);
        const auto assigned = answer.get<sol::optional<sol::table>>();
        if (!assigned) {
            return std::unexpected(std::string{_("There is not enough room for the squad.")});
        }
        auto result = std::vector<std::size_t>{};
        for (const auto& [index, costs] : std::views::zip(std::views::iota(1), offered.costs)) {
            const auto slot = assigned->get<sol::optional<int>>(index);
            if (!slot || *slot < 1 || !costs.contains(static_cast<std::size_t>(*slot) - 1)
                || std::ranges::contains(result, static_cast<std::size_t>(*slot) - 1)) {
                return failed("squad_deploy.assign gave a square that is not free");
            }
            result.push_back(static_cast<std::size_t>(*slot) - 1);
        }
        return result;
    } catch (const std::exception& error) { return failed(error.what()); }
}

/// Stays where they are for now, and says so in the status.
auto stop_at_obstacle(npc& who) -> bool {
    who.path.clear();
    who.deployment->blocked = true;
    return false;
}

} // namespace

auto squad_deploy::current(const npc& who) -> std::optional<deployment> {
    const auto& order = who.deployment;
    if (!order || order->dimension != who.get_dimension().str() || !is_at_disposal(who)) {
        return std::nullopt;
    }
    if (who.abs_pos() == order->target) {
        return deployment{.target = order->target, .state = progress::holding, .detail = {}};
    }
    if (order->blocked) {
        return deployment{
            .target = order->target,
            .state = progress::blocked,
            .detail = _("There is no clear way to the assigned square.")};
    }
    return deployment{.target = order->target, .state = progress::moving, .detail = {}};
}

auto squad_deploy::unavailable(const npc& who) -> std::optional<std::string> {
    if (const auto problem = problem_of(who)) { return problem; }
    if (!current(who)) {
        for (const auto& other : g->all_npcs()) {
            const auto post = current(other);
            if (post && post->target == who.abs_pos()) {
                return string_format(_("%s already has that post."), other.name);
            }
        }
    }
    return std::nullopt;
}

namespace {
auto post_in_place(const std::vector<npc*>& members, const bool holding)
    -> std::expected<void, std::string> {
    for (const auto* who : members) {
        if (const auto problem = problem_of(*who)) { return std::unexpected(*problem); }
        const auto drafted = squad_deploy::current(*who).has_value();
        if (holding && !drafted) {
            return std::unexpected(string_format(_("%s is not deployed."), who->name));
        }
        if (!holding && drafted) {
            return std::unexpected(string_format(_("%s is already drafted."), who->name));
        }
    }
    for (const auto& other : g->all_npcs()) {
        if (std::ranges::contains(members, &other)) { continue; }
        if (const auto post = squad_deploy::current(other)) {
            for (const auto* who : members) {
                if (who->abs_pos() == post->target) {
                    return std::unexpected(
                        string_format(_("%s already has that post."), other.name));
                }
            }
        }
    }
    const auto rules = active_policy();
    if (!rules) { return std::unexpected(rules.error()); }
    for (auto* who : members) {
        who->path.clear();
        who->deployment = npc::squad_post{
            .target = who->abs_pos(),
            .dimension = who->get_dimension().str(),
            .retry = rules->retry,
        };
    }
    return {};
}

} // namespace

auto squad_deploy::draft(const std::vector<npc*>& members) -> std::expected<void, std::string> {
    return post_in_place(members, false);
}

auto squad_deploy::hold(const std::vector<npc*>& members) -> std::expected<void, std::string> {
    return post_in_place(members, true);
}

auto squad_deploy::deploy(const std::vector<npc*>& members, const tripoint_abs_ms& spot)
    -> std::expected<void, std::string> {
    const auto& here = get_map();
    const auto local = abs_to_map_local(here, spot);
    if (members.empty() || !here.inbounds(local) || !here.passable(local)) {
        return std::unexpected(std::string{_("Nobody can stand there.")});
    }
    for (const auto* who : members) {
        if (const auto problem = problem_of(*who)) { return std::unexpected(*problem); }
        if (who->abs_pos().z() != spot.z()) {
            return std::unexpected(string_format(_("%s is on another level."), who->name));
        }
    }
    const auto rules = active_policy();
    if (!rules) { return std::unexpected(rules.error()); }
    const auto plan = formation{members, local, *rules};
    const auto offered = find_choices(plan);
    if (!offered) { return std::unexpected(offered.error()); }
    const auto assigned = ask_lua(plan, *offered);
    if (!assigned) { return std::unexpected(assigned.error()); }
    // Nothing can fail from here on.
    for (const auto& [who, slot] : std::views::zip(members, *assigned)) {
        who->path.clear();
        who->deployment = npc::squad_post{
            .target = map_local_to_abs(here, offered->slots[slot]),
            .dimension = who->get_dimension().str(),
            .retry = rules->retry,
        };
    }
    return {};
}

auto squad_deploy::release(const std::vector<npc*>& members) -> std::expected<void, std::string> {
    for (const auto* who : members) {
        if (!current(*who)) {
            return std::unexpected(string_format(_("%s is not deployed."), who->name));
        }
    }
    for (auto* who : members) { forget(*who); }
    return {};
}

auto squad_deploy::forget(npc& who) -> void {
    if (!who.deployment) { return; }
    who.deployment.reset();
    who.path.clear();
}

namespace {
/// Choose an action before consulting squad.rules/1. Only a target we can engage from
/// this square should interrupt a blocked squad member's retry.
enum class defense { reach, shoot, reload, aim, melee };

struct post_attack {
    defense move;
    Creature* target;
    std::optional<gun_mode_id> switch_to;
};

struct post_gun {
    gun_mode mode;
    std::optional<gun_mode_id> switch_to;
};

auto firing_mode(npc& who) -> post_gun {
    const auto& weapon = who.combat_weapon();
    if (!weapon.is_gun()) { return {}; }
    const auto usable = [&](const gun_mode& mode) {
        return mode && !mode.melee() && !mode.flags.contains("NPC_AVOID")
            && (!who.rules.has_flag(ally_rule::use_silent) || mode->is_silent())
            && who.meets_requirements(*mode) && item_funcs::shots_remaining(who, *mode) >= mode.qty;
    };
    const auto current = weapon.gun_current_mode();
    if (usable(current)) { return {.mode = current, .switch_to = std::nullopt}; }
    // A bayonet or a burst with too few rounds need not disable single shots.
    for (const auto& [id, mode] : weapon.gun_all_modes()) {
        if (usable(mode)) { return {.mode = mode, .switch_to = id}; }
    }
    return {};
}

/// The friends cache can miss a new arrival when an activity skips the AI update.
/// Trace the projectile path, including the square beside the muzzle and possible overshoot.
struct shot {
    tripoint_bub_ms target;
    const item& gun;
};

auto safe_shot(const npc& who, const shot& option) -> bool {
    const auto& [tar, gun] = option;
    if (!who.wont_hit_friend(tar, gun, false)) { return false; }
    auto line = get_map().find_clear_path(who.bub_pos(), tar);
    line.insert(line.begin(), who.bub_pos());
    const auto beyond = gun.gun_range(true) - rl_dist(who.bub_pos(), tar);
    if (beyond > 0) { line.append_range(continue_line(line, beyond)); }
    return std::ranges::none_of(line, [&](const auto& p) {
        const auto* other = g->critter_at(p);
        return other && other != &who && !other->is_dead_state()
            && (other->is_player() || who.attitude_to(*other) == Attitude::A_FRIENDLY);
    });
}

auto defend_from_post(npc& who) -> std::optional<post_attack> {
    if (who.rules.has_flag(ally_rule::forbid_engage)) { return std::nullopt; }
    const auto& wielded = who.primary_weapon();
    const auto reach = wielded.reach_range(who);
    const auto guns = who.rules.has_flag(ally_rule::use_guns);
    const auto [mode, switch_to] = guns ? firing_mode(who) : post_gun{};
    const auto reload =
        guns && wielded.is_gun() && !wielded.ammo_sufficient()
        && (!who.rules.has_flag(ally_rule::use_silent) || wielded.is_silent());
    const auto range = mode ? mode->gun_range(true) : 0;
    // A spare magazine can supply the entire range. A visible threat can prompt a reload,
    // but only the loaded gun's actual range can authorize a shot.
    const auto max_distance = reload ? g_max_view_distance : std::max({1, reach, range});
    const auto orders = npc_ai::engagement{
        .who = who, .max_range = max_distance, .defense_radius = npc_ai::defense_radius(who)};

    auto can_reload = std::optional<bool>{};
    auto best = std::optional<post_attack>{};
    auto closest = std::numeric_limits<int>::max();
    const auto consider = [&](Creature& other) {
        const auto tar = other.bub_pos();
        const auto dist = rl_dist(who.bub_pos(), tar);
        if (dist < 1 || dist > max_distance || other.is_dead_state()
            || who.attitude_to(other) != Attitude::A_HOSTILE || !who.sees(other)) {
            return;
        }
        if (dist > orders.defense_radius) {
            const auto turns =
                other.is_monster()
                    ? std::max(1.0f, dist / other.speed_rating())
                    : std::max(1, 100 * dist / std::max(1, other.get_speed()));
            if (!orders.allows(other, {.distance = dist, .turns = turns})) { return; }
        }
        const auto offer = [&](defense move) {
            if (!best || move < best->move || (move == best->move && dist < closest)) {
                best = post_attack{.move = move, .target = &other, .switch_to = switch_to};
                closest = dist;
            }
        };
        if (reach > 1 && dist <= reach && who.clear_shot_reach(tar)) {
            offer(defense::reach);
            return;
        }
        if (dist == 1 && tar.z() == who.bub_pos().z()) { offer(defense::melee); }
        if ((!reload && dist > range) || !who.clear_shot_reach(tar, false)) { return; }
        if (reload && !can_reload) { can_reload = who.can_reload_current(); }
        if (can_reload.value_or(false)) { offer(defense::reload); }
        if (dist > range || !safe_shot(who, {.target = tar, .gun = *mode})) { return; }
        // Accuracy uses total recoil. Only personal recoil can be reduced by aiming.
        if (who.confident_gun_mode_range(mode, ranged::recoil_total(who)) >= dist) {
            offer(defense::shoot);
        } else if (
            ranged::aim_per_move(who, *mode, who.recoil) > 0
            && who.confident_gun_mode_range(mode, ranged::get_most_accurate_sight(who, *mode))
                   >= dist) {
            offer(defense::aim);
        }
    };
    for (const auto& other : g->critter_tracker->get_monsters_list()) { consider(*other); }
    for (const auto& other : g->raw_npcs()) { consider(*other); }
    return best;
}

auto defend(npc& who, const post_attack& attack) -> void {
    if ((attack.move == defense::shoot || attack.move == defense::aim) && attack.switch_to
        && !who.combat_weapon().gun_set_mode(*attack.switch_to)) {
        return;
    }
    switch (attack.move) {
        case defense::reach:
            who.reach_attack(attack.target->bub_pos());
            break;
        case defense::shoot:
            who.shoot_at(attack.target->bub_pos());
            break;
        case defense::reload:
            who.do_reload(who.primary_weapon());
            break;
        case defense::aim:
            who.aim();
            break;
        case defense::melee:
            who.melee_attack(*attack.target, false);
            break;
    }
}

auto advance(npc& who) -> bool {
    auto& order = who.deployment;
    const auto& here = get_map();
    const auto target = abs_to_map_local(here, order->target);
    if (!here.inbounds(target) || target.z() != who.bub_pos().z()) { return stop_at_obstacle(who); }
    const auto is_next = [&](const tripoint_bub_ms& step) {
        // A route may lead over a fence, which `can_move_to` does not know.
        return square_dist(who.bub_pos(), step) == 1 && !g->critter_at(step) && !here.veh_at(step)
            && (who.can_move_to(step, true)
                || (map_funcs::can_climb_over(here, step) && !g->is_dangerous_tile(step)));
    };
    if (who.path.empty() || who.path.back() != target || !is_next(who.path.front())) {
        who.path = route_of(who, {target, who.get_legacy_path_avoid()});
        std::erase(who.path, who.bub_pos());
        if (who.path.empty() || !is_next(who.path.front())) { return stop_at_obstacle(who); }
    }
    order->blocked = false;
    const auto next = who.path.front();
    const auto moves = who.get_moves();
    who.move_to(next, true);
    if (who.bub_pos() == next && !who.path.empty() && who.path.front() == next) {
        who.path.erase(who.path.begin());
    } else {
        // A door opened, or something held them back. Look again on the next step.
        who.path.clear();
    }
    if (who.get_moves() == moves && who.deployment) { return stop_at_obstacle(who); }
    return true;
}
} // namespace

auto squad_deploy::take_turn(npc& who) -> bool {
    if (!who.deployment) { return false; }
    if (!current(who) || who.in_vehicle || *who.activity) {
        // Preserve the path of any order that replaced this one.
        who.deployment.reset();
        return false;
    }
    auto& order = *who.deployment;
    const bool arrived = who.abs_pos() == order.target;
    if (arrived) { order.blocked = false; }
    const auto attack = arrived || order.blocked ? defend_from_post(who) : std::nullopt;
    // Bit order is part of squad.rules/1.
    const auto retry_due = order.blocked && action_time_scale::once_every_this_tick(order.retry);
    const auto facts =
        (arrived ? 8U : 0U) | (order.blocked ? 4U : 0U) | (retry_due ? 2U : 0U)
        | (attack ? 1U : 0U);
    const auto before = who.get_moves();
    switch (server_rules().actions[facts]) {
        case action::defend:
            if (attack) { defend(who, *attack); }
            break;
        case action::retry:
        case action::advance:
            advance(who);
            break;
        case action::hold:
            break;
    }
    // Waiting and vetoed actions must end the step, never fall through to autonomous work.
    if (before == who.get_moves()) { who.set_moves(0); }
    return true;
}
