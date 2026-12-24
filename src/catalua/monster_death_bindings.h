#pragma once

#include "catalua_luna.h"

class map;
class monster;
struct mtype;

/// What the death functions of monsters need. Each overload adds it to one type, while that type is
/// registered.
namespace cata::detail {

auto reg_monster_deaths(sol::usertype<map>& ut) -> void;
auto reg_monster_deaths(sol::usertype<monster>& ut) -> void;
auto reg_monster_deaths(sol::usertype<mtype>& ut) -> void;

} // namespace cata::detail
