#pragma once
#if !(defined(TILES) || defined(_WIN32))

#include "hsv_color.h"
#include "color_loader.h"
#include "cursesdef.h"

namespace ncurses
{

/// The colors that `init_pair` gave a color pair.
struct pairs {
    catacurses::base_color FG;
    catacurses::base_color BG;
};

auto color_to_RGB( const nc_color &color ) -> RGBColor;
/// The colors of the pair that `color` draws with.
auto color_pair( const nc_color &color ) -> pairs;

} // namespace ncurses

#endif