#pragma once

#include "coordinates.h"
#include "enums.h"

class Creature;
class monster;
class npc;

namespace engine_client {

/// What the avatar knows of a square now. Everything a description tells of the square, its parts,
/// its actions and what a click does, is decided from this, so that none tells more than another.
struct known_square {
    /// `VIS_CLEAR` when the avatar makes out the terrain, furniture, items and vehicle there.
    visibility_type sight = VIS_HIDDEN;
    /// The creatures the avatar sees, or feels beside it, whatever the light; a hallucination is
    /// one of them, as the avatar takes it for the real thing. A mount and its rider are one each.
    const monster* beast = nullptr;
    const npc* person = nullptr;
    /// Moving into the square attacks one of them.
    bool foe = false;
    /// One of them is hostile, or not known not to be.
    bool hostile = false;

    /// Whether the avatar knows the things on the square, which it also feels under its feet.
    bool ground = false;
    /// Whether it knows the vehicle there, which it does without sight while it sits in it.
    bool vehicle = false;
    /// The creature the native views describe there; the avatar itself on its own square.
    auto creature() const -> const Creature*;
};
auto known_square_at(const tripoint_bub_ms& at) -> known_square;

} // namespace engine_client
