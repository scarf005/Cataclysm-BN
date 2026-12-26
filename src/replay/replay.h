#pragma once

#include <expected>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>

struct point;
struct input_event;

/// Records a session that starts from a saved world, and plays it back in curses or tiles.
///
/// A replay is a directory. `world/` and `config/` are copies taken before the world loads.
/// `replay.jsonl` has a header, then each input and each value the game read from outside its
/// state. Each input also has the turn and the next value of the main RNG. Playback compares them,
/// and stops at the first input where the game is different from the recording.
namespace replay {

/// Copies `world` and the configuration into `dir`, and opens `dir/replay.jsonl`. The recording
/// begins at `start()`. Fails when `world` is empty or missing, or when `dir` exists or is inside
/// the world or config directory. Removes `dir` when a copy fails.
auto record_to(const std::filesystem::path& dir, const std::string& world)
    -> std::expected<void, std::string>;
/// Copies `dir/world` and `dir/config` to a new `dir/play/` or numbered `dir/play-N/`, and moves
/// the save, config, memorial and graveyard paths there. Gives the world to load.
auto play_from(const std::filesystem::path& dir) -> std::expected<std::string, std::string>;
/// During playback, sets the terminal options to the recorded size, without fullscreen or
/// scaling. Call after the options load.
auto apply_terminal_size() -> void;
/// Begins the recording or playback: writes the header, seeds the RNG and moves map lighting to
/// the CPU. Call just before the world loads.
auto start() -> void;
/// Ends the recording or the playback, and gives map lighting back to the option.
auto stop() -> void;
/// Runs `ask` with recording and playback off, so that its keys are read live.
auto paused(const std::function<auto()->void>& ask) -> void;
/// Whether a session is being recorded or played.
auto active() -> bool;
/// True after `play_from()` has prepared a playback session, before or after `start()`.
auto is_playback_requested() -> bool;
/// True while input comes from a recording.
auto is_playing() -> bool;
/// Records the input that `read_client` gives, or gives the recorded input.
auto input(const std::function<auto()->input_event>& read_client) -> input_event;
/// Takes the squares of the map a client now shows, which limit how far the view moves while
/// driving, or nothing for a new client that has not said them. A recording holds them with the
/// next input. Between two inputs they wait for that input, as in playback. Playback takes only the
/// recorded ones.
auto declare_squares(std::optional<point> squares) -> void;
/// Records a value the game read from outside its state, or gives the recorded value. Call it at
/// the same points in every client. A call that only one client makes stops playback.
auto value(int measured) -> int;
/// Runs `change`, which gives the reason when something outside the game refuses it. A recording
/// holds only a refusal, so one without refusals is the same as before. Playback gives a recorded
/// refusal without running `change`.
auto refusal(const std::function<auto()->std::optional<std::string>>& change)
    -> std::optional<std::string>;
/// Whether the config directory is the copy that `play_from()` made, also after the playback has
/// ended. The player's own profile is another one.
auto uses_config_copy() -> bool;

} // namespace replay
