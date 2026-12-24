#include "catalua/lua_attack_conditions.h"

#include "avatar.h"
#include "catalua/lua_options.h"
#include "catalua_sol.h"
#include "creature.h"
#include "map/map.h"
#include "math/line.h"
#include "monattack.h"
#include "monster.h"
#include "rng.h"
#include "utils/string_formatter.h"

#include <algorithm>
#include <array>
#include <stdexcept>
#include <string_view>
#include <variant>

namespace {

using condition_member = std::variant<
    bool cata::attack_conditions::*, std::optional<bool> cata::attack_conditions::*,
    std::optional<int> cata::attack_conditions::*, efftype_id cata::attack_conditions::*>;

struct condition_key {
    std::string_view name;
    condition_member member;
};

constexpr auto condition_keys = std::to_array<condition_key>({
    {.name = "friendly", .member = &cata::attack_conditions::friendly},
    {.name = "can_act", .member = &cata::attack_conditions::can_act},
    {.name = "armed", .member = &cata::attack_conditions::armed},
    {.name = "with_effect", .member = &cata::attack_conditions::with_effect},
    {.name = "without_effect", .member = &cata::attack_conditions::without_effect},
    {.name = "avatar_within", .member = &cata::attack_conditions::avatar_within},
    {.name = "sees_avatar", .member = &cata::attack_conditions::sees_avatar},
    {.name = "avatar_sees", .member = &cata::attack_conditions::avatar_sees},
    {.name = "has_target", .member = &cata::attack_conditions::has_target},
    {.name = "target_within", .member = &cata::attack_conditions::target_within},
    {.name = "target_adjacent", .member = &cata::attack_conditions::target_adjacent},
    {.name = "target_in_reach", .member = &cata::attack_conditions::target_in_reach},
    {.name = "clear_shot", .member = &cata::attack_conditions::clear_shot},
    {.name = "one_in", .member = &cata::attack_conditions::one_in},
});

auto known_keys() -> std::array<std::string_view, condition_keys.size()> {
    auto names = std::array<std::string_view, condition_keys.size()>{};
    std::ranges::transform(condition_keys, names.begin(), &condition_key::name);
    return names;
}

/// Reads one value, or returns the kind of value that belongs there.
struct value_reader {
    cata::attack_conditions& conditions;
    const sol::object& value;

    auto operator()(bool cata::attack_conditions::* member) const -> const char* {
        if (!value.is<bool>() || !value.as<bool>()) { return "true"; }
        conditions.*member = true;
        return nullptr;
    }
    auto operator()(std::optional<bool> cata::attack_conditions::* member) const -> const char* {
        if (!value.is<bool>()) { return "true or false"; }
        conditions.*member = value.as<bool>();
        return nullptr;
    }
    auto operator()(std::optional<int> cata::attack_conditions::* member) const -> const char* {
        if (value.get_type() != sol::type::number || value.as<double>() < 1
            || value.as<double>() != value.as<int>()) {
            return "a whole number above 0";
        }
        conditions.*member = value.as<int>();
        return nullptr;
    }
    auto operator()(efftype_id cata::attack_conditions::* member) const -> const char* {
        if (value.get_type() != sol::type::string) { return "the id of an effect"; }
        conditions.*member = efftype_id(value.as<std::string>());
        return nullptr;
    }
};

auto read_condition_set(const std::string& id, const sol::table& when) -> cata::attack_conditions {
    const auto known = known_keys();
    cata::
        reject_unknown_options(string_format("conditions of monster attack '%s'", id), when, known);
    auto conditions = cata::attack_conditions{};
    for (const auto& [name, member] : condition_keys) {
        const auto value = when.get<sol::object>(name);
        if (!value.valid() || value.get_type() == sol::type::lua_nil) { continue; }
        const auto* const expected =
            std::visit(value_reader{.conditions = conditions, .value = value}, member);
        if (expected) {
            throw std::invalid_argument(string_format(
                "condition '%s' of monster attack '%s' must be %s", name, id, expected));
        }
    }
    return conditions;
}

} // namespace

auto cata::attack_conditions::met_by(monster& attacker) const -> bool {
    if (friendly && *friendly != (attacker.friendly != 0)) { return false; }
    if (can_act && !attacker.can_act()) { return false; }
    if (armed && mattack::is_disarmed(attacker)) { return false; }
    if (!with_effect.is_empty() && !attacker.has_effect(with_effect)) { return false; }
    if (!without_effect.is_empty() && attacker.has_effect(without_effect)) { return false; }

    const auto& you = get_avatar();
    if (avatar_within && rl_dist(attacker.bub_pos(), you.bub_pos()) > *avatar_within) {
        return false;
    }
    if (sees_avatar && !attacker.sees(you)) { return false; }
    if (avatar_sees && !you.sees(attacker)) { return false; }

    if (has_target || target_within || target_adjacent || target_in_reach || clear_shot) {
        // A target is seen, or it would not be one.
        const auto* const target = attacker.attack_target();
        if (!target) { return false; }
        const auto from = attacker.bub_pos();
        const auto to = target->bub_pos();
        if (target_within && rl_dist(from, to) > *target_within) { return false; }
        if (target_adjacent && !mattack::is_adjacent(&attacker, target, false)) { return false; }
        if (target_in_reach && !mattack::is_adjacent(&attacker, target, true)) { return false; }
        if (clear_shot && !get_map().clear_path(from, to, *clear_shot, 1, 100)) { return false; }
    }
    return !one_in || ::one_in(*one_in);
}

auto cata::read_attack_conditions(const std::string& id, const sol::table& when)
    -> std::vector<attack_conditions> {
    if (when.size() == 0) { return {read_condition_set(id, when)}; }
    auto sets = std::vector<attack_conditions>{};
    for (const auto& [index, set] : when) {
        if (index.get_type() != sol::type::number || set.get_type() != sol::type::table) {
            throw std::invalid_argument(string_format(
                "a list of conditions of monster attack '%s' must hold only tables", id));
        }
        sets.push_back(read_condition_set(id, set.as<sol::table>()));
    }
    return sets;
}

auto cata::any_met_by(const std::vector<attack_conditions>& sets, monster& attacker) -> bool {
    return sets.empty() || std::ranges::any_of(sets, [&](const attack_conditions& set) -> bool {
               return set.met_by(attacker);
           });
}
