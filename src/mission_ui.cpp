#include "avatar.h"
#include "game.h" // IWYU pragma: associated

#include <algorithm>
#include <array>
#include <map>
#include <ranges>
#include <string>
#include <vector>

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

void game::list_missions()
{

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
    input_context ctxt( "MISSIONS" );
    ctxt.register_cardinal();
    ctxt.register_action( "CONFIRM" );
    ctxt.register_action( "QUIT" );
    ctxt.register_action( "HELP_KEYBINDINGS" );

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
