#include "npc_owner.h"

#include "debug.h"
#include "memory_fast.h"
#include "npc.h"
#include "overmap.h"
#include "overmapbuffer.h"

auto hand_over_npc(overmapbuffer& overmaps, const npc& who, const npc_crossing& crossing) -> void {
    auto& from = overmaps.get(crossing.from);
    auto& to = overmaps.get(crossing.to);
    if (to.failed_to_load()) { return; }
    // Out of an overmap that failed to load, the NPC can still be with the one they came from.
    if (const auto moved =
            from.failed_to_load() ? overmaps.remove_npc(who.getID()) : from.erase_npc(who.getID())) {
        to.insert_npc(moved);
    } else if (!from.failed_to_load()) {
        // Don't move the npc pointer around to avoid having two overmaps
        // with the same npc pointer
        debugmsg("could not find npc %s on its old overmap", who.name);
    }
}
