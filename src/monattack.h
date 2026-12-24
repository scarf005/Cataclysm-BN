#pragma once

class monster;
class Creature;

namespace mattack
{
bool none( monster *z );
bool eat_crop( monster *z );
bool eat_food( monster *z );
bool antqueen( monster *z );
bool shriek_stun( monster *z );
auto pull_metal_weapon_success_chance( int base_success, int distance ) -> int;
bool pull_metal_weapon( monster *z );
bool resurrect( monster *z );
bool smash( monster *z );
void smash_specific( monster *z, Creature *target );
/// Generic fungal spore-launch
bool fungus( monster *z );
/// Advanced spore-launch (for mods). Uses different spore spawn formula.
/// Spore chance will be proportionally decreased as nearby creatures count
/// will pass the FUNGUS_SPORE_CREATURES_THRESHOLD threshold.
bool fungus_advanced( monster *z );
/// Used by Crazy Cataclysm; spawns SpOreos(tm).
bool fungus_corporate( monster *z );
bool fungal_trail( monster *z );
bool plant( monster *z );
bool disappear( monster *z );
bool dogthing( monster *z );
bool vortex( monster *z );
bool nurse_operate( monster *z );
bool check_money_left( monster *z );
bool searchlight( monster *z );
bool absorb_meat( monster *z );
bool tindalos_teleport( monster *z );
bool flesh_tendril( monster *z );
bool ranged_pull( monster *z );
bool grab( monster *z );
bool grab_drag( monster *z );
bool suicide( monster *z );
/// handles zombie getting thrown when u.is_throw_immune()
bool thrown_by_judo( monster *z );
bool kamikaze( monster *z );
bool grenadier( monster *z );
bool grenadier_elite( monster *z );
bool zombie_fuse( monster *z );

/// Whether the monster fights with a weapon and has lost it.
auto is_disarmed( const monster &z ) -> bool;

bool dodge_check( monster *z, Creature *target );
/// Distance == 1 and on the same z-level or with a clear shot up/down.
/// If allow_zlev is false, don't allow attacking up/down at all.
/// If allow_zlev is true, also allow distance == 1 and on different z-level
/// as long as floor/ceiling doesn't exist.
auto is_adjacent( const monster *z, const Creature *target, bool allow_zlev ) -> bool;
} //namespace mattack


