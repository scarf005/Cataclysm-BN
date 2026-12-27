#pragma once

#include <nlohmann/json_fwd.hpp>
#include <string>

class Character;
class player_morale;
struct morale_causes;

/// The mood of the avatar, once exp-server keeps it with the open world.
///
/// The server then writes `player.morale` into the save of the avatar, and the engine leaves the
/// member out. All other moods are the engine's: those of NPCs, of special games and of games
/// without a server. Game thread only, except for the first check of is_held().
namespace morale_store
{

/// Hand the mood of the avatar to the server. Call it when a character enters the world, and not
/// while a save is open. Returns false if the mood stays the engine's. The log has the reason.
auto open() -> bool;
/// Take the mood of the avatar back with all its points, and let the server forget it. The save has
/// the member from the engine again until the next open().
auto discard() -> void;
/// Take back the mood for a map-only save. Throw if the server cannot release it.
/// If true, call open() again after commit or rollback.
auto suspend() -> bool;
/// Send what the mood has collected. Every save calls it before it starts, because the server takes
/// no change while one is open.
auto flush() -> void;
/// The server gave the character another file stem.
auto rename( const std::string &from, const std::string &to ) -> void;

/// Whether the server keeps this mood.
auto is_held( const player_morale &mood ) -> bool;
/// Whether the server puts this mood into the save that is open. No other document may lack it.
auto is_saved( const player_morale &mood ) -> bool;
/// Whether changes must wait for the end of a save.
auto must_wait() -> bool;
/// Like `morale.step/1` for the held mood. Returns the `mood` of the answer. A refusal ends the
/// program as in calculation::demand().
auto step( nlohmann::json wish ) -> nlohmann::json;

/// What now causes lasting morale.
auto causes( const Character &who ) -> morale_causes;

} // namespace morale_store
