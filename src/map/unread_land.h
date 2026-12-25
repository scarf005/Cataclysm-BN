#pragma once

#include <string>

/// A saved square that the server cannot give is held out: blank ground stands for it, and it is
/// never stored. Once the game thread needs such a square, whatever is simulated beside the blank
/// takes it for the truth, so the game cannot be saved any more and the last save stays as it was.
///
/// Every read on the game thread counts as a need: also a lazy job that runs there, as with no pool
/// workers or in a replay, a mere look such as the teleporter list with load_from_disk, and
/// load_or_plan, which reads every z-level of a column. So an unreadable level at -10 stops the
/// saving of a game on the surface.
///
/// Before the flag is set, the blank is t_null with move cost 0. A vehicle at the edge of the
/// reality bubble meets a held out border square as a wall and can take crash damage, which is
/// saved. No vehicle is lost by it.
///
/// Written at once, and so not covered: zones after the zone screen, the rules of auto pickup and
/// safe mode, and world::rename_player.
namespace unread_land {

/// Call when the game starts or loads.
auto new_game() -> void;

/// Note that a square is held out. Any thread may call this.
auto note_held_out() -> void;
/// Whether any square has been held out since new_game().
[[nodiscard]] auto any_held_out() -> bool;

/// The game thread needs a held out square. The first call tells the player.
auto stand_on() -> void;
[[nodiscard]] auto stands_on() -> bool;
[[nodiscard]] auto why_no_save() -> std::string;

enum class way_out { go_on, load, quit };
/// For a save that the player asks for while stands_on(). A replay goes on.
[[nodiscard]] auto ask_way_out(bool has_save) -> way_out;

} // namespace unread_land
