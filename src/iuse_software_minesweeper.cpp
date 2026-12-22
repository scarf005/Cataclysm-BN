#include "iuse_software_minesweeper.h"

#include <algorithm>
#include <array>
#include <functional>
#include <optional>
#include <ranges>
#include <string>
#include <variant>
#include <vector>

#include "catacharset.h"
#include "color.h"
#include "cursesdef.h"
#include "engine_client/engine_client_component.h"
#include "engine_client/engine_client_state.h"
#include "input.h"
#include "output.h"
#include "math/point.h"
#include "rng.h"
#include "utils/string_formatter.h"
#include "string_input_popup.h"
#include "translations.h"
#include "ui.h"
#include "ui_manager.h"

namespace
{

/// The value of the square `at` of a board, or `fallback` where the board holds none, read
/// without adding the square to the board.
template<typename T>
auto square_value( const std::map<int, std::map<int, T>> &board, const point &at,
                   const T fallback ) -> T
{
    const auto row = board.find( at.y );
    if( row == board.end() ) {
        return fallback;
    }
    const auto found = row->second.find( at.x );
    return found == row->second.end() ? fallback : found->second;
}

/// How a square of the board is drawn, and what it is to a client.
struct square_look {
    char glyph = '?';
    nc_color color = c_red;
    std::string label;
};

} // namespace

minesweeper_game::minesweeper_game()
{
    min = point( 8, 8 );
    max = point_zero;
    offset = point_zero;
}

void minesweeper_game::new_level()
{
    auto set_num = [&]( const std::string & sType, int &iVal, const int iMin, const int iMax ) {
        const std::string desc = string_format( _( "Min: %d Max: %d" ), iMin, iMax );

        do {
            if( iVal < iMin || iVal > iMax ) {
                iVal = iMin;
            }

            string_input_popup()
            .title( sType )
            .width( 5 )
            .description( desc )
            .edit( iVal );
        } while( iVal < iMin || iVal > iMax );
    };

    uilist difficulty;
    difficulty.allow_cancel = false;
    difficulty.text = _( "Game Difficulty" );
    difficulty.entries.emplace_back( 0, true, 'b', _( "Beginner" ) );
    difficulty.entries.emplace_back( 1, true, 'i', _( "Intermediate" ) );
    difficulty.entries.emplace_back( 2, true, 'e', _( "Expert" ) );
    difficulty.entries.emplace_back( 3, true, 'c', _( "Custom" ) );
    difficulty.query();

    switch( difficulty.ret ) {
        case 0:
            level = point( 8, 8 );
            iBombs = 10;
            break;
        case 1:
            level = point( 16, 16 );
            iBombs = 40;
            break;
        case 2:
            level = point( 30, 16 );
            iBombs = 99;
            break;
        case 3:
        default:
            point new_level = min;

            set_num( _( "Level width:" ), new_level.x, min.x, max.x );
            set_num( _( "Level height:" ), new_level.y, min.y, max.y );

            const int area = new_level.x * new_level.y;
            int new_ibombs = area * 0.1;

            set_num( _( "Number of bombs:" ), new_ibombs, new_ibombs, area * 0.6 );

            level = new_level;
            iBombs = new_ibombs;
            break;
    }

    // NOLINTNEXTLINE(cata-use-named-point-constants)
    offset = ( max - level ) / 2 + point( 1, 1 );

    mLevel.clear();
    mLevelReveal.clear();

    int iRandX;
    int iRandY;
    for( int i = 0; i < iBombs; i++ ) {
        do {
            iRandX = rng( 0, level.x - 1 );
            iRandY = rng( 0, level.y - 1 );
        } while( mLevel[iRandY][iRandX] == bomb );

        mLevel[iRandY][iRandX] = bomb;
    }

    for( int y = 0; y < level.y; y++ ) {
        for( int x = 0; x < level.x; x++ ) {
            if( mLevel[y][x] == bomb ) {
                for( point p : closest_points_first<point>( {x, y}, 1 ) ) {
                    if( p.x >= 0 && p.x < level.x && p.y >= 0 && p.y < level.y ) {
                        if( mLevel[p.y][p.x] != bomb ) {
                            mLevel[p.y][p.x]++;
                        }
                    }
                }
            }
        }
    }
}

bool minesweeper_game::check_win()
{
    for( int y = 0; y < level.y; y++ ) {
        for( int x = 0; x < level.x; x++ ) {
            if( ( mLevelReveal[y][x] == flag || mLevelReveal[y][x] == unknown ) &&
                mLevel[y][x] != bomb ) {
                return false;
            }
        }
    }

    return true;
}

