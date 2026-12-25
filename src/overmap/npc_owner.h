#pragma once

#include "coordinates.h"

class npc;
class overmapbuffer;

struct npc_crossing {
    point_abs_om from;
    point_abs_om to;
};

/// Hand an NPC who walked over a border to the overmap where they are now. One that failed to load
/// is never saved, so the NPC stays with the overmap that has them.
auto hand_over_npc(overmapbuffer& overmaps, const npc& who, const npc_crossing& crossing) -> void;
