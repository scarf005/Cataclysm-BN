#pragma once

#include "coordinates.h"

#include <expected>
#include <optional>
#include <string>
#include <vector>

class npc;

/// Followers that the player sent to a spot together. Each one walks to a square of their own and
/// stays there on ordinary turns until the player releases them.
///
/// The order is a saved value of the NPC. Attitude, mission and rules stay as they are, so that a
/// released follower goes on as before.
namespace squad_deploy {

enum class progress {
    moving,
    holding,
    blocked,
};

struct deployment {
    tripoint_abs_ms target;
    progress state = progress::moving;
    /// Why the follower cannot go on, for the player. Empty unless `state` is `blocked`.
    std::string detail;
};

/// The order that this NPC still follows. Nothing if another order replaced it.
auto current(const npc& who) -> std::optional<deployment>;

/// Also published with squad status so one busy follower need not block a group request.
auto unavailable(const npc& who) -> std::optional<std::string>;

/// Replaces deployed members' destinations with their exact current positions.
auto hold(const std::vector<npc*>& members) -> std::expected<void, std::string>;

/// Drafts each member in place, without assigning another destination.
auto draft(const std::vector<npc*>& members) -> std::expected<void, std::string>;

/// Sends all `members` to separate squares at or around `spot`, or none of them. The function
/// `assign` in `lua/squad_deploy.lua` chooses among the squares that all checks allow. Fails with
/// the reason for the player.
auto deploy(const std::vector<npc*>& members, const tripoint_abs_ms& spot)
    -> std::expected<void, std::string>;

/// Ends the order of all `members`, or of none if one has no order.
auto release(const std::vector<npc*>& members) -> std::expected<void, std::string>;

/// Forgets the order, for example when someone else takes over the body.
auto forget(npc& who) -> void;

/// Resolve exactly one drafted action after emergency responses. Returns false for ordinary AI.
auto take_turn(npc& who) -> bool;

} // namespace squad_deploy
