#include "animation.h"
#include "engine_client/engine_client_presentation.h"

#include "avatar.h"
#include "coordinates.h"
#include "cursesdef.h"
#include "enums.h"
#include "game.h"
#include "game_constants.h"
#include "map_memory.h"
#include "map/map.h"
#include "map/mapdata.h"
#include "output.h"
#include "math/point.h"
#include "translations.h"
#include "travel/travel_destination.h"
#include "type_id.h"
#include "weather/weather.h"

#include <algorithm>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace
{

auto has_memorized_terrain_at( avatar &you, map &/*here*/, const tripoint_bub_ms &target ) -> bool
{
    if( !you.should_show_map_memory() ) {
        return false;
    }

    const auto abs_target = bub_to_abs( target );
    return ter_str_id( you.get_terrain_tile( abs_target ).tile ).is_valid() ||
           ter_str_id( you.get_memorized_tile( abs_target ).tile ).is_valid();
}

// Convert p to screen position relative to u's current position and view
tripoint_rel_ms relative_view_pos( const avatar &u, const tripoint_bub_ms &p ) noexcept
{
    return p - ( u.bub_pos() + u.view_offset ) + point_rel_ms( POSX, POSY );
}

// Convert p to screen position relative to the current terrain view
tripoint_rel_ms relative_view_pos( const game &g, const tripoint_bub_ms &p ) noexcept
{
    return p - g.ter_view_p + point( POSX, POSY );
}

} // namespace

void explosion_handler::draw_explosion( const tripoint_bub_ms &p, const int r, const nc_color &col,
                                        const std::string &name )
{
    engine_client::presentation::record_explosion( { .at = p, .radius = r, .color = col, .tile = name } );
}

void explosion_handler::draw_custom_explosion( const tripoint_bub_ms &p,
        const std::map<tripoint_bub_ms, nc_color> &all_area,
        const std::string &exp_name )
{
    engine_client::presentation::record_custom_explosion( p, all_area, exp_name );
}

void game::draw_bullet( const tripoint_bub_ms &t, const int i,
                        const std::vector<tripoint_bub_ms> &/*trajectory*/,
                        const char bullet, const std::string &custom_sprite )
{
    engine_client::presentation::record_bullet( { .at = t, .index = i, .bullet = bullet, .custom_sprite = custom_sprite } );
}

/* Line drawing code, not really an animation but should be separated anyway */
namespace
{
void draw_line_curses( game &g, const tripoint_bub_ms &center,
                       const std::vector<tripoint_bub_ms> &ret,
                       bool noreveal )
{
    drawsq_params params = drawsq_params().highlight( true ).center( center );
    for( const tripoint_bub_ms &p : ret ) {
        const auto critter = g.critter_at( p, true );

        // NPCs and monsters get drawn with inverted colors
        if( critter && g.u.sees( *critter ) ) {
            critter->draw( g.w_terrain, center, true );
        } else if( noreveal && !g.u.sees( p ) ) {
            // Draw a meaningless symbol. Avoids revealing tile, but keeps feedback
            const char sym = '?';
            const nc_color col = c_dark_gray;
            const catacurses::window &w = g.w_terrain;
            const int k = p.x() + ( getmaxx( w ) / 2 ) - center.x();
            const int j = p.y() + ( getmaxy( w ) / 2 ) - center.y();
            mvwputch( w, point( k, j ), col, sym );
        } else {
            // This function reveals tile at p and writes it to the player's memory
            get_map().drawsq( g.w_terrain, p, params );
        }
    }
}
} //namespace

void game::draw_line( const tripoint_bub_ms &p, const tripoint_bub_ms &center,
                      const std::vector<tripoint_bub_ms> &points, bool noreveal )
{
    if( !noreveal && !avatar_knows_travel_destination( u, p ) &&
        !has_memorized_terrain_at( u, get_map(), p ) ) {
        return;
    }

    draw_line_curses( *this, center, points, noreveal );
}

namespace
{
void draw_line_curses( game &g, const std::vector<tripoint_bub_ms> &points )
{
    map &here = get_map();
    for( const tripoint_bub_ms &p : points ) {
        here.drawsq( g.w_terrain, p, drawsq_params().highlight( true ) );
    }

    const auto p = points.empty() ? tripoint {POSX, POSY, 0} :
                   relative_view_pos( g.u, points.back() ).raw();
    mvwputch( g.w_terrain, p.xy(), c_white, 'X' );
}
} //namespace

void draw_line_of( const draw_sprite_line_options &options )
{
    engine_client::presentation::record_line( options );
}

void game::draw_line( const tripoint_bub_ms &/*p*/, const std::vector<tripoint_bub_ms> &points )
{
    draw_line_curses( *this, points );
}

