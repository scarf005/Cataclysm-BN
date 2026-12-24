#pragma once

#include "catalua_luna.h"

class Character;
class Creature;
class map;
class monster;

/// What the special attacks of monsters need. Each overload adds it to one type, while that type is
/// registered.
namespace cata::detail {

auto reg_monster_attacks(sol::usertype<Character>& ut) -> void;
auto reg_monster_attacks(sol::usertype<Creature>& ut) -> void;
auto reg_monster_attacks(sol::usertype<map>& ut) -> void;
auto reg_monster_attacks(sol::usertype<monster>& ut) -> void;

} // namespace cata::detail
