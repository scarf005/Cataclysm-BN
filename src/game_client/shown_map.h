#pragma once

#include "math/point.h"

#include <optional>

/// How much of the map the player really sees. The terrain window of the headless engine stays
/// large enough for the main menu, and a protocol client shows only the middle of it.
namespace game_client::shown_map {

/// The squares the client last said it shows. Nothing before that, and in a game without one.
auto declared() -> std::optional<point>&;

/// Takes the size a client now shows, or nothing for a new client that has not said one.
auto declare(std::optional<point> squares) -> void;

/// Moves a view that is too far ahead of a driven vehicle back, so that the player stays on a map
/// that became smaller. Only while the map reads input: a menu or the look cursor holds the view
/// and puts it back when it closes.
auto keep_driver_on_map() -> void;

/// The squares the player sees: the declared ones, never more than the terrain window has.
auto size() -> point;

/// How far the middle of the view may be from the player, so that at least two squares are left
/// between the player and the edge.
auto maximum_offset() -> point;

} // namespace game_client::shown_map
