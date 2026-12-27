#pragma once

#include <string>

namespace records {
struct pieces;
}

/// The diary and the memorial log of the avatar in the save folder.
///
/// Once exp-server has taken them, it writes them together with the rest of each save, and the
/// engine must not write them too. A failed save keeps what set() gave it for the next one.
namespace records_store {

/// Let the server take the files up from the last save. Call it when a character enters the world,
/// and not while a save is open. Returns false if the files stay the engine's, as in a special game
/// or if the server refuses. The log has the reason.
auto open() -> bool;
/// Whether the server writes the files of the avatar.
auto is_held() -> bool;
/// Hand over what the next save must have. Call it before that save starts. Does nothing if the
/// files stay the engine's. Throws what the server refused.
auto set(const records::pieces& now) -> void;
/// Follow a player whose files the server renamed.
auto rename(const std::string& from, const std::string& to) -> void;
/// Forget what set() gave for a game that failed to start.
auto discard() -> void;
/// The server let go of the character.
auto forget() -> void;

} // namespace records_store
