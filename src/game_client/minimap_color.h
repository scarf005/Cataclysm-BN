#pragma once

#include "color.h"

namespace game_client {

/// The colour that fills a minimap cell of a protocol client, which has no pixels. It is the one
/// BN's tiles minimap gives `color` (`curses_color_to_SDL`): its foreground, or its background
/// where the foreground is black, and brighter if it is bold.
auto minimap_fill(const nc_color& color) -> nc_color;

} // namespace game_client
