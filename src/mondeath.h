#pragma once

#include <string>

class monster;

/// What happens when a monster dies. `death_function` of a monster names these by id. The ones here
/// are what most monsters share: `NORMAL`, `SPLATTER` and `BROKEN`. The others are in Lua, in
/// `game.monster_death_functions`.
namespace mdeath
{
/// Whether there is a death function with this id.
auto exists( const std::string &id ) -> bool;
/// Runs a death function, whether or not the type of the monster names it.
auto run( const std::string &id, monster &z ) -> void;

// Drop a body
void normal( monster &z );
// Overkill splatter (also part of normal under conditions)
void splatter( monster &z );
// Broken robot drop
void broken( monster &z );
} //namespace mdeath

void make_mon_corpse( monster &z, int damageLvl );
