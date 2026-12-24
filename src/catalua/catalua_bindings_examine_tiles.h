#pragma once

#include "catalua_luna.h"

class Character;
class map;

namespace cata::detail {

/// What Lua needs to harvest, cross, climb and take apart what is on a tile.
auto reg_map_tile_use(sol::usertype<map>& ut) -> void;
auto reg_character_tile_use(sol::usertype<Character>& ut) -> void;
auto reg_game_api_tile_use(luna::userlib& lib) -> void;
auto reg_trap(sol::state& lua) -> void;

} // namespace cata::detail
