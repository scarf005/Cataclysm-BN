#pragma once

#include "math/point.h"

#include <optional>

/// How much of the map the player really sees. The terrain window of the headless engine stays
/// large enough for the main menu, and a protocol client shows only the middle of it.
namespace game_client::shown_map {

/// The squares the client last said it shows. Nothing before that, and in a game without one.
auto declared() -> std::optional<point>&;

/// Takes the size a client now shows. While the map reads input, a view that is moved ahead of a
/// driven vehicle moves back at once, so that the player stays on a smaller map.
auto declare(point squares) -> void;

/// The squares the player sees: the declared ones, never more than the terrain window has.
auto size() -> point;

/// How far the middle of the view may be from the player, so that at least two squares are left
/// between the player and the edge.
auto maximum_offset() -> point;

} // namespace game_client::shown_map
