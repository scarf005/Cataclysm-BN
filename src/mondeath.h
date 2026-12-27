#pragma once

#include <string>

class monster;

/// The death_function ids that monster JSON names in game.monster_death_functions.
namespace mdeath
{
/// Whether there is a death function with this id.
auto exists( const std::string &id ) -> bool;
/// Runs a death function, whether or not the type of the monster names it.
auto run( const std::string &id, monster &z ) -> void;

} // namespace mdeath