int minesweeper_game::start_game()
{
    catacurses::window w_minesweeper_border;
    catacurses::window w_minesweeper;

    ui_adaptor ui;
    ui.on_screen_resize( [&]( ui_adaptor & ui ) {
        const point iCenter( TERMX > FULL_SCREEN_WIDTH ? ( TERMX - FULL_SCREEN_WIDTH ) / 2 : 0,
                             TERMY > FULL_SCREEN_HEIGHT ? ( TERMY - FULL_SCREEN_HEIGHT ) / 2 : 0 );

        w_minesweeper_border = catacurses::newwin( FULL_SCREEN_HEIGHT, FULL_SCREEN_WIDTH,
                               iCenter );
        w_minesweeper = catacurses::newwin( FULL_SCREEN_HEIGHT - 2, FULL_SCREEN_WIDTH - 2,
                                            iCenter + point_south_east );
        max = point( FULL_SCREEN_WIDTH - 4, FULL_SCREEN_HEIGHT - 4 );
        ui.position_from_window( w_minesweeper_border );
    } );
    ui.mark_resize();

    input_context ctxt( "MINESWEEPER" );
    ctxt.register_cardinal();
    ctxt.register_action( "NEW" );
    ctxt.register_action( "FLAG" );
    ctxt.register_action( "CONFIRM" );
    ctxt.register_action( "QUIT" );
    ctxt.register_action( "HELP_KEYBINDINGS" );

    static const std::array<nc_color, 9> aColors = {{
            c_white,
            c_light_gray,
            c_cyan,
            c_blue,
            c_light_blue,
            c_green,
            c_magenta,
            c_red,
            c_yellow
        }
    };

    int iScore = 5;

    point pl;

    bool started = false;
    bool boom = false;

    // What the square `at` shows: hidden, flagged, or its count of mines around it once seen, and
    // every mine after one went off.
    const auto look_of = [&]( const point & at ) -> square_look {
        const auto num = square_value( mLevel, at, 0 );
        switch( square_value( mLevelReveal, at, unknown ) )
        {
            case unknown:
                if( boom && num == bomb ) {
                    return { .glyph = '*', .color = h_red, .label = _( "Mine" ) };
                }
                return { .glyph = '#', .color = c_white, .label = _( "Hidden" ) };
            case flag:
                return { .glyph = '!', .color = boom && num == bomb ? h_red : c_yellow, .label = _( "Flagged" ) };
            case seen:
                if( num == bomb ) {
                    return { .glyph = '*', .color = boom ? h_red : c_red, .label = _( "Mine" ) };
                } else if( num == 0 ) {
                    return { .glyph = ' ', .color = aColors[num], .label = _( "Clear" ) };
                } else if( num >= 1 && num <= 8 ) {
                    return {
                        .glyph = static_cast<char>( '0' + num ), .color = aColors[num],
                        .label = std::to_string( num ),
                    };
                }
                break;
        }
        return {};
    };

    ui.on_redraw( [&]( const ui_adaptor & ) {
        werase( w_minesweeper_border );
        draw_border( w_minesweeper_border );

        std::vector<std::string> shortcuts;
        shortcuts.emplace_back( _( "<n>ew level" ) );
        shortcuts.emplace_back( _( "<f>lag" ) );
        shortcuts.emplace_back( _( "<q>uit" ) );

        int iWidth = 0;
        for( auto &shortcut : shortcuts ) {
            if( iWidth > 0 ) {
                iWidth += 1;
            }
            iWidth += utf8_width( shortcut );
        }

        int iPos = FULL_SCREEN_WIDTH - iWidth - 1;
        for( auto &shortcut : shortcuts ) {
            shortcut_print( w_minesweeper_border, point( iPos, 0 ), c_white, c_light_green, shortcut );
            iPos += utf8_width( shortcut ) + 1;
        }

        mvwputch( w_minesweeper_border, point( 2, 0 ), hilite( c_white ), _( "Minesweeper" ) );

        wnoutrefresh( w_minesweeper_border );

        if( !started ) {
            return;
        }

        werase( w_minesweeper );
        draw_custom_border( w_minesweeper, 1, 1, 1, 1, 1, 1, 1, 1, BORDER_COLOR,
                            // NOLINTNEXTLINE(cata-use-named-point-constants)
                            offset + point( -1, -1 ), level.y + 2, level.x + 2 );
        for( int y = 0; y < level.y; ++y ) {
            for( int x = 0; x < level.x; ++x ) {
                const auto look = look_of( point( x, y ) );
                const auto col = !boom && pl == point( x, y ) ? hilite( look.color ) : look.color;
                mvwputch( w_minesweeper, offset + point( x, y ), col, look.glyph );
            }
        }
        wnoutrefresh( w_minesweeper );
    } );

    namespace ec = engine_client;
    // Each square a cell of the board, as drawn, with the cursor on the selected one until a mine
    // goes off; a client reveals the square it picks, and flags the one it picks otherwise, as the
    // native keys do at the cursor.
    const auto board = [&]() -> ec::component {
        auto cells = std::vector<ec::grid_cell> {};
        for( auto y = 0; y < level.y; ++y )
        {
            for( auto x = 0; x < level.x; ++x ) {
                const auto look = look_of( point( x, y ) );
                cells.push_back( {
                    .at = { .x = x, .y = y }, .id = ec::square_id( { .x = x, .y = y } ),
                    .glyph = std::string( 1, look.glyph ), .label = look.label,
                    .color = string_from_color( look.color ), .affordance = "minesweeper:reveal",
                    .selected = !boom && pl == point( x, y ),
                } );
            }
        }
        return {
            .id = "minesweeper:board", .affordances = { "minesweeper:reveal", "minesweeper:flag" },
            .body = ec::grid_body{
                .cols = level.x, .rows = level.y,
                .cursor = boom ? std::nullopt : std::optional{ ec::grid_point{ .x = pl.x, .y = pl.y } },
                .cells = std::move( cells ), .secondary = "minesweeper:flag",
            },
        };
    };
    const auto screen = ec::screen_scope( ctxt, "minesweeper", {
        .role = "screen",
        .view = [&]( const ec::boundary_state & ) -> ec::screen_view {
            if( !started )
            {
                return { .title = _( "Minesweeper" ) };
            }
            const auto flags = std::ranges::fold_left( mLevelReveal, 0, []( const int sum, const auto & row )
            {
                return sum + static_cast<int>( std::ranges::count( row.second | std::views::values, flag ) );
            } );
            const auto at_cursor = [&]( const std::string & id, const std::string & action )
            {
                return ec::invoke_affordance( {
                    .id = id, .label = ctxt.get_action_name( action ),
                    .args = { .row = ec::row_shape{ .component_id = "minesweeper:board" } },
                } );
            };
            return {
                .title = _( "Minesweeper" ),
                .root = ec::panel( {
                    .id = "minesweeper:status",
                    .stats = {
                        { .key = "mines", .label = _( "Mines" ), .value = std::to_string( iBombs ) },
                        {
                            .key = "flags", .label = _( "Flags" ), .value = std::to_string( flags ),
                            .max = std::to_string( iBombs ),
                        },
                    },
                    .child = board(),
                } ),
                .affordances = {
                    at_cursor( "minesweeper:reveal", "CONFIRM" ), at_cursor( "minesweeper:flag", "FLAG" ),
                },
                .focus_component = "minesweeper:board",
                .focus_row = ec::square_id( { .x = pl.x, .y = pl.y } ),
            };
        },
    } );

    std::function<void ( point )> rec_reveal = [&]( point  pt ) {
        if( mLevelReveal[pt.y][pt.x] == unknown || mLevelReveal[pt.y][pt.x] == flag ) {
            mLevelReveal[pt.y][pt.x] = seen;

            if( mLevel[pt.y][pt.x] == 0 ) {
                for( point p : closest_points_first( pt, 1 ) ) {
                    if( p.x >= 0 && p.x < level.x && p.y >= 0 && p.y < level.y ) {
                        if( mLevelReveal[p.y][p.x] != seen ) {
                            rec_reveal( p );
                        }
                    }
                }
            }
        }
    };

    const auto &reveal_all = [&]() {
        for( int y = 0; y < level.y; ++y ) {
            for( int x = 0; x < level.x; ++x ) {
                if( mLevelReveal[y][x] == unknown || ( mLevelReveal[y][x] == flag && mLevel[y][x] != bomb ) ) {
                    mLevelReveal[y][x] = seen;
                }
            }
        }
    };

    std::string action = "NEW";

    do {
        if( action == "NEW" ) {
            new_level();

            pl = point_zero;

            started = true;
            boom = false;
        }

        if( check_win() ) {
            reveal_all();
            ui.invalidate_ui();
            popup_top( _( "Congratulations, you won!" ) );

            iScore = 30;

            action = "QUIT";
        } else {
            ui_manager::redraw();
            action = ctxt.handle_input();
            // The square a client picks is revealed or flagged as if the cursor had been moved
            // onto it first.
            if( const auto call = ec::invoked( ctxt.get_raw_input() ); call && call->args.row &&
                ( call->affordance_id == "minesweeper:reveal" || call->affordance_id == "minesweeper:flag" ) ) {
                const auto picked = board();
                if( const auto *const cell = ec::cell_of( std::get<ec::grid_body>( picked.body ),
                                             *call->args.row ) ) {
                    pl = point( cell->at.x, cell->at.y );
                    action = call->affordance_id == "minesweeper:reveal" ? "CONFIRM" : "FLAG";
                }
            }
        }

        if( const std::optional<tripoint_rel_ms> vec = ctxt.get_direction( action ) ) {
            const point newp = pl + vec->xy().raw();
            if( half_open_rectangle<point>( point_zero, level ).contains( newp ) ) {
                pl = newp;
            }
        } else if( action == "FLAG" ) {
            if( mLevelReveal[pl.y][pl.x] == unknown ) {
                mLevelReveal[pl.y][pl.x] = flag;
            } else if( mLevelReveal[pl.y][pl.x] == flag ) {
                mLevelReveal[pl.y][pl.x] = unknown;
            }
        } else if( action == "CONFIRM" ) {
            if( mLevelReveal[pl.y][pl.x] != seen ) {
                if( mLevel[pl.y][pl.x] == bomb ) {
                    boom = true;
                    reveal_all();
                    ui.invalidate_ui();
                    popup_top( _( "Boom, you're dead!  Better luck next time." ) );
                    action = "QUIT";
                } else if( mLevelReveal[pl.y][pl.x] == unknown ) {
                    rec_reveal( pl );
                }
            }
        }
    } while( action != "QUIT" );

    return iScore;
}

