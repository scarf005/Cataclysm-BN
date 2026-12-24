#pragma once

#include "catalua_luna.h"

class Character;
class Creature;
class item;
class map;
class monster;
struct furn_t;
struct itype;
struct mtype;

/// What the special attacks of monsters need. Each overload adds it to one type, while that type is
/// registered.
namespace cata::detail {

auto reg_monster_attacks(sol::usertype<Character>& ut) -> void;
auto reg_monster_attacks(sol::usertype<Creature>& ut) -> void;
auto reg_monster_attacks(sol::usertype<map>& ut) -> void;
auto reg_monster_attacks(sol::usertype<monster>& ut) -> void;
auto reg_monster_attacks(sol::usertype<furn_t>& ut) -> void;
auto reg_monster_attacks(sol::usertype<item>& ut) -> void;
auto reg_monster_attacks(sol::usertype<itype>& ut) -> void;
auto reg_monster_attacks(sol::usertype<mtype>& ut) -> void;

} // namespace cata::detail
