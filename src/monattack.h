#pragma once

class monster;
class Creature;

namespace mattack
{
bool none( monster *z );
auto pull_metal_weapon_success_chance( int base_success, int distance ) -> int;
bool pull_metal_weapon( monster *z );
bool smash( monster *z );
void smash_specific( monster *z, Creature *target );
bool vortex( monster *z );
/// handles zombie getting thrown when u.is_throw_immune()
bool thrown_by_judo( monster *z );

/// Whether the monster fights with a weapon and has lost it.
auto is_disarmed( const monster &z ) -> bool;

bool dodge_check( monster *z, Creature *target );
/// Distance == 1 and on the same z-level or with a clear shot up/down.
/// If allow_zlev is false, don't allow attacking up/down at all.
/// If allow_zlev is true, also allow distance == 1 and on different z-level
/// as long as floor/ceiling doesn't exist.
auto is_adjacent( const monster *z, const Creature *target, bool allow_zlev ) -> bool;
} //namespace mattack


