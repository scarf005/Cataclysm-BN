#pragma once

/// Whether the player would lose something by leaving the game without a save.
namespace save_progress {

/// The game was saved, or was loaded as it was saved.
auto mark_saved() -> void;

/// The game changed in a way `game::get_moves_since_last_save` does not count: a turn passed in
/// which the player chose nothing, or a new game began.
auto mark_changed() -> void;

/// Whether anything changed since the last save that succeeded.
auto unsaved() -> bool;

} // namespace save_progress
