#pragma once

class Creature;
class npc;

namespace npc_ai {

/// Distance to a threat and the time it would take to close that distance.
struct separation {
    int distance;
    float turns;
};

/// Apply the player's standing orders to enemies outside immediate defense range.
struct engagement {
    npc& who;
    int max_range;
    int defense_radius;

    auto allows(const Creature& enemy, separation gap) const -> bool;
};

auto defense_radius(const npc& who) -> int;

} // namespace npc_ai
