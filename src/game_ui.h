#pragma once

#include "math/point.h"

namespace game_ui
{
void init_ui();
/// Resizes the headless protocol engine's memory terminal as a window resize would, so the terrain
/// window shows `cells`.
auto resize_terrain_window( point cells ) -> void;
} // namespace game_ui
