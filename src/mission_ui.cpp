#include "avatar.h"
#include "game.h" // IWYU pragma: associated

#include <algorithm>
#include <array>
#include <map>
#include <ranges>
#include <string>
#include <vector>

#include "avatar.h"
#include "calendar.h"
#include "color.h"
#include "debug.h"
#include "engine_client/engine_client_component.h"
#include "input.h"
#include "game/mission.h"
#include "npc.h"
#include "output.h"
#include "utils/string_formatter.h"
#include "utils/string_utils.h"
#include "translations.h"
#include "ui.h"
#include "ui_manager.h"

void game::list_missions()
{
    catacurses::window w_missions;

    enum class tab_mode : int {
        TAB_ACTIVE = 0,
        TAB_COMPLETED,
        TAB_FAILED,
        NUM_TABS,
        FIRST_TAB = 0,
        LAST_TAB = NUM_TABS - 1
    };
    tab_mode tab = tab_mode::FIRST_TAB;
    size_t selection = 0;
    int entries_per_page = 0;
    input_context ctxt( "MISSIONS" );
    ctxt.register_cardinal();
    ctxt.register_action( "CONFIRM" );
    ctxt.register_action( "QUIT" );
    ctxt.register_action( "HELP_KEYBINDINGS" );

    ui_adaptor ui;
    ui.on_screen_resize( [&]( ui_adaptor & ui ) {
        w_missions = new_centered_win( FULL_SCREEN_HEIGHT, FULL_SCREEN_WIDTH );

        // content ranges from y=3 to FULL_SCREEN_HEIGHT - 2
        entries_per_page = FULL_SCREEN_HEIGHT - 4;

        ui.position_from_window( w_missions );
    } );
    ui.mark_resize();

    std::vector<mission *> umissions;

    struct tab_name {
        tab_mode mode;
        const char *id;
        const char *label;
    };
    static constexpr auto tab_names = std::array{
        tab_name{ tab_mode::TAB_ACTIVE, "active", translate_marker( "ACTIVE MISSIONS" ) },
        tab_name{ tab_mode::TAB_COMPLETED, "completed", translate_marker( "COMPLETED MISSIONS" ) },
        tab_name{ tab_mode::TAB_FAILED, "failed", translate_marker( "FAILED MISSIONS" ) },
    };
    static const auto nope = std::map<tab_mode, std::string> {
        { tab_mode::TAB_ACTIVE, translate_marker( "You have no active missions!" ) },
        { tab_mode::TAB_COMPLETED, translate_marker( "You haven't completed any missions!" ) },
        { tab_mode::TAB_FAILED, translate_marker( "You haven't failed any missions!" ) }
    };
    const auto format_tokenized_description = []( const std::string & description,
    const std::vector<std::pair<int, itype_id>> &rewards ) {
        auto formatted_description = description;
        for( const auto &reward : rewards ) {
            const auto token = "<reward_count:" + reward.second.str() + ">";
            formatted_description = replace_all( formatted_description, token,
                                                 string_format( "%d", reward.first ) );
        }
        return formatted_description;
    };
    const auto remaining_time = [&]( const time_point & deadline ) -> std::string {
        const auto remaining = deadline - calendar::turn;
        if( remaining <= 0_turns )
        {
            return _( "None!" );
        }
        return u.has_watch() ? to_string( remaining ) : to_string_approx( remaining );
    };
    const auto for_npc_of = []( const mission & miss ) -> std::string {
        if( miss.get_npc_id().is_valid() )
        {
            if( npc *npc_ = g->find_npc( miss.get_npc_id() ) ) {
                return string_format( _( " for %s" ), npc_->disp_name() );
            }
        }
        return {};
    };

    ui.on_redraw( [&]( const ui_adaptor & ) {
        werase( w_missions );
        // entries_per_page * page number
        const int top_of_page = entries_per_page * ( selection / entries_per_page );
        const int bottom_of_page =
            std::min( top_of_page + entries_per_page - 1, static_cast<int>( umissions.size() ) - 1 );

        for( int i = 3; i < FULL_SCREEN_HEIGHT - 1; i++ ) {
            mvwputch( w_missions, point( 30, i ), BORDER_COLOR, LINE_XOXO );
        }

        const auto tabs = tab_names | std::views::transform( []( const auto & entry ) {
            return std::pair{ entry.mode, std::string{ _( entry.label ) } };
        } ) | std::ranges::to<std::vector>();
        draw_tabs( w_missions, tabs, tab );
        draw_border_below_tabs( w_missions );

        mvwputch( w_missions, point( 30, 2 ), BORDER_COLOR,
                  tab == tab_mode::TAB_COMPLETED ? ' ' : LINE_OXXX ); // ^|^
        mvwputch( w_missions, point( 30, FULL_SCREEN_HEIGHT - 1 ), BORDER_COLOR, LINE_XXOX ); // _|_

        draw_scrollbar( w_missions, selection, entries_per_page, umissions.size(), point( 0, 3 ) );

        for( int i = top_of_page; i <= bottom_of_page; i++ ) {
            const auto miss = umissions[i];
            const nc_color col = u.get_active_mission() == miss ? c_light_green : c_white;
            const int y = i - top_of_page + 3;
            trim_and_print( w_missions, point( 1, y ), 28,
                            static_cast<int>( selection ) == i ? hilite( col ) : col,
                            miss->name() );
        }

        if( selection < umissions.size() ) {
            const auto miss = umissions[selection];
            const nc_color col = u.get_active_mission() == miss ? c_light_green : c_white;
            const auto for_npc = for_npc_of( *miss );

            int y = 3;
            y += fold_and_print( w_missions, point( 31, y ), getmaxx( w_missions ) - 33, col,
                                 miss->name() + for_npc );

            y++;
            if( !miss->get_description().empty() ) {
                y += fold_and_print( w_missions, point( 31, y ), getmaxx( w_missions ) - 33, c_white,
                                     format_tokenized_description( miss->get_description(), miss->get_likely_rewards() ) );
            }
            if( miss->has_deadline() ) {
                const time_point deadline = miss->get_deadline();
                mvwprintz( w_missions, point( 31, ++y ), c_white, _( "Deadline: %s" ), to_string( deadline ) );

                if( tab != tab_mode::TAB_COMPLETED ) {
                    // There's no point in displaying this for a completed mission.
                    // @ TODO: But displaying when you completed it would be useful.
                    mvwprintz( w_missions, point( 31, ++y ), c_white, _( "Time remaining: %s" ),
                               remaining_time( deadline ) );
                }
            }
            if( miss->has_target() ) {
                const tripoint_abs_omt pos = u.abs_omt_pos();
                // TODO: target does not contain a z-component, targets are assumed to be on z=0
                mvwprintz( w_missions, point( 31, ++y ), c_white, _( "Target: %s   You: %s" ),
                           miss->get_target().to_string(), pos.to_string() );
            }
        } else {
            mvwprintz( w_missions, point( 31, 4 ), c_light_red, _( nope.at( tab ) ) );
        }

        wnoutrefresh( w_missions );
    } );

    const auto mission_row_id = []( const mission & miss ) { return "mission:" + std::to_string( miss.get_id() ); };
    const auto screen = engine_client::screen_scope( ctxt, "missions", { .view = [&]( const engine_client::boundary_state & )
    {
        namespace ec = engine_client;
        const auto row_of = [&]( mission * miss ) {
            return ec::row{ .id = mission_row_id( *miss ), .label = miss->name(), .color = u.get_active_mission() == miss ? string_from_color( c_light_green ) : std::string{} };
        };
        // The selected mission's facts, as the native pane beside the list prints them.
        auto detail = std::string{};
        if( selection < umissions.size() ) {
            auto &miss = *umissions[selection];
            detail = miss.name() + for_npc_of( miss );
            if( !miss.get_description().empty() ) {
                detail += "\n\n" + format_tokenized_description( miss.get_description(),
                          miss.get_likely_rewards() );
            }
            if( miss.has_deadline() ) {
                detail += "\n" + string_format( _( "Deadline: %s" ), to_string( miss.get_deadline() ) );
                if( tab != tab_mode::TAB_COMPLETED ) {
                    detail += "\n" + string_format( _( "Time remaining: %s" ), remaining_time( miss.get_deadline() ) );
                }
            }
            if( miss.has_target() ) {
                detail += "\n" + string_format( _( "Target: %s   You: %s" ), miss.get_target().to_string(),
                                                u.abs_omt_pos().to_string() );
            }
        }
        return ec::screen_view{
            .title = _( "Missions" ),
            .root = ec::tabs( {
                .id = "missions:tabs",
                .tabs = tab_names | std::views::transform( [&]( const tab_name & entry )
                {
                    return ec::tab_entry{ .id = entry.id, .label = _( entry.label ), .selected = entry.mode == tab };
                } ) | std::ranges::to<std::vector>(),
                .select = "missions:tab",
                .child = ec::split( {
                    .id = "missions", .relation = "detail",
                    .children = ec::children_of(
                    ec::list( {
                        .id = "missions:rows",
                        .rows = umissions | std::views::transform( row_of ) | std::ranges::to<std::vector>(),
                        .selection = "single", .activate = "missions:pick", .empty = _( nope.at( tab ) ),
                    } ),
                    ec::component{ .id = "missions:detail", .body = ec::text_body{ .markup = detail } } ),
                } ),
            } ),
            .affordances = {
                ec::invoke_affordance( { .id = "missions:tab", .label = _( "Show" ), .args = { .row = ec::row_shape{ .component_id = "missions:tabs" } } } ),
                ec::invoke_affordance( { .id = "missions:pick", .label = _( "Select" ), .args = { .row = ec::row_shape{ .component_id = "missions:rows" } }, .role = "select" } ),
            },
            .focus_component = "missions:rows",
            .focus_row = selection < umissions.size() ? mission_row_id( *umissions[selection] ) : std::string{},
        };
    }
                                                                       } );

    while( true ) {
        umissions.clear();
        if( tab < tab_mode::FIRST_TAB || tab >= tab_mode::NUM_TABS ) {
            debugmsg( "The sanity check failed because tab=%d", static_cast<int>( tab ) );
            tab = tab_mode::FIRST_TAB;
        }
        switch( tab ) {
            case tab_mode::TAB_ACTIVE:
                umissions = u.get_active_missions();
                break;
            case tab_mode::TAB_COMPLETED:
                umissions = u.get_completed_missions();
                break;
            case tab_mode::TAB_FAILED:
                umissions = u.get_failed_missions();
                break;
            default:
                break;
        }
        if( ( !umissions.empty() && selection >= umissions.size() ) ||
            ( umissions.empty() && selection != 0 ) ) {
            debugmsg( "Sanity check failed: selection=%d, size=%d", static_cast<int>( selection ),
                      static_cast<int>( umissions.size() ) );
            selection = 0;
        }
        ui_manager::redraw();
        auto action = ctxt.handle_input();
        // A client shows a tab, or moves the cursor to a mission; Enter on it is the native CONFIRM.
        if( const auto call = engine_client::invoked( ctxt.get_raw_input() ); call && call->args.row ) {
            const auto &row = *call->args.row;
            if( call->affordance_id == "missions:tab" ) {
                if( const auto found = std::ranges::find( tab_names, row, &tab_name::id );
                    found != tab_names.end() ) {
                    tab = found->mode;
                    selection = 0;
                }
                continue;
            }
            if( call->affordance_id == "missions:pick" ) {
                const auto found = std::ranges::find( umissions, row, [&]( const mission * miss ) { return mission_row_id( *miss ); } );
                if( found == umissions.end() ) {
                    continue;
                }
                selection = static_cast<size_t>( std::distance( umissions.begin(), found ) );
                if( !call->activates ) {
                    continue;
                }
                action = "CONFIRM";
            }
        }
        if( action == "RIGHT" ) {
            tab = static_cast<tab_mode>( static_cast<int>( tab ) + 1 );
            if( tab >= tab_mode::NUM_TABS ) {
                tab = tab_mode::FIRST_TAB;
            }
            selection = 0;
        } else if( action == "LEFT" ) {
            tab = static_cast<tab_mode>( static_cast<int>( tab ) - 1 );
            if( tab < tab_mode::FIRST_TAB ) {
                tab = tab_mode::LAST_TAB;
            }
            selection = 0;
        } else if( action == "DOWN" ) {
            selection++;
            if( selection >= umissions.size() ) {
                selection = 0;
            }
        } else if( action == "UP" ) {
            if( selection == 0 ) {
                selection = umissions.empty() ? 0 : umissions.size() - 1;
            } else {
                selection--;
            }
        } else if( action == "CONFIRM" ) {
            if( tab == tab_mode::TAB_ACTIVE && selection < umissions.size() ) {
                u.set_active_mission( *umissions[selection] );
            }
            break;
        } else if( action == "QUIT" ) {
            break;
        }
    }
}
