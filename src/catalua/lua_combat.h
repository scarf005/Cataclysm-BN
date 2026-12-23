#pragma once

#include "catalua_sol_fwd.h"

class Creature;
class monster;

/// What Lua special attacks need from creatures and that takes an options table.
namespace cata::lua_combat {

/// Tells the avatar what happens to `creature`: `player` if that is the avatar, and `npc` if it is
/// someone the avatar sees. `type` colors the message.
auto add_msg(const Creature& creature, const sol::table& opts) -> void;

/// Looks for a hostile creature within `range` that a friendly monster can shoot without hitting
/// the avatar. Returns a table with the `target`, or how many were `blocked` by the avatar.
auto find_hostile_target(const monster& shooter, const sol::table& opts, sol::this_state lua)
    -> sol::table;

/// The monster fires a gun that is built into it at `target`, with the skills and stats in `opts`,
/// and uses up its own ammo. Returns the number of shots.
auto fire_gun(monster& shooter, const sol::table& opts) -> int;

} // namespace cata::lua_combat
