#include "color.h"
#include "game/perk.h"

#include "character.h"
#include "cursesdef.h"
#include "engine_client/engine_client_component.h"
#include "flag.h"
#include "game_inventory.h"
#include "utils/generic_factory.h"
#include "generic_readers.h"
#include "iexamine.h"
#include "input.h"
#include "item.h"
#include "itype.h"
#include "json.h"
#include "messages.h"
#include "output.h"
#include "player.h"
#include "math/point.h"
#include "requirements.h"
#include "skill.h"
#include "utils/string_formatter.h"
#include "utils/string_utils.h"
#include "translations.h"
#include "type_id.h"
#include "ui.h"
#include "uistate.h"

#include <algorithm>
#include <numeric>
#include <ranges>
#include <string>
#include <type_traits>
#include <vector>

void draw_perk_menu( Character &player )
{
    int current_category = 0;
    int num_categories = 0;
    int list_position = 0;

    // Define all relevant variables
    std::vector<std::string> all_categories;
    std::map<std::string, std::vector<perk_id>> perks_by_category;
    for( const auto &perk : player.get_perks() ) {
        if( perk->is_hidden() ) {
            continue;
        }
        std::string perk_cat = perk->get_category();
        if( perks_by_category.contains( perk_cat ) ) {
            perks_by_category[perk_cat].push_back( perk );
        } else {
            all_categories.push_back( perk_cat );
            perks_by_category[perk_cat] = { perk };
        }
    }
    num_categories = all_categories.size();
    if( num_categories == 0 ) {
        popup( "You have no perks to examine" );
        return;
    }

    input_context ctxt( "PERKS" );
    ctxt.register_action( "QUIT" );
    ctxt.register_action( "UP" );
    ctxt.register_action( "DOWN" );
    ctxt.register_action( "PAGE_UP", to_translation( "Scroll Description Up" ) );
    ctxt.register_action( "PAGE_DOWN", to_translation( "Scroll Description Down" ) );
    ctxt.register_action( "PREV_TAB" );
    ctxt.register_action( "NEXT_TAB" );
    ctxt.register_action( "HELP_KEYBINDINGS" );

    // A category is named by its name in the perk data, and a perk by its id.
    const auto category_id = []( const std::string & category ) { return "category:" + category; };
    const auto perk_row_id = []( const perk_id & id ) { return "perk:" + id.str(); };
    const auto screen = engine_client::screen_scope( ctxt, "perks", { .view = [&]( const engine_client::boundary_state & )
    {
        namespace ec = engine_client;
        const auto &cat_perks = perks_by_category.at( all_categories[current_category] );
        const auto at = static_cast<size_t>( list_position );
        return ec::screen_view{
            .title = _( "Perks" ),
            .root = ec::tabs( {
                .id = "perks:tabs",
                .tabs = std::views::iota( 0, num_categories ) | std::views::transform( [&]( const int index )
                {
                    return ec::tab_entry{ .id = category_id( all_categories[index] ), .label = all_categories[index], .selected = index == current_category };
                } ) | std::ranges::to<std::vector>(),
                .select = "perks:category",
                .child = ec::split( {
                    .id = "perks", .relation = "detail",
                    .children = ec::children_of(
                    ec::list( {
                        .id = "perks:rows",
                        .rows = cat_perks | std::views::transform( [&]( const perk_id & id )
                        {
                            return ec::row{ .id = perk_row_id( id ), .label = id->get_name() };
                        } ) | std::ranges::to<std::vector>(),
                        .selection = "single", .activate = "perks:perk",
                    } ),
                    ec::component{ .id = "perks:detail", .body = ec::text_body{ .markup = at < cat_perks.size() ? replace_colors( cat_perks[at]->get_description() ) : std::string{} } } ),
                } ),
            } ),
            .affordances = {
                ec::invoke_affordance( { .id = "perks:category", .label = _( "Show" ), .args = { .row = ec::row_shape{ .component_id = "perks:tabs" } } } ),
                ec::invoke_affordance( { .id = "perks:perk", .label = _( "Select" ), .args = { .row = ec::row_shape{ .component_id = "perks:rows" } }, .role = "select" } ),
            },
            .focus_component = "perks:rows",
            .focus_row = at < cat_perks.size() ? perk_row_id( cat_perks[at] ) : std::string{},
        };
    }
                                                                    } );

    while( true ) {
        const auto list_lines = static_cast<int>( perks_by_category.at(
                                    all_categories[current_category] ).size() );
        const std::string action = ctxt.handle_input();
        // A client shows a category or moves the cursor to a perk, as the native tab and arrow keys do.
        if( const auto call = engine_client::invoked( ctxt.get_raw_input() ); call && call->args.row ) {
            const auto &row = *call->args.row;
            if( call->affordance_id == "perks:category" ) {
                const auto found = std::ranges::find( all_categories, row, category_id );
                if( found != all_categories.end() ) {
                    current_category = static_cast<int>( std::distance( all_categories.begin(), found ) );
                    list_position = 0;
                }
            } else if( call->affordance_id == "perks:perk" ) {
                const auto &cat_perks = perks_by_category.at( all_categories[current_category] );
                const auto found = std::ranges::find( cat_perks, row, perk_row_id );
                if( found != cat_perks.end() ) {
                    list_position = static_cast<int>( std::distance( cat_perks.begin(), found ) );
                }
            }
            continue;
        }
        if( action == "UP" ) {
            list_position -= 1;
            if( list_position < 0 ) { list_position = list_lines - 1; }
        } else if( action == "DOWN" ) {
            list_position += 1;
            if( list_position > list_lines - 1 ) { list_position = 0; }
        } else if( action == "NEXT_TAB" ) {
            list_position = 0;
            current_category += 1;
            if( current_category > num_categories - 1 ) { current_category = 0; }
        } else if( action == "PREV_TAB" ) {
            list_position = 0;
            current_category -= 1;
            if( current_category < 0 ) { current_category = num_categories - 1; }
        } else if( action == "QUIT" ) {
            return;
        }
    }
}
