#pragma once

#include <map>
#include <string>
#include <vector>

#include "color.h"
#include "coordinates.h"

namespace explosion_handler
{
void draw_explosion( const tripoint_bub_ms &p, int radius, const nc_color &col,
                     const std::string &exp_name );
void draw_custom_explosion( const tripoint_bub_ms &p,
                            const std::map<tripoint_bub_ms, nc_color> &area,
                            const std::string &exp_name );
} // namespace explosion_handler

struct draw_sprite_line_options {
    const tripoint_bub_ms &p;
    const std::vector<tripoint_bub_ms> &points;
    /// Sprite for 0 degree angle (↑)
    std::string sprite;
    bool rotate = false;
};
/// Draw a line of sprites along the given points
void draw_line_of( const draw_sprite_line_options &options );
