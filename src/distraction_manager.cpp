#include "distraction_manager.h"

#include <functional>
#include <fstream>
#include <string>

#include "cata_utility.h"
#include "color.h"
#include "cursesdef.h"
#include "engine_client/engine_client_component.h"
#include "engine_client/settings_filter.h"
#include "input.h"
#include "json.h"
#include "output.h"
#include "utils/path_info.h"
#include "math/point.h"
#include "translations.h"
#include "uistate.h"
#include "fstream_utils.h"

#include <algorithm>
#include <ranges>

namespace
{
namespace ec = engine_client;

/// The components and affordances of the distractions manager.
constexpr auto distraction_rows = "distractions:rows";
constexpr auto distraction_select = "distractions:select";
} // namespace

namespace io
{
template<>
std::string enum_to_string<distraction_type>( distraction_type data )
{
    switch( data ) {
            // *INDENT-OFF*
        case distraction_type::alert: return "Alert";
        case distraction_type::noise: return "Noise";
        case distraction_type::pain: return "Pain";
        case distraction_type::attacked: return "Attacked";
        case distraction_type::hostile_spotted_far: return "Hostile Far";
        case distraction_type::hostile_spotted_near: return "Hostile Near";
        case distraction_type::talked_to: return "Talk";
        case distraction_type::asthma: return "Asthma";
        case distraction_type::weather_change: return "Weather Change";
            // *INDENT-ON*
        case distraction_type::num_distraction_type:
            break;
    }
    debugmsg( "Invalid distraction_type" );
    abort();
}
} // namespace io

