#include "game_client/minimap_color.h"

#include "cursesdef.h"
#include "cursesport.h"

#include <array>

namespace game_client {

auto minimap_fill(const nc_color& color) -> nc_color {
    const auto pair = cata_cursesport::colorpairs[color.to_color_pair_index()];
    const auto base = pair.FG != catacurses::black ? pair.FG : pair.BG;
    // For each base colour, the pair of `init_colors` with black letters on it.
    static constexpr auto filled_pairs = std::array{30, 9, 10, 14, 11, 13, 12, 8};
    const auto filled = nc_color::from_color_pair_index(filled_pairs[base]);
    // A blinking background is the bright one.
    return color.is_bold() ? filled.blink() : filled;
}

} // namespace game_client
