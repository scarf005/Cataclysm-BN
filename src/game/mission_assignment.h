#pragma once

#include "type_id.h"

class character_id;
class mission;
class npc;

namespace mission_util {
/// Start a mission that nobody has offered. A refusal leaves no reservation in the save.
auto start_now(const mission_type_id& type, const character_id& giver) -> mission*;
/// On refusal the NPC keeps the offer, so the player may try again.
auto accept_offer(npc& giver) -> bool;
} // namespace mission_util