namespace distraction_manager
{

static const std::map< distraction_type, std::pair< std::string, std::string> >
distraction_desc = {
    {distraction_type::noise,                { translate_marker( "Noise" ),                     translate_marker( "Interrupts you if you hear a noise." ) } },
    {distraction_type::pain,                 { translate_marker( "Pain" ),                      translate_marker( "Interrupts you if you feel pain." ) } },
    {distraction_type::attacked,             { translate_marker( "Attacked" ),                  translate_marker( "Interrupts you if you are hurt." ) } },
    {distraction_type::hostile_spotted_far,  { translate_marker( "Hostile Spotted" ),           translate_marker( "Interrupts you if you see an enemy." ) } },
    {distraction_type::hostile_spotted_near, { translate_marker( "Hostile Dangerously Close" ), translate_marker( "Interrupts you if an enemy comes within 5 squares." ) } },
    {distraction_type::talked_to,            { translate_marker( "Conversation" ),              translate_marker( "Interrupts you if someone starts a conversation." ) } },
    {distraction_type::asthma,               { translate_marker( "Asthma" ),                    translate_marker( "Interrupts you if you have an asthma attack." ) } },
    {distraction_type::weather_change,       { translate_marker( "Weather change" ),            translate_marker( "Interrupts you if the weather becomes dangerous." ) } }
};

void distraction_manager_gui::show()
{
    const int num_distractions = distraction_desc.size();
    std::vector<distraction_type> distractions_status;
    distractions_status.reserve( distraction_desc.size() );
    for( auto &dist : distraction_desc ) {
        distractions_status.emplace_back( dist.first );
    };

    int currentLine = 0;
    distraction_type cur_distraction = distractions_status[currentLine];

    input_context ctx{ "DISTRACTION_MANAGER" };
    ctx.register_cardinal();
    ctx.register_action( "QUIT" );
    ctx.register_action( "HELP_KEYBINDINGS" );
    ctx.register_action( "CONFIRM" );

    // A distraction is named by the name its setting is saved under.
    const auto row_id = []( const distraction_type type ) {
        return "distraction:" + io::enum_to_string<distraction_type>( type );
    };
    // The distractions with whether each interrupts the player, beside what the one under the
    // cursor does.
    auto search = ec::settings_filter( "distractions:filter" );
    const auto screen = ec::screen_scope( ctx, "distraction_manager", { .role = "screen", .view = [&]( const ec::boundary_state & )
    {
        auto rows = std::vector<ec::row> {};
        for( auto index = 0; index < num_distractions; ++index ) {
            const auto type = distractions_status[index];
            if( !search.visible( index ) || !distractions.contains( type ) ) {
                continue;
            }
            const auto ignored = distractions.at( type );
            const auto &[name, description] = distraction_desc.at( type );
            rows.push_back( {
                .id = row_id( type ), .label = _( name.c_str() ), .description = _( description.c_str() ), .selected = index == currentLine,
                .columns = { { .key = "status", .label = _( "Status" ), .value = ignored ? _( "Disabled" ) : _( "Enabled" ), .color = string_from_color( ignored ? c_red : c_light_green ) } },
                .toggled = !ignored,
            } );
        }
        return ec::screen_view{
            .title = _( "Distractions manager" ),
            .root = ec::split( {
                .id = "distractions", .relation = "detail", .active = distraction_rows,
                .children = ec::children_of(
                search.list( { .id = distraction_rows, .rows = std::move( rows ), .selection = "single", .activate = distraction_select } ),
                ec::component{ .id = "distractions:description", .body = ec::text_body{ .markup = search.no_matches() ? "" : _( distraction_desc.at( cur_distraction ).second.c_str() ) } } ),
            } ),
            .affordances = {
                search.offer(),
                ec::invoke_affordance( { .id = distraction_select, .label = _( "Select" ), .args = { .row = ec::row_shape{ .component_id = distraction_rows } }, .role = "select" } ),
            },
            .focus_component = distraction_rows,
.focus_row = search.no_matches() ? std::string{} :
            row_id( cur_distraction ),
        };
    }
                                                                      } );

    while( true ) {
        if( search.active() ) {
            search.refresh( distractions_status | std::views::transform( []( const auto type ) {
                return std::string{ _( distraction_desc.at( type ).first.c_str() ) };
            } ) | std::ranges::to<std::vector>(), currentLine );
        }
        cur_distraction = distractions_status[currentLine];
        auto currentAction = std::string{ ctx.handle_input() };

        // A client moves the cursor to a distraction, as the native keys do; Enter on it is the
        // native CONFIRM, which toggles it.
        if( const auto call = ec::invoked( ctx.get_raw_input() ); search.read( call ) ||
            search.navigate( currentAction, currentLine ) ) {
            continue;
        } else if( call && call->affordance_id == distraction_select && call->args.row ) {
            currentAction.clear();
            const auto found = std::ranges::find( distractions_status, *call->args.row, row_id );
            if( found != distractions_status.end() ) {
                currentLine = static_cast<int>( found - distractions_status.begin() );
                cur_distraction = *found;
                if( call->activates ) {
                    currentAction = "CONFIRM";
                }
            }
        }

        if( currentAction == "QUIT" ) {
            save();
            break;
        }

        if( currentAction == "UP" ) {
            currentLine = modulo( currentLine - 1, num_distractions );
        } else if( currentAction == "DOWN" ) {
            currentLine = modulo( currentLine + 1, num_distractions );
        } else if( currentAction == "CONFIRM" && !search.no_matches() ) {
            // This will change status color and status text
            distractions[cur_distraction] = !distractions[cur_distraction];
        }
    }
}

bool distraction_manager_gui::is_ignored( distraction_type &distract )
{
    // If it doesn't exist it'll create one with a null/false value which works fine for us.
    return distractions[distract];
}

bool distraction_manager_gui::save()
{
    auto file = PATH_INFO::distraction();

    return write_to_file( file, [&]( std::ostream & fout ) {
        JsonOut jout( fout, true );
        distraction_manager_gui::serialize( jout );

    }, _( "distraction manager configuration" ) );
}

void distraction_manager_gui::load()
{
    distractions.clear();
    for( int i = 0; i < static_cast<int>( distraction_type::num_distraction_type ); ++i ) {
        distractions.emplace( static_cast<distraction_type>( i ), false );
    }

    std::ifstream distr;
    std::string file = PATH_INFO::distraction();

    distr.open( file.c_str(), std::ifstream::in | std::ifstream::binary );

    if( distr.good() ) {
        try {
            JsonIn jsin( distr );
            deserialize( jsin );
        } catch( const JsonError &e ) {
            debugmsg( "Error while loading distraction manager settings: %s", e.what() );
        }
    }

    distr.close();
}

void distraction_manager_gui::serialize( JsonOut &json ) const
{
    json.start_array();

    for( auto &elem : distractions ) {
        json.start_object();

        json.member( "Distraction Type", io::enum_to_string<distraction_type>( elem.first ) );
        json.member( "Bool", elem.second );

        json.end_object();
    }

    json.end_array();
}

void distraction_manager_gui::deserialize( JsonIn &jsin )
{
    jsin.start_array();
    while( !jsin.end_array() ) {
        JsonObject jo = jsin.get_object();

        if( !jo.has_string( "Distraction Type" ) ) {
            continue;
        }

        const distraction_type type_id = jo.get_enum_value<distraction_type>( "Distraction Type" );
        const bool boolean = jo.get_bool( "Bool" );

        distractions[type_id] = boolean;
    }
}

} // namespace distraction_manager

distraction_manager::distraction_manager_gui &get_distraction_manager()
{
    static distraction_manager::distraction_manager_gui staticSettings;
    return staticSettings;
}
