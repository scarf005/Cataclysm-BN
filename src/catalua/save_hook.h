#pragma once

namespace cata {

/// During on_game_save the server already has the records and morale for this save.
/// Reject attempts to edit them from the hook before they enter the queues for the next turn.
auto in_save_hook() -> bool;

} // namespace cata
