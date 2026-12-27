#pragma once

#include "coordinates.h"

#include <optional>
#include <string>

class monster;
struct mongroup;

/// What the engine alone knows about hordes: the scripts of mods and the state of live monsters.
namespace horde_rules {

struct choice {
    std::optional<tripoint_abs_sm> target;
    std::optional<int> interest;
};

/// Whether a mod registered a function in `game.horde_behaviours`.
auto has_script(const std::string& behaviour) -> bool;
/// Let the script of its behaviour choose a new target. It can also edit the group, but not move
/// it: a horde only walks. Throws if the script calls `set_pos`.
auto run_script(mongroup& group) -> choice;

/// Whether a stored monster on level 0 can join a horde at all.
auto may_join(const monster& critter) -> bool;

} // namespace horde_rules