void game::draw_cursor( const tripoint_bub_ms &p )
{
    const auto rp = relative_view_pos( *this, p );
    mvwputch_inv( w_terrain, rp.xy().raw(), c_light_green, 'X' );
}

void game::draw_highlight( const tripoint_bub_ms & )
{
    // Do nothing
}

namespace
{
void draw_weather_curses( const catacurses::window &win, const weather_printable &w )
{
    for( const auto &drop : w.vdrops ) {
        mvwputch( win, point( drop.first, drop.second ), w.colGlyph, w.get_symbol() );
    }
}
} //namespace

void game::draw_weather( const weather_printable &w )
{
    draw_weather_curses( w_terrain, w );
}

namespace
{
void draw_sct_curses( const game &g )
{
    const auto off = relative_view_pos( g.u, tripoint_bub_ms::zero() );

    for( const auto &text : SCT.vSCT ) {
        const int dy = off.y() + text.getPosY();
        const int dx = off.x() + text.getPosX();

        if( !is_valid_in_w_terrain( point( dx, dy ) ) ) {
            continue;
        }

        const bool is_old = text.getStep() >= scrollingcombattext::iMaxSteps / 2;

        nc_color const col1 = msgtype_to_color( text.getMsgType( "first" ),  is_old );
        nc_color const col2 = msgtype_to_color( text.getMsgType( "second" ), is_old );

        mvwprintz( g.w_terrain, point( dx, dy ), col1, text.getText( "first" ) );
        wprintz( g.w_terrain, col2, text.getText( "second" ) );
    }
}
} //namespace

void game::draw_sct()
{
    draw_sct_curses( *this );
}

namespace
{
void draw_zones_curses( const catacurses::window &w, const zone_draw_options &options )
{
    nc_color    const col = invert_color( c_light_green );
    const bool has_points = !options.points.empty();
    if( has_points ) {
        std::ranges::for_each( options.points, [&]( const tripoint_bub_ms & location ) {
            mvwputch( w, point( location.x() - options.offset.x(), location.y() - options.offset.y() ),
                      col, '~' );
        } );
    } else {
        if( options.end.x() < options.start.x() || options.end.y() < options.start.y() ||
            options.end.z() < options.start.z() ) {
            return;
        }

        const std::string line( options.end.x() - options.start.x() + 1, '~' );
        const int x = options.start.x() - options.offset.x();

        for( int y = options.start.y(); y <= options.end.y(); ++y ) {
            mvwprintz( w, point( x, y - options.offset.y() ), col, line );
        }
    }

    const auto bounds = [&]() -> std::optional<std::pair<point_bub_ms, point_bub_ms>> {
        if( has_points )
        {
            const auto min_x = std::ranges::minmax_element( options.points, {}, [](
                const tripoint_bub_ms & p ) { return p.x(); } );
            const auto min_y = std::ranges::minmax_element( options.points, {}, [](
            const tripoint_bub_ms & p ) { return p.y(); } );
            return std::pair<point_bub_ms, point_bub_ms>( point_bub_ms( min_x.min->x(), min_y.min->y() ),
                    point_bub_ms( min_x.max->x(), min_y.max->y() ) );
        }
        return std::pair<point_bub_ms, point_bub_ms>( options.start.xy(), options.end.xy() );
    }();

    if( !bounds.has_value() ) {
        return;
    }

    const auto min_local = bounds->first;
    const auto max_local = bounds->second;
    const int width = max_local.x() - min_local.x() + 1;
    const int height = max_local.y() - min_local.y() + 1;
    if( width <= 0 || height <= 0 ) {
        return;
    }

    const std::string label = string_format( _( "(%dx%d)" ), width, height );
    const point center_local( ( min_local.x() + max_local.x() ) / 2,
                              ( min_local.y() + max_local.y() ) / 2 );
    const auto label_pos = point(
                               std::clamp( center_local.x - static_cast<int>( label.size() ) / 2,
                                           0, getmaxx( w ) - static_cast<int>( label.size() ) ),
                               std::clamp( center_local.y - options.offset.y(), 0,
                                           getmaxy( w ) - 1 ) );
    mvwprintz( w, label_pos, c_white, label );
}
} //namespace

void game::draw_zones( const zone_draw_options &options )
{
    draw_zones_curses( w_terrain, options );
}

void game::draw_radiation_override( const tripoint_bub_ms &, const int )
{
}

void game::draw_terrain_override( const tripoint_bub_ms &, const ter_id & )
{
}

void game::draw_furniture_override( const tripoint_bub_ms &, const furn_id & )
{
}

void game::draw_graffiti_override( const tripoint_bub_ms &, const bool )
{
}

void game::draw_trap_override( const tripoint_bub_ms &, const trap_id & )
{
}

void game::draw_field_override( const tripoint_bub_ms &, const field_type_id & )
{
}

void game::draw_below_override( const tripoint_bub_ms &, const bool )
{
}
