#pragma once

#include "catalua_sol_fwd.h"
#include "type_id.h"

#include <optional>
#include <string>
#include <vector>

class monster;

namespace cata {

/// What must hold before a Lua special attack is called. The engine checks this without Lua,
/// because a monster tries an attack that did not happen again in each of its actions.
struct attack_conditions {
    /// Friendly to the avatar, or not.
    std::optional<bool> friendly;
    bool can_act = false;
    /// Has not lost the weapon it fights with.
    bool armed = false;
    efftype_id with_effect;
    efftype_id without_effect;
    std::optional<int> avatar_within;
    bool sees_avatar = false;
    bool avatar_sees = false;
    /// The other conditions on the target need one too.
    bool has_target = false;
    std::optional<int> target_within;
    bool target_adjacent = false;
    bool target_in_reach = false;
    std::optional<int> clear_shot;
    /// Happens one time in this many.
    std::optional<int> one_in;

    auto met_by(monster& attacker) const -> bool;
};

/// Reads the `when` table of the attack `id`: conditions that must all hold, or a list of several
/// such tables, of which one is enough. Fails on a key or a value that it does not take.
auto read_attack_conditions(const std::string& id, const sol::table& when)
    -> std::vector<attack_conditions>;

/// Whether all conditions of one of the sets hold, or there are none.
auto any_met_by(const std::vector<attack_conditions>& sets, monster& attacker) -> bool;

} // namespace cata
