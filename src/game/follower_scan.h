#pragma once

#include "memory_fast.h"

#include <vector>

class npc;
class overmapbuffer;

/// Keeps the follower list in sync with allied NPCs stored on overmaps near the player.
namespace follower_scan {

/// Radius in submaps around the player of overmap NPC travel, and of the background loads that
/// keep it from reading overmaps on the main thread.
inline constexpr auto overmap_npc_radius = 600;
/// Radius in submaps around the player in which allied overmap NPCs join the follower list.
inline constexpr auto follower_radius = 300;

/// Adds @p guy to the follower list. Legacy followers move to the player's faction first.
auto add_follower(npc& guy) -> void;
/// Adds allied NPCs on overmaps of @p omb in memory near the player to the follower list, and
/// starts background loads of the nearby overmaps that exist only on disk.
auto scan(overmapbuffer& omb) -> void;
/// Commits finished background loads of @p omb and adds the allies they bring.
/// @param wait Wait for every pending load first.
auto commit(overmapbuffer& omb, bool wait) -> void;
/// NPCs of @p omb within @ref overmap_npc_radius of the player, for overmap NPC travel. The
/// search reads saved overmaps on the main thread, so pending background loads are committed
/// first instead of being read a second time.
auto npcs_for_overmap_travel(overmapbuffer& omb) -> std::vector<shared_ptr_fast<npc>>;

} // namespace follower_scan
