#include "iexamine.h"

#include <algorithm>
#include <array>
#include <climits>
#include <cmath>
#include <cstdlib>
#include <iterator>
#include <map>
#include <memory>
#include <ranges>
#include <set>
#include <type_traits>
#include <utility>

#include "action.h"
#include "activity_actor_definitions.h"
#include "activity/tile_work.h"
#include "action_time_scale.h"
// TODO (https://github.com/cataclysmbn/Cataclysm-BN/issues/1612):
// Remove that include after repair_activity_actor.
#include "active_tile_data_def.h"
#include "activity_handlers.h"
#include "craft/construction_group.h"
#include "game/map_constants.h"
#include "item/ammo.h"
#include "avatar.h"
#include "avatar_action.h"
#include "avatar_functions.h"
#include "bionics.h"
#include "game/bodypart.h"
#include "cached_options.h"
#include "calendar.h"
#include "cata_utility.h"
#include "catacharset.h"
#include "catalua.h"
#include "character.h"
#include "character_functions.h"
#include "color.h"
#include "construction.h"
#include "craft/consume_requirements.h"
#include "craft/multicooker_job.h"
#include "construction_partial.h"
#include "craft_command.h"
#include "item/cultivated_harvest.h"
#include "cursesdef.h"
#include "game/damage.h"
#include "data_vars.h"
#include "debug.h"
#include "utils/detached_ptr.h"
#include "dimension_info.h"
#include "distribution_grid.h"
#include "effect.h"
#include "engine_client/engine_client_component.h"
#include "enums.h"
#include "event/event.h"
#include "event/event_bus.h"
#include "flag.h"
#include "flat_set.h"
#include "fluid_grid.h"
#include "fungal_effects.h"
#include "game.h"
#include "game_inventory.h"
#include "gates.h"
#include "handle_liquid.h"
#include "item/harvest.h"
#include "input.h"
#include "int_id.h"
#include "inventory.h"
#include "item.h"
#include "item/item_stack.h"
#include "iuse.h"
#include "iuse_actor.h"
#include "math/line.h"
#include "magic/magic_teleporter_list.h"
#include "map/field_type.h"
#include "map/map.h"
#include "map/map_selector.h"
#include "map/mapbuffer.h"
#include "map/mapbuffer_registry.h"
#include "map/mapdata.h"
#include "map/submap.h"
#include "map/utils/map_functions.h"
#include "map/utils/map_utils.h"
#include "map_iterator.h"
#include "item/material.h"
#include "messages.h"
#include "monster.h"
#include "mtype.h"
#include "mutation.h"
#include "npc.h"
#include "options.h"
#include "output.h"
#include "overmap/overmap.h"
#include "overmap/overmap_place.h"
#include "overmap/overmapbuffer.h"
#include "pickup.h"
#include "pimpl.h"
#include "player.h"
#include "player_activity.h"
#include "pldata.h"
#include "math/point.h"
#include "recipe.h"
#include "craft/recipe_dictionary.h"
#include "relic.h"
#include "requirements.h"
#include "rng.h"
#include "sounds.h"
#include "utils/string_formatter.h"
#include "utils/string_id.h"
#include "string_input_popup.h"
#include "timed_event.h"
#include "translations.h"
#include "trap.h"
#include "ui.h"
#include "ui_manager.h"
#include "uistate.h"
#include "units.h"
#include "units/units_utility.h"
#include "value_ptr.h"
#include "vehicle/veh_type.h"
#include "vehicle/vehicle.h"
#include "vehicle/vehicle_part.h"
#include "vehicle/vpart_position.h"
#include "weather/weather.h"
#include "game/world_type.h"

static const activity_id ACT_CLEAR_RUBBLE( "ACT_CLEAR_RUBBLE" );
static const activity_id ACT_CRACKING( "ACT_CRACKING" );
static const auto ACT_HACKING = activity_id( "ACT_HACKING" );
static const activity_id ACT_PLANT_SEED( "ACT_PLANT_SEED" );

static const efftype_id effect_earphones( "earphones" );

static const itype_id itype_battery( "battery" );
static const itype_id itype_cash_card( "cash_card" );
static const itype_id itype_charcoal( "charcoal" );
static const itype_id itype_coal_lump( "coal_lump" );
static const itype_id itype_water( "water" );
static const itype_id itype_water_clean( "water_clean" );
static const itype_id itype_electrohack( "electrohack" );
static const auto itype_plumber_toolkit = itype_id( "plumber_toolkit" );
static const itype_id itype_fertilizer( "fertilizer" );


static const skill_id skill_mechanics( "mechanics" );
static const skill_id skill_survival( "survival" );

static const ter_str_id t_dimensional_portal( "t_dimensional_portal" );

static const trait_id trait_BURROW( "BURROW" );
static const trait_id trait_ILLITERATE( "ILLITERATE" );

static const quality_id qual_DIG( "DIG" );
static const quality_id qual_LOCKPICK( "LOCKPICK" );


static const bionic_id bio_fingerhack( "bio_fingerhack" );
static const bionic_id bio_lighter( "bio_lighter" );
static const bionic_id bio_lockpick( "bio_lockpick" );
static const bionic_id bio_tools( "bio_tools" );

static const itype_id itype_toolset( "toolset" );

static const std::string flag_CLIMBABLE( "CLIMBABLE" );
static const std::string flag_CLIMB_SIMPLE( "CLIMB_SIMPLE" );
static const std::string flag_GROWTH_HARVEST( "GROWTH_HARVEST" );

// @TODO maybe make this a property of the item (depend on volume/type)

namespace
{
auto check_fluid_grid_requirements( player &p, const requirement_id &requirements_id ) -> bool
{
    const auto &requirements = requirements_id.obj();
    if( !requirements.can_make_with_inventory( p.crafting_inventory(), is_crafting_component ) ) {
        popup( "%s", requirements.list_missing() );
        return false;
    }
    return true;
}

auto consume_fluid_grid_requirements( player &p, const requirement_data &requirements ) -> void
{
    crafting::consume_requirements( p, requirements );
    p.invalidate_crafting_inventory();
}
} // namespace

/**
 * Nothing player can interact with here.
 */
void iexamine::none( player &/*p*/, const tripoint_bub_ms &examp )
{
    add_msg( _( "That is a %s." ), get_map().name( examp ) );
}

/**
 * Use "gas pump."  Will pump any liquids on tile.
 */
void iexamine::gaspump( player &p, const tripoint_bub_ms &examp )
{
    map &here = get_map();
    if( !query_yn( _( "Use the %s?" ), here.tername( examp ) ) ) {
        none( p, examp );
        return;
    }

    auto items = here.i_at( examp );
    for( auto item_it = items.begin(); item_it != items.end(); ++item_it ) {
        item *content = *item_it;
        if( content->made_of( LIQUID ) ) {
            if( content->charges <= 0 ) {
                add_msg( m_info, _( "Out of order." ) );
                return;
            }
            item_it = location_vector<item>::iterator();
            ///\EFFECT_DEX decreases chance of spilling gas from a pump
            if( one_in( 10 + p.get_dex() ) ) {
                add_msg( m_bad, _( "You accidentally spill the %s." ), content->type_name() );
                static const auto max_spill_volume = units::from_liter( 1 );
                const int max_spill_charges = std::max( 1, content->charges_per_volume( max_spill_volume ) );
                ///\EFFECT_DEX decreases amount of gas spilled from a pump
                const int qty = rng( 1, max_spill_charges * 8.0 / std::max( 1, p.get_dex() ) );

                //This could invalidate the iterator, but it's not used again as we return right after
                detached_ptr<item> spill = content->split( qty );
                here.add_item_or_charges( p.bub_pos(), std::move( spill ) );
                return;
            } else {
                liquid_handler::handle_liquid( *content, 1 );
            }
            return;
        }
    }
    add_msg( m_info, _( "Out of order." ) );
}

void iexamine::translocator( player &, const tripoint_bub_ms &examp )
{
    // TODO: fix point types
    avatar &player_character = get_avatar();
    const auto loc = translocator_location{
        .dim = player_character.get_dimension(),
        .pos = project_to<coords::omt>( bub_to_abs( examp ) ),
    };
    const bool activated = player_character.translocators->knows_translocator( loc );
    if( !activated ) {
        g->u.translocators->activate_teleporter( loc );
        add_msg( m_info, _( "Translocator gate active." ) );
    } else {
        const int choice = uilist( _( "Do what with Translocator?" ), {
            _( "Visit another gate." ),
            _( "Deactivate." )
        } );
        if( choice == 0 ) {
            item *vtm = item::spawn_temporary( "translocation_caster", calendar::start_of_cataclysm );
            player_character.invoke_item( vtm );
        } else if( choice == 1 ) {
            if( query_yn( _( "Deactivate this Translocator?" ) ) ) {
                g->u.translocators->deactivate_teleporter( loc );
            }
        } else {
            add_msg( _( "Never mind." ) );
        }
    }
}

/**
 * Generates vending machine UI and allows players to purchase contained items with a cash card.
 */
void iexamine::vending( player &p, const tripoint_bub_ms &examp )
{
    constexpr int moves_cost = to_turns<int>( 5_seconds );
    int money = p.charges_of( itype_cash_card );
    auto vend_items = get_map().i_at( examp );

    if( vend_items.empty() ) {
        add_msg( m_info, _( "The vending machine is empty." ) );
        return;
    }

    if( !money ) {
        popup( _( "You need some money on a cash card to buy things." ) );
    }

    int w_items_w = 0;
    int w_info_w = 0;
    int list_lines = 0;
    int lines_above = 0;
    int lines_below = 0;
    constexpr int first_item_offset = 3; // header size

    catacurses::window w;
    catacurses::window w_item_info;

    ui_adaptor ui;
    ui.on_screen_resize( [&]( ui_adaptor & ui ) {
        const point padding( std::max( 0, TERMX - FULL_SCREEN_WIDTH ) / 4, std::max( 0,
                             TERMY - FULL_SCREEN_HEIGHT ) / 6 );
        const int window_h   = FULL_SCREEN_HEIGHT + std::max( 0, TERMY - FULL_SCREEN_HEIGHT ) * 2 / 3;
        const int window_w   = FULL_SCREEN_WIDTH + std::max( 0, TERMX - FULL_SCREEN_WIDTH ) / 2;
        w_items_w  = window_w / 2;
        w_info_w   = window_w - w_items_w;
        list_lines = window_h - 4; // minus for header and footer

        lines_above = list_lines / 2;                  // lines above the selector
        lines_below = list_lines / 2 + list_lines % 2; // lines below the selector

        w = catacurses::newwin( window_h, w_items_w,
                                padding );
        w_item_info = catacurses::newwin( window_h, w_info_w,
                                          padding + point( w_items_w, 0 ) );

        ui.position( padding, point( window_w, window_h ) );
    } );
    ui.mark_resize();

    bool used_machine = false;
    input_context ctxt( "VENDING_MACHINE" );
    ctxt.register_updown();
    ctxt.register_action( "CONFIRM" );
    ctxt.register_action( "QUIT" );
    ctxt.register_action( "HELP_KEYBINDINGS" );

    std::vector<std::vector<item *>> item_map;
    for( item *&it : vend_items ) {
        // |# {name}|
        // 123      4
        std::string name = it->tname();
        bool found = false;
        for( auto item_list : item_map ) {
            if( item_list.front()->tname() == name ) {
                item_list.push_back( it );
                found = true;
                break;
            }
        }
        if( !found ) {
            item_map.push_back( {it} );
        }
    }

    int cur_pos = 0;
    ui.on_redraw( [&]( const ui_adaptor & ) {
        const int num_items = item_map.size();
        const int page_size = std::min( num_items, list_lines );

        werase( w );
        wborder( w, LINE_XOXO, LINE_XOXO, LINE_OXOX, LINE_OXOX,
                 LINE_OXXO, LINE_OOXX, LINE_XXOO, LINE_XOOX );
        mvwhline( w, point( 1, first_item_offset - 1 ), LINE_OXOX, w_items_w - 2 );
        mvwaddch( w, point( 0, first_item_offset - 1 ), LINE_XXXO ); // |-
        mvwaddch( w, point( w_items_w - 1, first_item_offset - 1 ), LINE_XOXX ); // -|

        trim_and_print( w, point( 2, 1 ), w_items_w - 3, c_light_gray,
                        _( "Money left: %s" ), format_money( money ) );

        // Keep the item selector centered in the page.
        int page_beg;
        if( cur_pos < num_items - cur_pos ) {
            page_beg = std::max( 0, cur_pos - lines_above );
        } else {
            int page_end = std::min( num_items, cur_pos + lines_below );
            page_beg = std::max( 0, page_end - list_lines );
        }

        for( int line = 0; line < page_size; ++line ) {
            const int i = page_beg + line;
            const auto &elem = item_map[i];
            const auto item_color = elem.front()->color_in_inventory( p );
            const auto line_color = i == cur_pos ? hilite( item_color ) : item_color;
            const auto count = elem.size();
            const auto c = count < 10 ? char( '0' + count ) : '*';
            trim_and_print( w, point( 1, first_item_offset + line ), w_items_w - 3, line_color,
                            "%c %s", c, elem.front()->tname().c_str() );
        }

        draw_scrollbar( w, cur_pos, list_lines, num_items, point( 0, first_item_offset ) );
        wnoutrefresh( w );

        // Item info
        auto &cur_items = item_map[static_cast<size_t>( cur_pos )];
        auto &cur_item  = cur_items.back();

        werase( w_item_info );
        // | {line}|
        // 12      3
        const auto info_text = cur_item->info_string();
        const auto info_width = std::max( 0, w_info_w - 3 );
        if( info_width > 0 ) {
            const auto info_lines = foldstring( info_text, info_width );
            for( int info_line = 0; info_line < static_cast<int>( info_lines.size() ); ++info_line ) {
                const auto line_pos = point( 2, 1 + info_line );
                const auto &line_text = info_lines[info_line];
                if( line_text == "--" ) {
                    mvwhline( w_item_info, line_pos, LINE_OXOX, info_width );
                } else if( !line_text.empty() ) {
                    trim_and_print( w_item_info, line_pos, info_width, c_light_gray, line_text );
                }
            }
        }
        wborder( w_item_info, LINE_XOXO, LINE_XOXO, LINE_OXOX, LINE_OXOX,
                 LINE_OXXO, LINE_OOXX, LINE_XXOO, LINE_XOOX );

        //+<{name}>+
        //12      34
        const auto name_color = cur_item->color_in_inventory( p );
        const auto cost = format_money( cur_item->price( false ) );
        const std::string header_text = string_format( "<%s> %s",
                                        colorize( cur_item->display_name(), name_color ),
                                        cost );
        trim_and_print( w_item_info, point_east, std::max( 0, w_info_w - 3 ), c_light_gray, header_text );
        wnoutrefresh( w_item_info );
    } );

    // An entry is named by the type of the item it sells, counted among the entries of that type
    // before it.
    const auto entry_id = [&]( const size_t index ) {
        const auto type = item_map[index].front()->typeId();
        const auto alike = std::ranges::count_if( item_map | std::views::take( index ),
        [&]( const auto & entry ) { return entry.front()->typeId() == type; } );
        const auto own = "item:" + type.str();
        return alike == 0 ? own : own + "#" + std::to_string( alike );
    };
    const auto screen = engine_client::screen_scope( ctxt, "vending", { .view = [&]( const engine_client::boundary_state & )
    {
        namespace ec = engine_client;
        auto rows = std::vector<ec::row> {};
        for( auto index = size_t{ 0 }; index < item_map.size(); ++index ) {
            const auto &shown = *item_map[index].back();
            const auto price = shown.price( false );
            rows.push_back( {
                .id = entry_id( index ), .label = shown.tname(),
                .columns = {
                    { .key = "count", .label = _( "Count" ), .value = std::to_string( item_map[index].size() ), .color = string_from_color( c_light_gray ) },
                    { .key = "price", .label = _( "Price" ), .value = format_money( price ), .color = string_from_color( price > money ? c_red : c_light_gray ) },
                },
                .color = string_from_color( shown.color_in_inventory( p ) ),
            } );
        }
        const auto &cur_item = *item_map[static_cast<size_t>( cur_pos )].back();
        return ec::screen_view{
            .title = get_map().furnname( examp ),
            .root = ec::panel( {
                .id = "vending",
                .stats = { { .key = "money", .label = _( "Money left:" ), .value = format_money( money ) } },
                .child = ec::split( {
                    .id = "vending:parts", .relation = "detail", .active = "vending:items",
                    .children = ec::children_of(
                    ec::list( { .id = "vending:items", .rows = std::move( rows ), .selection = "single", .activate = "vending:pick" } ),
                    ec::panel( {
                        .id = "vending:info", .title = cur_item.display_name(), .subtitle = format_money( cur_item.price( false ) ),
                        .child = ec::component{ .id = "vending:text", .body = ec::text_body{ .markup = cur_item.info_string() } },
                    } ) ),
                } ),
            } ),
            .affordances = {
                ec::invoke_affordance( { .id = "vending:pick", .label = _( "Select" ), .args = { .row = ec::row_shape{ .component_id = "vending:items" } }, .role = "select" } ),
            },
            .focus_component = "vending:items",
            .focus_row = entry_id( static_cast<size_t>( cur_pos ) ),
        };
    }
                                                                      } );

    for( ;; ) {
        ui_manager::redraw();

        const auto num_items = static_cast<int>( item_map.size() );

        auto action = std::string{ ctxt.handle_input() };
        // A client moves the cursor to an entry; Enter on it is the native CONFIRM, which buys it.
        if( const auto call = engine_client::invoked( ctxt.get_raw_input() );
            call && call->affordance_id == "vending:pick" && call->args.row ) {
            const auto ids = std::views::iota( size_t{ 0 }, item_map.size() ) | std::views::transform(
                                 entry_id );
            const auto found = std::ranges::find( ids, *call->args.row );
            if( found == ids.end() ) {
                continue;
            }
            cur_pos = static_cast<int>( std::ranges::distance( ids.begin(), found ) );
            if( !call->activates ) {
                continue;
            }
            action = "CONFIRM";
        }

        // Item info
        auto &cur_items = item_map[static_cast<size_t>( cur_pos )];
        auto &cur_item  = cur_items.back();

        if( action == "DOWN" ) {
            cur_pos = ( cur_pos + 1 ) % num_items;
        } else if( action == "UP" ) {
            cur_pos = ( cur_pos + num_items - 1 ) % num_items;
        } else if( action == "CONFIRM" ) {
            const int iprice = cur_item->price( false );

            if( iprice > money ) {
                popup( _( "You can't afford that item." ) );
                continue;
            }

            if( !used_machine ) {
                used_machine = true;
                p.moves -= moves_cost;
            }

            money -= iprice;
            p.use_charges( itype_cash_card, iprice );
            p.i_add_or_drop( vend_items.remove( cur_item ) );

            cur_items.pop_back();
            if( !cur_items.empty() ) {
                continue;
            }

            item_map.erase( std::begin( item_map ) + cur_pos );
            if( item_map.empty() ) {
                add_msg( _( "With a beep, the empty vending machine shuts down." ) );
                return;
            } else if( cur_pos == num_items - 1 ) {
                cur_pos--;
            }
        } else if( action == "QUIT" ) {
            break;
        }
    }
}

/**
 * If there's water, allow its usage but add chance of poison.
 */
void iexamine::toilet( player &p, const tripoint_bub_ms &examp )
{
    auto items = get_map().i_at( examp );
    auto water = items.begin();
    for( ; water != items.end(); ++water ) {
        if( ( *water )->typeId() == itype_water ) {
            break;
        }
    }

    if( water == items.end() ) {
        add_msg( m_info, _( "This toilet is empty." ) );
    } else if( !( *water )->made_of( LIQUID ) ) {
        add_msg( m_info, _( "The toilet water is frozen solid!" ) );
    } else {
        // Use a different poison value each time water is drawn from the toilet.
        ( *water )->poison = one_in( 3 ) ? 0 : rng( 1, 3 );

        // TODO: use me
        ( void ) p;
        liquid_handler::handle_liquid( **water );
    }
}

auto iexamine::try_start_hacking( player &p, const tripoint_bub_ms &examp ) -> bool
{
    if( p.has_trait( trait_ILLITERATE ) ) {
        add_msg( _( "You cannot read!" ) );
        return false;
    }
    const bool has_item = p.has_charges( itype_electrohack, 25 );
    const bool has_bionic = p.has_bionic( bio_fingerhack ) && p.get_power_level() >= 25_kJ;
    if( !has_item && !has_bionic ) {
        add_msg( _( "You don't have a hacking tool with enough charges!" ) );
        return false;
    }
    bool use_bionic = has_bionic;
    if( has_item && has_bionic ) {
        uilist menu;
        menu.settext( _( "Use which hacking tool?" ) );
        menu.addentry( 0, true, MENU_AUTOASSIGN, "%s", itype_electrohack->nname( 1 ) );
        menu.addentry( 1, true, MENU_AUTOASSIGN, "%s", bio_fingerhack->name );
        menu.query();
        switch( menu.ret ) {
            case 0:
                use_bionic = false;
                break;
            case 1:
                use_bionic = true;
                break;
            default:
                return false;
        }
    }
    if( use_bionic ) {
        p.mod_power_level( -25_kJ );
    } else {
        p.use_charges( itype_electrohack, 25 );
    }
    auto act = tile_work::make( {
        .type = ACT_HACKING, .moves = to_moves<int>( 5_minutes ), .pos = examp
    } );
    act->values = { use_bionic };
    p.assign_activity( std::move( act ) );
    return true;
}

/**
 * Prompt removal of rubble. Select best shovel and invoke "CLEAR_RUBBLE" on tile.
 */
void iexamine::rubble( player &p, const tripoint_bub_ms &examp )
{
    int moves;
    if( p.has_quality( qual_DIG, 3 ) || p.has_trait( trait_BURROW ) ) {
        moves = to_moves<int>( 1_minutes );
    } else if( p.has_quality( qual_DIG, 2 ) ) {
        moves = to_moves<int>( 2_minutes );
    } else {
        add_msg( m_info, _( "If only you had a shovel…" ) );
        return;
    }
    map &here = get_map();
    if( ( here.veh_at( examp ) || !here.tr_at( examp ).is_null() ||
          g->critter_at( examp ) != nullptr ) &&
        !query_yn( _( "Clear up that %s?" ), here.furnname( examp ) ) ) {
        return;
    }
    p.assign_activity( ACT_CLEAR_RUBBLE, moves, -1, 0 );
    p.activity->placement = bub_to_abs( examp );
    return;
}

void iexamine::deployed_furniture( player &p, const tripoint_bub_ms &pos )
{
    map &here = get_map();
    if( !query_yn( _( "Take down the %s?" ), here.furn( pos ).obj().name() ) ) {
        return;
    }
    p.add_msg_if_player( m_info, _( "You take down the %s." ),
                         here.furn( pos ).obj().name() );
    map_funcs::take_down_deployed_furniture( pos, pos );
}

static auto find_best_prying_tool( player &p ) -> item *
{
    auto prying_items = p.items_with( []( const item & it ) {
        // we want to get worn items (eg crowbar in toolbelt), so no check on item position
        return it.type->get_use( "CROWBAR" ) != nullptr;
    } );

    if( p.has_active_bionic( bio_tools ) ) {
        auto toolset = item::spawn_temporary( itype_toolset, calendar::turn );
        prying_items.push_back( toolset );
    }

    if( prying_items.empty() ) {
        return nullptr;
    }

    const auto best_tool = std::ranges::max_element( prying_items, []( const item * a,
    const item * b ) -> bool {
        return a->get_quality( quality_id( "PRY" ) ) < b->get_quality( quality_id( "PRY" ) );
    } );

    return *best_tool;
}

static auto apply_prying_tool( player &p, item *it, const tripoint_bub_ms &examp )
{
    map &here = get_map();

    //~ %1$s: terrain/furniture name, %2$s: prying tool name
    p.add_msg_if_player( _( "You attempt to pry open the %1$s using your %2$s…" ),
                         here.has_furn( examp ) ? here.furnname( examp ) : here.tername( examp ), it->tname() );

    p.invoke_item( it, "CROWBAR", examp );
}

static time_duration safecracking_time( const player &p )
{
    time_duration time = 120_minutes;
    time -= 10_minutes * p.get_skill_level( skill_mechanics );
    if( p.get_per() > 10 ) {
        time -= 5_minutes * ( p.get_per() - 10 );
    }
    // Count Safecracking tools (stethoscopes) as 2 perception
    if( p.has_item_with_flag( flag_SAFECRACK ) ) {
        time -= 10_minutes;
    }
    // Should take longer with poor hearing, hence the negative possibility
    time -= ( 5_minutes * ( p.hearing_ability() - 1 ) );
    return std::max( time, 5_minutes );
}

/**
 * Attempt to crack safe through audio-feedback manual lock manipulation.
 *
 * Try to unlock the safe by moving the dial and listening for the mechanism to "click into place."
 *
 * Time per attempt affected by perception and mechanics. 5 minutes per attempt minimum.
 * Small chance of just guessing the combo without listening device.
 */
void iexamine::safe( player &p, const tripoint_bub_ms &examp )
{

    map &here = get_map();
    auto *prying_tool = find_best_prying_tool( p );
    const int target_diff = here.has_furn( examp ) ? here.furn( examp )->pry.pry_quality : here.ter(
                                examp )->pry.pry_quality;
    if( target_diff > 0 && prying_tool && !p.movement_mode_is( CMM_CROUCH ) &&
        !p.movement_mode_is( CMM_PRONE ) ) {
        // keep going in case we have a prying tool that can't be used against the target, so we can try lockpicking
        if( prying_tool->get_quality( quality_id( "PRY" ) ) >= target_diff ) {
            apply_prying_tool( p, prying_tool, examp );
            return;
        }
    }

    // Requires mutant hearing, Enhanced Hearing CBM, or a stethoscope.
    bool can_safecrack = p.hearing_ability() > 1.5f || p.has_item_with_flag( flag_SAFECRACK );
    bool can_decode = p.get_skill_level( skill_mechanics ) >= 5;

    // We can skip worrying about a stethoscope if we're skilled enough.
    if( !can_decode ) {
        // Lack both the tools and the skills so fiddle with the dial a bit.
        if( !can_safecrack ) {
            p.mod_moves( -to_moves<int>( 10_seconds ) );
            // one_in(30^3) chance of guessing
            if( one_in( 27000 ) ) {
                p.add_msg_if_player( m_good,
                                     _( "Lacking the skill to crack this without tools, you mess with the dial for a little bit… and it opens!" ) );
                get_map().furn_set( examp, f_safe_o );
                return;
            } else {
                p.add_msg_if_player( m_info,
                                     _( "Lacking the skill to crack this without tools, you mess with the dial for a little bit." ) );
                return;
            }
        }
        // We both need and have hearing enhancement, so here we rule out states that prevent us from using it.
        if( p.is_deaf() ) {
            add_msg( m_info, _( "You can't crack a safe while deaf!" ) );
            return;
        } else if( p.has_effect( effect_earphones ) ) {
            add_msg( m_info, _( "You can't crack a safe while listening to music!" ) );
            return;
        }
    }

    if( query_yn(
            _( "Attempt to crack the safe?\n\nUses a stethoscope, augmented hearing, or mechanics skill of 5 or higher." ) ) ) {
        std::string safecracking_message = can_decode ?
                                           _( "You begin to expertly decode the safe." ) :
                                           _( "You start cracking the safe." );
        add_msg( m_info, safecracking_message );
        // 120 minutes - 10 minutes per mechanics point, - 5 per perception point above 10;
        // capped at 5 minutes minimum.
        const time_duration time = safecracking_time( p );

        p.assign_activity( ACT_CRACKING, to_moves<int>( time ) );
        p.activity->placement = bub_to_abs( examp );
    }
}

/**
 * Attempt to "hack" the gunsafe's electronic lock and open it.
 * Also allow for trying to pry it open as an alternative.
 */
void iexamine::gunsafe_el( player &p, const tripoint_bub_ms &examp )
{
    map &here = get_map();
    auto *prying_tool = find_best_prying_tool( p );
    const int target_diff = here.has_furn( examp ) ? here.furn( examp )->pry.pry_quality : here.ter(
                                examp )->pry.pry_quality;
    if( target_diff > 0 && prying_tool && !p.movement_mode_is( CMM_CROUCH ) &&
        !p.movement_mode_is( CMM_PRONE ) ) {
        // keep going in case we have a prying tool that can't be used against the target, so we can try lockpicking
        if( prying_tool->get_quality( quality_id( "PRY" ) ) >= target_diff ) {
            apply_prying_tool( p, prying_tool, examp );
            return;
        }
    }
    if( query_yn( _( "Attempt to hack this safe?" ) ) ) {
        try_start_hacking( p, examp );
    }
}

static item *find_best_lock_picking_tool( player &p )
{
    std::vector<item *> picklocks = p.items_with( []( const item & it ) {
        // we want to get worn items (eg hairpin), so no check on item position
        return it.type->get_use( "PICK_LOCK" ) != nullptr;
    } );

    // Sort by their picklock level.
    std::ranges::sort( picklocks, [&]( const item * a, const item * b ) {
        return a->get_quality( qual_LOCKPICK ) > b->get_quality( qual_LOCKPICK );
    } );

    if( picklocks.empty() ) {
        return nullptr;
    }

    return picklocks[0];
}

static void apply_lock_picking_tool( player &p, item *it, const tripoint_bub_ms &examp )
{
    map &here = get_map();

    const use_function *iuse_fn = it->type->get_use( "PICK_LOCK" );
    std::string target;
    if( here.has_furn( examp ) ) {
        target = here.furnname( examp );
    } else if( here.veh_at( examp ) ) {
        target = here.veh_at( examp )->vehicle().name;
    } else {
        target = here.tername( examp );
    }
    p.add_msg_if_player(
        _( "You attempt to pick lock of %1$s using your %2$s…" ), target, it->tname() );
    const ret_val<bool> can_use = iuse_fn->can_call( p, *it, false, examp );
    if( can_use.success() ) {
        p.invoke_item( it, "PICK_LOCK", examp );
        return;
    } else {
        p.add_msg_if_player( m_bad, can_use.str() );
    }
}

static bool pick_lock( player &p, const tripoint_bub_ms &examp )
{

    if( p.has_bionic( bio_lockpick ) ) {
        if( p.get_power_level() >= bio_lockpick->power_activate ) {
            p.mod_power_level( -bio_lockpick->power_activate );
            p.add_msg_if_player( m_info, _( "You activate your %s." ), bio_lockpick->name );
            tile_work::start_lockpick( p, {
                .pos = examp, .moves = to_moves<int>( 5_seconds ), .fake_tool = bio_lockpick->fake_item
            } );
            return true;
        } else {
            p.add_msg_if_player( m_info, _( "You don't have enough power to activate your %s." ),
                                 bio_lockpick->name );
            return false;
        }
    }

    safe_reference<item> lock_picking_tool = find_best_lock_picking_tool( p );
    if( lock_picking_tool ) {
        apply_lock_picking_tool( p, lock_picking_tool.get(), examp );
        return true;
    }

    return false;
}

/**
 * Checks whether PC has a crowbar then calls iuse.crowbar.
 */
void iexamine::locked_object( player &p, const tripoint_bub_ms &examp )
{
    map &here = get_map();

    // if the furniture/terrain is also lockpickable
    // try lockpicking first if we're crouched
    if( tile_work::is_pickable( examp ) && ( p.movement_mode_is( CMM_CROUCH ) ||
            p.movement_mode_is( CMM_PRONE ) ) ) {
        if( pick_lock( p, examp ) ) {
            return;
        }
    }

    auto *prying_tool = find_best_prying_tool( p );
    if( prying_tool ) {
        const int target_diff = here.has_furn( examp ) ? here.furn( examp )->pry.pry_quality : here.ter(
                                    examp )->pry.pry_quality;
        // keep going in case we have a prying tool that can't be used against the target, so we can try lockpicking
        if( prying_tool->get_quality( quality_id( "PRY" ) ) >= target_diff ) {
            apply_prying_tool( p, prying_tool, examp );
            return;
        }
    }

    std::string target;
    if( here.has_furn( examp ) ) {
        target = here.furnname( examp );
    } else if( here.veh_at( examp ) ) {
        target = here.veh_at( examp )->vehicle().name;
    } else {
        target = here.tername( examp );
    }

    if( tile_work::is_pickable( examp ) ) {
        if( !pick_lock( p, examp ) ) {
            if( prying_tool ) {
                add_msg( m_info,
                         _( "The %s is locked.  If only you had something to pick its lock, or a stronger prying tool…" ),
                         target );
            } else {
                add_msg( m_info, _( "The %s is locked.  If only you had something to pry it or pick its lock…" ),
                         target );
            }
        }
        return;
    }

    if( prying_tool ) {
        add_msg( m_info, _( "The %s is locked, and your tools aren't strong enough to pry it open…" ),
                 target );
    } else {
        add_msg( m_info, _( "The %s is locked.  If only you had something to pry it…" ),
                 target );
    }
}

/**
* Checks whether PC has picklocks then calls pick_lock iuse function OR assigns ACT_LOCKPICK
*/
void iexamine::locked_object_pickable( player &p, const tripoint_bub_ms &examp )
{
    map &here = get_map();

    std::string target;
    if( here.has_furn( examp ) ) {
        target = here.furnname( examp );
    } else if( here.veh_at( examp ) ) {
        target = here.veh_at( examp )->vehicle().name;
    } else {
        target = here.tername( examp );
    }

    if( !pick_lock( p, examp ) ) {
        add_msg( m_info, _( "The %s is locked.  If only you had something to pick its lock…" ),
                 target );
    }
}

/**
* Transform the examined object into the object specified by its transforms_into property. If the new object has a message property,
* it is displayed as if the notify examine_action was used.
*/
void iexamine::transform( player &p, const tripoint_bub_ms &pos )
{
    std::string message;
    std::string prompt;
    const bool has_lootable_items = !g->m.i_at( pos ).empty();
    const bool furn_is_deployed = !g->m.furn( pos ).obj().deployed_item.is_empty();
    const bool can_climb = g->m.has_flag( flag_CLIMBABLE, pos ) ||
                           g->m.has_flag( flag_CLIMB_SIMPLE, pos );

    if( g->m.has_furn( pos ) ) {
        message = g->m.furn( pos ).obj().message;
        prompt = g->m.furn( pos ).obj().prompt;
    } else {
        message = g->m.ter( pos ).obj().message;
        prompt = g->m.ter( pos ).obj().prompt;
    }

    if( has_lootable_items || furn_is_deployed || can_climb ) {

        uilist selection_menu;
        selection_menu.text = _( "Select an action" );
        if( has_lootable_items ) {
            selection_menu.addentry( 0, true, 'g', _( "Get items" ) );
        }
        selection_menu.addentry( 1, true, 't', !prompt.empty() ? _( prompt ) : _( "Transform furniture" ) );
        if( furn_is_deployed ) {
            selection_menu.addentry( 2, true, 'T', _( "Take down the %s" ), g->m.furnname( pos ) );
        }
        if( can_climb ) {
            selection_menu.addentry( 3, true, 'c', _( "Climb %s" ), g->m.furnname( pos ) );
        }
        selection_menu.query();

        switch( selection_menu.ret ) {
            case 0:
                none( p, pos );
                pickup::pick_up( pos, 0 );
                return;
            case 1: {
                if( !message.empty() ) {
                    add_msg( _( message ) );
                }
                if( g->m.has_furn( pos ) ) {
                    g->m.furn_set( pos, g->m.get_furn_transforms_into( pos ) );
                } else {
                    g->m.ter_set( pos, g->m.get_ter_transforms_into( pos ) );
                }
                p.moves -= to_moves<int>( 2_seconds );
                return;
            }
            case 2: {
                add_msg( m_info, _( "You take down the %s." ),
                         g->m.furnname( pos ) );
                map_funcs::take_down_deployed_furniture( pos, pos );
                return;
            }
            case 3: {
                cata::run_lua_examine( "chainfence", p, pos );
                return;
            }
            default:
                none( p, pos );
                return;
        }
    } else {
        if( !message.empty() ) {
            add_msg( _( message ) );
        }
        if( g->m.has_furn( pos ) ) {
            g->m.furn_set( pos, g->m.get_furn_transforms_into( pos ) );
        } else {
            g->m.ter_set( pos, g->m.get_ter_transforms_into( pos ) );
        }
        p.moves -= to_moves<int>( 2_seconds );
    }
}

/**
 *  Make lists of unique seed types and names for the menu(no multiple hemp seeds etc)
 */
std::vector<seed_tuple> iexamine::get_seed_entries( const std::vector<item *> &seed_inv )
{
    std::map<itype_id, int> seed_map;
    for( auto &seed : seed_inv ) {
        seed_map[seed->typeId()] += ( seed->charges > 0 ? seed->charges : 1 );
    }

    std::vector<seed_tuple> seed_entries;
    seed_entries.reserve( seed_map.size() );
    for( const auto &pr : seed_map ) {
        seed_entries.emplace_back(
            pr.first, item::nname( pr.first, pr.second ), pr.second );
    }

    // Sort by name
    std::ranges::sort( seed_entries,
    []( const seed_tuple & l, const seed_tuple & r ) {
        return std::get<1>( l ).compare( std::get<1>( r ) ) < 0;
    } );

    return seed_entries;
}

/**
 *  Choose seed for planting
 */
int iexamine::query_seed( const std::vector<seed_tuple> &seed_entries, int min_req )
{
    uilist smenu;

    smenu.text = _( "Use which seed?" );
    int count = 0;
    for( const auto &entry : seed_entries ) {
        const std::string &seed_name = std::get<1>( entry );
        int seed_count = std::get<2>( entry );

        std::string format = seed_count > 0 ? "%s (%d)" : "%s";

        smenu.addentry( count++, seed_count >= min_req, MENU_AUTOASSIGN, format.c_str(),
                        seed_name, seed_count );
    }

    smenu.query();

    if( smenu.ret >= 0 ) {
        return smenu.ret;
    } else {
        return seed_entries.size();
    }
}

/**
 *  Actual planting of selected seed
 */
void iexamine::plant_seed( player &p, const tripoint_bub_ms &examp, const itype_id &seed_id )
{
    std::unique_ptr<player_activity> act = std::make_unique<player_activity>( ACT_PLANT_SEED,
                                           to_moves<int>( 30_seconds ) );
    act->placement = bub_to_abs( examp );
    act->str_values.emplace_back( seed_id );
    p.assign_activity( std::move( act ) );
}

/**
 * Items that appear when a generic plant is harvested. Seed @ref islot_seed.
 * @param type The seed type, must have a @ref itype::seed slot.
 * @param plant_count Number of fruits to generate. For charge-based items, this
 *     specifies multiples of the default charge.
 * @param seed_count Number of seeds to generate.
 * @param byproducts If true, byproducts (like straw, withered plants, see
 * @ref islot_seed::byproducts) are included.
 */
std::vector<detached_ptr<item>> iexamine::get_harvest_items( const itype &type,
                             const int plant_count,
                             const int seed_count, const bool byproducts )
{
    std::vector<detached_ptr<item>> result;
    if( !type.seed ) {
        return result;
    }
    const islot_seed &seed_data = *type.seed;
    // This is a temporary measure, itype should instead provide appropriate accessors
    // to expose data about the seed item to allow harvesting to function.
    const itype_id &seed_type = type.get_id();

    const auto add = [&]( const itype_id & id, int count ) {

        //TODO!:check
        detached_ptr<item> new_item = item::spawn( id, calendar::turn );
        if( new_item->count_by_charges() && count > 0 ) {
            new_item->charges *= count;
            new_item->charges /= seed_data.fruit_div;
            if( new_item->charges <= 0 ) {
                new_item->charges = 1;
            }
            result.push_back( std::move( new_item ) );
        } else {
            while( count > 0 ) {
                result.push_back( item::spawn( id, calendar::turn ) );
                count--;
            }
        }
    };

    if( seed_data.spawn_seeds ) {
        add( seed_type, seed_count );
    }

    add( seed_data.fruit_id, plant_count );

    if( byproducts ) {
        for( auto &b : seed_data.byproducts ) {
            add( b, 1 );
        }
    }

    return result;
}

/**
 * Actual harvesting of selected plant
 */
void iexamine::harvest_plant( player &p, const tripoint_bub_ms &examp, bool from_activity )
{
    map &here = get_map();
    // Can't use item_stack::only_item() since there might be fertilizer
    map_stack items = here.i_at( examp );
    map_stack::iterator seed_it = std::ranges::find_if( items,
    []( const item * const & it ) {
        return it->is_seed();
    } );

    if( seed_it == items.end() ) {
        debugmsg( "Missing seed for plant at (%d, %d, %d)", examp.x(), examp.y(), examp.z() );
        here.i_clear( examp );
        here.furn_set( examp, f_null );
        return;
    }
    item *&seed = *seed_it;
    seed_it = map_stack::iterator();
    const std::string &harvest_action = seed->type->seed->harvest_action;
    if( harvest_action.rfind( "lua:", 0 ) == 0 ) {
        // The harvest action does all that is done below for other seeds.
        cata::run_lua_harvest( {
            .callback_id = harvest_action.substr( 4 ),
            .who = p,
            .pos = examp,
            .seed = *seed,
            .from_activity = from_activity,
        } );
        // The callback must replace the grown plant. If it is still there,
        // apply its default transform: otherwise farm zones would harvest the
        // same tile forever.
        if( here.has_flag_furn( flag_GROWTH_HARVEST, examp ) ) {
            debugmsg( "Lua harvest action \"%s\" left a harvestable plant at %s; applying its default transform",
                      harvest_action, examp.to_string() );
            const auto &plant = here.furn( examp )->plant;
            // Clear the tile like the hardcoded harvest would, so a callback
            // that transformed the furniture but forgot the seed does not
            // leave it lying on the transformed tile.
            here.i_clear( examp );
            here.furn_set( examp, plant ? furn_str_id( plant->transform ) : f_null );
        }
        return;
    }
    const auto skillLevel = p.get_skill_level( skill_survival );
    ///\EFFECT_SURVIVAL increases number of plants harvested from a seed
    auto plant_count = rng( skillLevel / 2, skillLevel );
    plant_count *= here.furn( examp )->plant->harvest_multiplier;
    const auto max_harvest_count = get_option<int>( "MAX_HARVEST_COUNT" );
    if( plant_count >= max_harvest_count ) {
        plant_count = max_harvest_count;
    } else if( plant_count <= 0 ) {
        plant_count = 1;
    }
    const auto seedCount = std::max( 1, rng( plant_count / 4, plant_count / 2 ) );
    auto harvest = get_cultivated_harvest( *seed, {
        .plant_count = plant_count,
        .seed_count = seedCount,
        .byproducts = true
    } );
    here.i_clear( examp );
    here.furn_set( examp, furn_str_id( here.furn( examp )->plant->transform ) );
    for( auto &i : harvest ) {
        if( from_activity ) {
            i->set_var( "activity_var", p.name );
        }
        here.add_item_or_charges( examp, std::move( i ) );
    }
    p.moves -= to_moves<int>( 10_seconds );
}

ret_val<bool> iexamine::can_fertilize( player &p, const tripoint_bub_ms &tile,
                                       const itype_id &fertilizer )
{
    map &here = get_map();
    if( !here.has_flag_furn( "PLANT", tile ) ) {
        return ret_val<bool>::make_failure( _( "Tile isn't a plant" ) );
    }
    if( here.i_at( tile ).size() > 1 ) {
        return ret_val<bool>::make_failure( _( "Tile is already fertilized" ) );
    }
    if( !p.has_charges( fertilizer, 1 ) ) {
        return ret_val<bool>::make_failure(
                   _( "Tried to fertilize with %s, but player doesn't have any." ),
                   fertilizer.c_str() );
    }

    return ret_val<bool>::make_success();
}

void iexamine::fertilize_plant( player &p, const tripoint_bub_ms &tile, const itype_id &fertilizer )
{
    ret_val<bool> can_fert = can_fertilize( p, tile, fertilizer );
    if( !can_fert.success() ) {
        debugmsg( can_fert.str() );
        return;
    }

    map &here = get_map();
    // The plant furniture has the NOITEM token which prevents adding items on that square,
    // spawned items are moved to an adjacent field instead, but the fertilizer token
    // must be on the square of the plant, therefore this hack:
    const auto old_furn = here.furn( tile );
    here.furn_set( tile, f_null );
    here.spawn_item( tile, itype_fertilizer, 1, 1, calendar::turn );
    here.furn_set( tile, old_furn );
    std::vector<detached_ptr<item>> planted = p.use_charges( fertilizer, 1 );

    // Can't use item_stack::only_item() since there might be fertilizer
    map_stack items = here.i_at( tile );
    map_stack::iterator seed_it = std::ranges::find_if( items,
    []( const item * const & it ) {
        return it->is_seed();
    } );
    if( seed_it == items.end() ) {
        debugmsg( "Missing seed for plant at (%d, %d, %d)", tile.x(), tile.y(), tile.z() );
        here.i_clear( tile );
        here.furn_set( tile, f_null );
        return;
    }

    item *&seed = *seed_it;
    seed_it = map_stack::iterator();
    // Reduce the amount of time it takes until the next stage of growth
    // by 60% of the seed's stage duration, or 20% of its overall growth time
    const time_duration fertilized_boost = seed->get_plant_epoch() * 0.6;
    seed->set_birthday( seed->birthday() - fertilized_boost );
    p.mod_moves( -to_moves<int>( 10_seconds ) );
    //~ %1$s: plant name, %2$s: fertilizer name
    add_msg( m_info, _( "You fertilize the %1$s with the %2$s." ), seed->get_plant_name(),
             planted.front()->tname() );
}

itype_id iexamine::choose_fertilizer( player &p, const std::string &pname, bool ask_player )
{
    std::vector<item *> f_inv = p.all_items_with_flag( flag_FERTILIZER );
    if( f_inv.empty() ) {
        add_msg( m_info, _( "You have no fertilizer for the %s." ), pname );
        return itype_id();
    }

    std::vector<itype_id> f_types;
    std::vector<std::string> f_names;
    for( auto &f : f_inv ) {
        if( !std::ranges::contains( f_types, f->typeId() ) ) {
            f_types.push_back( f->typeId() );
            f_names.push_back( f->tname() );
        }
    }

    if( ask_player && !query_yn( _( "Fertilize the %s?" ), pname ) ) {
        return itype_id();
    }

    // Choose fertilizer from list
    int f_index = 0;
    if( f_types.size() > 1 ) {
        f_index = uilist( _( "Use which fertilizer?" ), f_names );
    }
    if( f_index < 0 ) {
        return itype_id();
    }

    return f_types[f_index];

}
void iexamine::autoclave_empty( player &p, const tripoint_bub_ms & )
{
    item *bionic = game_menus::inv::sterilize_cbm( p );
    if( bionic ) {
        avatar_funcs::mend_item( *p.as_avatar(), *bionic, false );
    } else {
        add_msg( _( "Never mind." ) );
    }
}

void iexamine::fireplace( player &p, const tripoint_bub_ms &examp )
{
    map &here = get_map();
    const bool already_on_fire = here.has_nearby_fire( examp, 0 );
    const bool furn_is_deployed = !here.furn( examp ).obj().deployed_item.is_empty();

    std::multimap<int, item *> firestarters;
    for( item *it : p.items_with( []( const item & it ) {
    return it.has_flag( flag_FIRESTARTER ) || it.has_flag( flag_FIRE );
    } ) ) {
        const auto usef = it->type->get_use( "firestarter" );
        if( usef != nullptr && usef->get_actor_ptr() != nullptr ) {
            const auto actor = dynamic_cast<const firestarter_actor *>( usef->get_actor_ptr() );
            if( actor->can_use( p, *it, false, examp ).success() ) {
                firestarters.insert( std::pair<int, item *>( actor->moves_cost_fast, it ) );
            }
        }
    }

    const bool has_firestarter = !firestarters.empty();
    const bool has_bionic_firestarter = p.has_bionic( bio_lighter ) &&
                                        p.enough_power_for( bio_lighter );

    uilist selection_menu;
    selection_menu.text = _( "Select an action" );
    selection_menu.addentry( 0, true, 'g', _( "Get items" ) );
    if( !already_on_fire ) {
        selection_menu.addentry( 1, has_firestarter, 'f',
                                 has_firestarter ? _( "Start a fire" ) : _( "Start a fire… you'll need a fire source." ) );
        if( has_bionic_firestarter ) {
            selection_menu.addentry( 2, true, 'b', _( "Use a CBM to start a fire" ) );
        }
    } else {
        selection_menu.addentry( 4, true, 'e', _( "Extinguish fire" ) );
    }
    if( furn_is_deployed ) {
        selection_menu.addentry( 3, true, 't', _( "Take down the %s" ), here.furnname( examp ) );
    }
    selection_menu.query();

    switch( selection_menu.ret ) {
        case 0:
            none( p, examp );
            pickup::pick_up( examp, 0 );
            return;
        case 1: {
            for( auto &firestarter : firestarters ) {
                item *it = firestarter.second;
                const auto usef = it->type->get_use( "firestarter" );
                const auto actor = dynamic_cast<const firestarter_actor *>( usef->get_actor_ptr() );
                p.add_msg_if_player( _( "You attempt to start a fire with your %s…" ), it->tname() );
                const ret_val<bool> can_use = actor->can_use( p, *it, false, examp );
                if( can_use.success() ) {
                    const int charges = actor->use( p, *it, false, examp );
                    p.use_charges( it->typeId(), charges );
                    return;
                } else {
                    p.add_msg_if_player( m_bad, can_use.str() );
                }
            }
            p.add_msg_if_player( _( "You weren't able to start a fire." ) );
            return;
        }
        case 2: {
            if( !here.get_field( examp, fd_fire ) && here.add_field( examp, fd_fire, 1 ) ) {
                p.mod_power_level( -bio_lighter->power_activate );
                p.mod_moves( -to_moves<int>( 1_seconds ) );
            } else {
                p.add_msg_if_player( m_info, _( "You can't light a fire there." ) );
            }
            return;
        }
        case 3: {
            if( already_on_fire ) {
                if( !query_yn( _( "Really take down the %s while it's on fire?" ), here.furnname( examp ) ) ) {
                    return;
                }
            }
            p.add_msg_if_player( m_info, _( "You take down the %s." ),
                                 here.furnname( examp ) );
            map_funcs::take_down_deployed_furniture( examp, examp );
            return;
        }
        case 4: {
            here.remove_field( examp, fd_fire );
            p.mod_moves( -200 );
            p.add_msg_if_player( m_info, _( "With a few determined moves you put out the fire in the %s." ),
                                 here.furnname( examp ) );
            return;
        }
        default:
            none( p, examp );
            return;
    }
}

static auto fluid_grid_tank_capacity( const furn_t &furn ) -> std::optional<units::volume>
{
    if( !furn.fluid_grid ) {
        return std::nullopt;
    }
    const auto &fluid_grid = *furn.fluid_grid;
    if( fluid_grid.role != fluid_grid_role::tank ) {
        return std::nullopt;
    }
    if( fluid_grid.capacity ) {
        return fluid_grid.capacity;
    }
    if( fluid_grid.use_keg_capacity ) {
        return furn.keg_capacity;
    }
    return std::nullopt;
}

static auto is_fluid_grid_tank( const furn_t &furn ) -> bool
{
    return fluid_grid_tank_capacity( furn ).has_value();
}

static auto confirm_fluid_grid_contamination( const tripoint_abs_omt &pos_abs_omt,
        const itype_id &liquid_type ) -> bool
{
    if( !fluid_grid::would_contaminate( pos_abs_omt, liquid_type ) ) {
        return true;
    }
    const auto clean_available =
        fluid_grid::liquid_charges_at( pos_abs_omt, itype_water_clean ) > 0;
    const auto dirty_available =
        fluid_grid::liquid_charges_at( pos_abs_omt, itype_water ) > 0;
    if( liquid_type == itype_water_clean && dirty_available ) {
        return query_yn(
                   _( "Adding clean water to this grid containing tainted water will contaminate your clean water.  Continue?" ) );
    }
    if( liquid_type == itype_water && clean_available ) {
        return query_yn(
                   _( "Adding tainted water to this grid containing clean water will contaminate your clean water.  Continue?" ) );
    }
    return query_yn( string_format(
                         _( "Adding %s will contaminate the fluid grid's water supply.  Continue?" ),
                         item::nname( liquid_type ) ) );
}

static auto confirm_fluid_grid_contamination_for_items( const tripoint_abs_omt &pos_abs_omt,
        const map_stack &items ) -> bool
{
    const auto contaminating = std::ranges::find_if( items, [&]( const item * it ) {
        return it != nullptr && it->made_of( LIQUID ) &&
               fluid_grid::would_contaminate( pos_abs_omt, it->typeId() );
    } );
    if( contaminating == items.end() ) {
        return true;
    }
    return confirm_fluid_grid_contamination( pos_abs_omt, ( *contaminating )->typeId() );
}

static auto get_keg_capacity( const tripoint_bub_ms &pos ) -> units::volume
{
    const furn_t &furn = get_map().furn( pos ).obj();
    const auto capacity = fluid_grid_tank_capacity( furn );
    if( capacity ) {
        return *capacity;
    }
    return furn.keg_capacity;
}

/**
 * Check whether there is a keg on the map that can be filled via @ref pour_into_keg.
 */
bool iexamine::has_keg( const tripoint_bub_ms &pos )
{
    return get_keg_capacity( pos ) > 0_ml;
}

static void displace_items_except_one_liquid( const tripoint_bub_ms &examp )
{
    map &here = get_map();
    // Temporarily replace the real furniture with a fake furniture with NOITEM
    const furn_id previous_furn = here.furn( examp );
    here.furn_set( examp, furn_id( "f_no_item" ) );

    bool liquid_present = false;
    map_stack items = here.i_at( examp );
    for( map_stack::iterator it = items.begin(); it != items.end(); ) {
        //TODO!:check
        if( !( *it )->made_of( LIQUID ) || liquid_present ) {
            // This isn't a liquid or there was already another kind of liquid inside,
            // so this has to be moved.
            // This will add items to a space near the vat, because it's flagged as NOITEM.
            detached_ptr<item> det;
            it = items.erase( it, &det );
            items.insert( std::move( det ) );
        } else {
            it++;
            liquid_present = true;
        }
    }

    // Replace the real furniture
    here.furn_set( examp, previous_furn );
}

void iexamine::keg( player &p, const tripoint_bub_ms &examp )
{
    none( p, examp );
    map &here = get_map();
    const auto rubber_hose = itype_id( "hose" );
    const auto keg_name = here.name( examp );
    units::volume keg_cap = get_keg_capacity( examp );
    const auto furn_id = here.furn( examp );
    const auto &furn = furn_id.obj();
    const auto is_plumbed_tank = is_fluid_grid_tank( furn );
    const auto connected_variant = fluid_grid_connected_variant( furn_id );
    const auto disconnected_variant = fluid_grid_disconnected_variant( furn_id );
    const auto can_plumb_tank = connected_variant && p.has_amount( itype_plumber_toolkit, 1 );
    const auto can_disconnect_tank = disconnected_variant && p.has_amount( itype_plumber_toolkit, 1 );
    const auto notify_contents_changed = [&]( const tripoint_bub_ms & where ) {
        if( is_fluid_grid_tank( here.furn( where ).obj() ) ) {
            fluid_grid::on_contents_changed( bub_to_abs( where ) );
        }
    };
    const auto transfer_tank_liquid_to_grid = [&]( const tripoint_bub_ms & where ) {
        const auto pos_abs_omt = project_to<coords::omt>( bub_to_abs( where ) );
        auto items = here.i_at( where );
        auto transferred = std::vector<item *> {};
        std::ranges::for_each( items, [&]( item * it ) {
            if( it != nullptr && it->made_of( LIQUID ) ) {
                const auto pos_abs_ms = bub_to_abs( where );
                if( fluid_grid::assign_tank_liquid( pos_abs_ms, it->typeId() ) ) {
                    const auto added = fluid_grid::add_liquid_charges( pos_abs_omt, it->typeId(),
                                       it->charges );
                    it->charges -= added;
                    if( it->charges <= 0 ) {
                        transferred.push_back( it );
                    }
                }
            }
        } );
        std::ranges::for_each( transferred, [&]( item * it ) {
            here.i_rem( where, it );
        } );
    };

    if( is_plumbed_tank ) {
        const auto pos_abs_ms = bub_to_abs( examp );
        const auto pos_abs_omt = project_to<coords::omt>( pos_abs_ms );
        const auto stats = fluid_grid::storage_stats_at( pos_abs_omt );
        const auto is_universal_tank = furn.fluid_grid->universal_liquids;
        auto assigned_liquid = std::optional<itype_id> {};
        if( is_universal_tank ) {
            const auto *vars = here.furn_vars( examp );
            if( vars != nullptr ) {
                const auto assigned_id = vars->get( "fluid_grid_assigned_liquid", "" );
                if( !assigned_id.empty() ) {
                    assigned_liquid = itype_id( assigned_id );
                }
            }
        }
        const auto can_dispense_liquid = [&]( const itype_id & liquid ) {
            return furn.fluid_grid->allows_liquid( liquid ) &&
                   ( !is_universal_tank || ( assigned_liquid && liquid == *assigned_liquid ) );
        };
        const auto liquid_types = stats.stored_by_type | std::views::filter( [&]( const auto & entry ) {
            return entry.second > 0_ml && can_dispense_liquid( entry.first );
        } ) | std::views::keys | std::ranges::to<std::vector>();
        const auto assignable_liquid_types = stats.stored_by_type | std::views::filter( [&](
        const auto & entry ) {
            return entry.second > 0_ml && furn.fluid_grid->allows_liquid( entry.first );
        } ) | std::views::keys | std::ranges::to<std::vector>();
        auto liquid_type = itype_water;
        auto available = 0;

        if( liquid_types.empty() ) {
            add_msg( m_info, stats.stored > 0_ml && is_universal_tank && !assigned_liquid ?
                     _( "The fluid grid has liquid, but this tank has no liquid assigned to dispense." ) :
                     _( "It is empty." ) );
        }

        enum options {
            DISPENSE,
            HAVE_A_DRINK,
            FILL,
            EXAMINE,
            DISCONNECT_FROM_FLUID_GRID,
            UNASSIGN_TANK,
            DISPENSE_LIQUID_BASE = 100,
            DRINK_LIQUID_BASE = 200,
            ASSIGN_LIQUID_BASE = 300,
        };
        uilist selectmenu;
        for( auto index = size_t{ 0 }; index < liquid_types.size(); ++index ) {
            const auto &type = liquid_types[index];
            selectmenu.addentry( DISPENSE_LIQUID_BASE + static_cast<int>( index ), true,
                                 MENU_AUTOASSIGN, _( "Dispense or dump %s" ),
                                 item::nname( type ) );
            if( type->comestible ) {
                selectmenu.addentry( DRINK_LIQUID_BASE + static_cast<int>( index ), true,
                                     MENU_AUTOASSIGN, _( "Have a drink of %s" ),
                                     item::nname( type ) );
            }
        }
        if( is_universal_tank && !assigned_liquid ) {
            for( auto index = size_t{ 0 }; index < assignable_liquid_types.size(); ++index ) {
                const auto &type = assignable_liquid_types[index];
                selectmenu.addentry( ASSIGN_LIQUID_BASE + static_cast<int>( index ), true,
                                     MENU_AUTOASSIGN, _( "Set dispensing liquid to %s" ), item::nname( type ) );
            }
        } else if( is_universal_tank && assigned_liquid ) {
            selectmenu.addentry( UNASSIGN_TANK, true, MENU_AUTOASSIGN,
                                 _( "Unassign tank" ) );
        }
        selectmenu.addentry( FILL, true, MENU_AUTOASSIGN, _( "Fill" ) );
        selectmenu.addentry( EXAMINE, true, MENU_AUTOASSIGN, _( "Examine" ) );
        if( can_disconnect_tank ) {
            selectmenu.addentry( DISCONNECT_FROM_FLUID_GRID, true, MENU_AUTOASSIGN,
                                 _( "Disconnect from fluid grid" ) );
        }
        selectmenu.text = _( "Select an action" );
        selectmenu.query();
        auto selected_action = selectmenu.ret;
        if( selectmenu.ret >= DISPENSE_LIQUID_BASE && selectmenu.ret < DRINK_LIQUID_BASE ) {
            const auto index = static_cast<size_t>( selectmenu.ret - DISPENSE_LIQUID_BASE );
            liquid_type = liquid_types[index];
            available = fluid_grid::liquid_charges_at( pos_abs_omt, liquid_type );
            selected_action = DISPENSE;
        } else if( selectmenu.ret >= DRINK_LIQUID_BASE &&
                   selectmenu.ret < DRINK_LIQUID_BASE + static_cast<int>( liquid_types.size() ) ) {
            const auto index = static_cast<size_t>( selectmenu.ret - DRINK_LIQUID_BASE );
            liquid_type = liquid_types[index];
            available = fluid_grid::liquid_charges_at( pos_abs_omt, liquid_type );
            selected_action = HAVE_A_DRINK;
        } else if( is_universal_tank && selectmenu.ret >= ASSIGN_LIQUID_BASE &&
                   selectmenu.ret < ASSIGN_LIQUID_BASE + static_cast<int>( assignable_liquid_types.size() ) ) {
            const auto index = static_cast<size_t>( selectmenu.ret - ASSIGN_LIQUID_BASE );
            liquid_type = assignable_liquid_types[index];
            selected_action = ASSIGN_LIQUID_BASE;
        } else if( is_universal_tank && assigned_liquid && selectmenu.ret == UNASSIGN_TANK ) {
            liquid_type = *assigned_liquid;
            selected_action = UNASSIGN_TANK;
        }

        const auto use_grid_liquid = [&]( const auto & fn ) -> int {
            auto target_sm = tripoint_abs_sm{};
            auto target_pos = point_sm_ms{};
            std::tie( target_sm, target_pos ) = project_remain<coords::sm>( pos_abs_ms );
            auto *target_submap = MAPBUFFER_REGISTRY.get(
                                      get_map().get_bound_dimension() ).lookup_submap( target_sm );
            if( target_submap == nullptr )
            {
                return 0;
            }

            auto &items = target_submap->get_items( target_pos );
            auto liquid_item = item::spawn( liquid_type, calendar::turn, available );
            auto iter = items.insert( items.end(), std::move( liquid_item ) );
            item *water_item = *iter;
            const auto before = water_item->charges;
            fn( *water_item );
            const auto &item_ptrs = items.as_vector();
            const auto still_here = std::ranges::find( item_ptrs, water_item ) != item_ptrs.end();
            if( still_here )
            {
                const auto used = before - water_item->charges;
                items.remove( water_item );
                return used;
            }
            return before;
        };

        switch( selected_action ) {
            case UNASSIGN_TANK: {
                const auto &requirements = requirement_id( "fluid_grid_unassign" ).obj();
                if( !check_fluid_grid_requirements( p, requirement_id( "fluid_grid_unassign" ) ) ) {
                    return;
                }
                if( fluid_grid::unassign_tank_liquid( pos_abs_ms ) ) {
                    p.i_add( item::spawn( rubber_hose, calendar::turn ) );
                    consume_fluid_grid_requirements( p, requirements );
                    add_msg( m_info, _( "You unassign the %s." ), keg_name );
                } else {
                    add_msg( m_info, _( "The rest of the fluid grid cannot hold this tank's liquid." ) );
                }
                return;
            }

            case ASSIGN_LIQUID_BASE: {
                const auto &requirements = requirement_id( "fluid_grid_assign" ).obj();
                if( !check_fluid_grid_requirements( p, requirement_id( "fluid_grid_assign" ) ) ) {
                    return;
                }
                if( fluid_grid::set_tank_assigned_liquid( pos_abs_ms, liquid_type ) ) {
                    consume_fluid_grid_requirements( p, requirements );
                    add_msg( m_info, _( "This tank is now assigned to dispense %s." ), item::nname( liquid_type ) );
                }
                return;
            }

            case DISPENSE: {
                const auto used = use_grid_liquid( [&]( item & water_item ) {
                    liquid_handler::handle_liquid( water_item );
                } );
                if( used > 0 ) {
                    fluid_grid::drain_liquid_charges( pos_abs_omt, liquid_type, used );
                }
                return;
            }

            case HAVE_A_DRINK: {
                auto target_sm = tripoint_abs_sm{};
                auto target_pos = point_sm_ms{};
                std::tie( target_sm, target_pos ) = project_remain<coords::sm>( pos_abs_ms );
                auto *target_submap = MAPBUFFER_REGISTRY.get(
                                          get_map().get_bound_dimension() ).lookup_submap( target_sm );
                if( target_submap == nullptr ) {
                    return;
                }

                auto &items = target_submap->get_items( target_pos );
                auto liquid_item = item::spawn( liquid_type, calendar::turn, available );
                auto iter = items.insert( items.end(), std::move( liquid_item ) );
                item *water_item = *iter;
                const auto before = water_item->charges;
                if( !p.eat( *water_item ) ) {
                    const auto &item_ptrs = items.as_vector();
                    const auto still_here = std::ranges::find( item_ptrs, water_item ) != item_ptrs.end();
                    if( still_here ) {
                        items.remove( water_item );
                    }
                    return;
                }
                auto used = 0;
                const auto &item_ptrs = items.as_vector();
                const auto still_here = std::ranges::find( item_ptrs, water_item ) != item_ptrs.end();
                if( still_here ) {
                    used = before - water_item->charges;
                    items.remove( water_item );
                } else {
                    used = before;
                }
                if( used > 0 ) {
                    fluid_grid::drain_liquid_charges( pos_abs_omt, liquid_type, used );
                    p.moves -= to_moves<int>( 5_seconds );
                }
                return;
            }

            case FILL: {
                auto drinks_inv = p.items_with( [&pos_abs_ms]( const item & it ) {
                    return it.made_of( LIQUID ) && fluid_grid::tank_allows_liquid( pos_abs_ms, it.typeId() );
                } );
                if( drinks_inv.empty() ) {
                    add_msg( m_info, _( "You don't have any liquids to fill the %s with." ), keg_name );
                    return;
                }
                auto drink_types = std::vector<itype_id> {};
                auto drink_names = std::vector<std::string> {};
                std::ranges::for_each( drinks_inv, [&]( const auto & drink ) {
                    if( std::ranges::find( drink_types, drink->typeId() ) == drink_types.end() ) {
                        drink_types.push_back( drink->typeId() );
                        drink_names.push_back( item::nname( drink->typeId() ) );
                    }
                } );

                auto drink_index = 0;
                if( drink_types.size() > 1 ) {
                    drink_index = uilist( _( "Store which drink?" ), drink_names );
                    if( drink_index < 0 || static_cast<size_t>( drink_index ) >= drink_types.size() ) {
                        drink_index = -1;
                    }
                } else {
                    if( !query_yn( _( "Fill the %1$s with %2$s?" ),
                                   keg_name, drink_names[0].c_str() ) ) {
                        drink_index = -1;
                    }
                }
                if( drink_index < 0 ) {
                    return;
                }

                const auto drink_type = drink_types[ drink_index ];
                const auto charges_held = p.charges_of( drink_type );
                if( !confirm_fluid_grid_contamination( pos_abs_omt, drink_type ) ) {
                    return;
                }
                if( !fluid_grid::assign_tank_liquid( pos_abs_ms, drink_type ) ) {
                    add_msg( m_info, _( "This tank is assigned to a different liquid." ) );
                    return;
                }
                const auto added = fluid_grid::add_liquid_charges( pos_abs_omt, drink_type, charges_held );
                if( added <= 0 ) {
                    add_msg( m_info, _( "The %s cannot hold any more liquid." ), keg_name );
                    return;
                }
                p.use_charges( drink_type, added );
                add_msg( _( "You fill the %1$s with %2$s." ), keg_name, item::nname( drink_type ) );
                p.moves -= to_moves<int>( 10_seconds );
                return;
            }

            case EXAMINE: {
                const auto fluid_stats = fluid_grid::storage_stats_at( pos_abs_omt );
                add_msg( m_info, _( "Fluid grid storage: %1$s/%2$s %3$s." ),
                         format_volume( fluid_stats.stored ),
                         format_volume( fluid_stats.capacity ),
                         volume_units_abbr() );
                add_msg( m_info, _( "This tank can dispense:" ) );
                auto dispensable_liquids = fluid_stats.stored_by_type |
                std::views::filter( [&]( const auto & entry ) {
                    return entry.second > 0_ml && can_dispense_liquid( entry.first );
                } );
                if( std::ranges::empty( dispensable_liquids ) ) {
                    add_msg( m_info, is_universal_tank && !assigned_liquid ?
                             _( "No liquid is assigned to this tank." ) :
                             _( "No dispensable liquid is stored in the fluid grid." ) );
                } else {
                    std::ranges::for_each( dispensable_liquids, [&fluid_stats]( const auto & entry ) {
                        const auto liquid = item( entry.first, calendar::turn );
                        const auto maximum = fluid_stats.capacity_by_type.at( entry.first );
                        add_msg( m_info, colorize( string_format( _( "%1$s: %2$s %3$s." ),
                                                   item::nname( entry.first ), format_volume( entry.second ) +
                                                   " / " + format_volume( maximum ), volume_units_abbr() ),
                                                   liquid.color() ) );
                    } );
                }
                add_msg( m_info, _( "Liquids stored in the fluid grid:" ) );
                auto grid_liquids = fluid_stats.stored_by_type |
                std::views::filter( []( const auto & entry ) {
                    return entry.second > 0_ml;
                } );
                if( std::ranges::empty( grid_liquids ) ) {
                    add_msg( m_info, _( "The fluid grid is empty." ) );
                } else {
                    std::ranges::for_each( grid_liquids, [&fluid_stats]( const auto & entry ) {
                        const auto liquid = item( entry.first, calendar::turn );
                        const auto maximum = fluid_stats.capacity_by_type.at( entry.first );
                        add_msg( m_info, colorize( string_format( _( "%1$s: %2$s %3$s." ),
                                                   item::nname( entry.first ), format_volume( entry.second ) +
                                                   " / " + format_volume( maximum ), volume_units_abbr() ),
                                                   liquid.color() ) );
                    } );
                }
                return;
            }

            case DISCONNECT_FROM_FLUID_GRID:
                if( !fluid_grid::disconnect_tank( pos_abs_ms ) ) {
                    add_msg( m_info, _( "The rest of the fluid grid cannot hold this tank's liquid." ) );
                    return;
                }
                if( !disconnected_variant ) {
                    return;
                }
                here.furn_set( examp, *disconnected_variant );
                fluid_grid::on_structure_changed( pos_abs_ms );
                add_msg( m_info, _( "You disconnect the %s from the fluid grid." ), keg_name );
                return;

            default:
                return;
        }
    }

    const bool has_container_with_liquid = map_cursor( examp ).has_item_with( []( const item & it ) {
        return !it.is_container_empty() && it.can_unload_liquid();
    } );
    const bool liquid_present = map_cursor( examp ).has_item_with( []( const item & it ) {
        return it.made_of( LIQUID );
    } );

    if( !liquid_present || has_container_with_liquid ) {
        add_msg( m_info, _( "It is empty." ) );
        if( can_plumb_tank || can_disconnect_tank ) {
            enum options {
                ADD_TO_FLUID_GRID,
                DISCONNECT_FROM_FLUID_GRID,
                FILL,
            };
            uilist selectmenu;
            if( can_plumb_tank ) {
                selectmenu.addentry( ADD_TO_FLUID_GRID, true, MENU_AUTOASSIGN,
                                     _( "Add to fluid grid" ) );
            }
            if( can_disconnect_tank ) {
                selectmenu.addentry( DISCONNECT_FROM_FLUID_GRID, true, MENU_AUTOASSIGN,
                                     _( "Disconnect from fluid grid" ) );
            }
            selectmenu.addentry( FILL, true, MENU_AUTOASSIGN, _( "Fill" ) );
            selectmenu.text = _( "Select an action" );
            selectmenu.query();
            if( selectmenu.ret == ADD_TO_FLUID_GRID ) {
                displace_items_except_one_liquid( examp );
                if( !connected_variant ) {
                    return;
                }
                const auto pos_abs_omt = project_to<coords::omt>( bub_to_abs( examp ) );
                if( !confirm_fluid_grid_contamination_for_items( pos_abs_omt, here.i_at( examp ) ) ) {
                    return;
                }
                here.furn_set( examp, *connected_variant );
                fluid_grid::on_structure_changed( bub_to_abs( examp ) );
                transfer_tank_liquid_to_grid( examp );
                add_msg( m_info, _( "You connect the %s to the fluid grid." ), keg_name );
                return;
            } else if( selectmenu.ret == DISCONNECT_FROM_FLUID_GRID ) {
                if( !fluid_grid::disconnect_tank( bub_to_abs( examp ) ) ) {
                    add_msg( m_info, _( "The rest of the fluid grid cannot hold this tank's liquid." ) );
                    return;
                }
                if( !disconnected_variant ) {
                    return;
                }
                here.furn_set( examp, *disconnected_variant );
                fluid_grid::on_structure_changed( bub_to_abs( examp ) );
                add_msg( m_info, _( "You disconnect the %s from the fluid grid." ), keg_name );
                return;
            } else if( selectmenu.ret < 0 ) {
                return;
            }
        }
        // Get list of all drinks
        auto drinks_inv = p.items_with( []( const item & it ) {
            return it.made_of( LIQUID );
        } );
        if( drinks_inv.empty() ) {
            add_msg( m_info, _( "You don't have any drinks to fill the %s with." ), keg_name );
            return;
        }
        // Make lists of unique drinks... about third time we do this, maybe we ought to make a function next time
        std::vector<itype_id> drink_types;
        std::vector<std::string> drink_names;
        std::vector<double> drink_rot;
        for( auto &drink : drinks_inv ) {
            auto found_drink = std::ranges::find( drink_types, drink->typeId() );
            if( found_drink == drink_types.end() ) {
                drink_types.push_back( drink->typeId() );
                drink_names.push_back( item::nname( drink->typeId() ) );
                drink_rot.push_back( drink->get_relative_rot() );
            } else {
                auto rot_iter = std::next( drink_rot.begin(), std::distance( drink_types.begin(), found_drink ) );
                // Yep, worst rot wins.
                *rot_iter = std::max( *rot_iter, drink->get_relative_rot() );
            }
        }
        // Choose drink to store in keg from list
        int drink_index = 0;
        if( drink_types.size() > 1 ) {
            drink_index = uilist( _( "Store which drink?" ), drink_names );
            if( drink_index < 0 || static_cast<size_t>( drink_index ) >= drink_types.size() ) {
                drink_index = -1;
            }
        } else { //Only one drink type was in inventory, so it's automatically used
            if( !query_yn( _( "Fill the %1$s with %2$s?" ),
                           keg_name, drink_names[0].c_str() ) ) {
                drink_index = -1;
            }
        }
        if( drink_index < 0 ) {
            return;
        }

        // First empty the keg of foreign objects
        displace_items_except_one_liquid( examp );

        //Store liquid chosen in the keg
        itype_id drink_type = drink_types[ drink_index ];
        int charges_held = p.charges_of( drink_type );
        detached_ptr<item> drink = item::spawn( drink_type, calendar::start_of_cataclysm );
        drink->set_relative_rot( drink_rot[ drink_index ] );
        drink->charges = 0;
        bool keg_full = false;
        for( int i = 0; i < charges_held && !keg_full; i++ ) {
            g->u.use_charges( drink->typeId(), 1 );
            drink->charges++;
            keg_full = drink->volume() >= keg_cap;
        }
        if( keg_full ) {
            add_msg( _( "You completely fill the %1$s with %2$s." ),
                     keg_name, item::nname( drink_type ) );
        } else {
            add_msg( _( "You fill the %1$s with %2$s." ),
                     keg_name, item::nname( drink_type ) );
        }
        p.moves -= to_moves<int>( 10_seconds );
        here.i_clear( examp );
        here.add_item( examp, std::move( drink ) );
        notify_contents_changed( examp );
        return;
    } else {
        // First empty the keg of foreign objects
        displace_items_except_one_liquid( examp );

        map_stack items = here.i_at( examp );
        item &drink = items.only_item();
        const std::string drink_tname = drink.tname();
        const std::string drink_nname = item::nname( drink.typeId() );
        enum options {
            DISPENSE,
            HAVE_A_DRINK,
            REFILL,
            EXAMINE,
            ADD_TO_FLUID_GRID,
            DISCONNECT_FROM_FLUID_GRID,
        };
        uilist selectmenu;
        selectmenu.addentry( DISPENSE, drink.made_of( LIQUID ), MENU_AUTOASSIGN,
                             _( "Dispense or dump %s" ), drink_tname );
        selectmenu.addentry( HAVE_A_DRINK, drink.is_food() && drink.made_of( LIQUID ),
                             MENU_AUTOASSIGN, _( "Have a drink" ) );
        selectmenu.addentry( REFILL, true, MENU_AUTOASSIGN, _( "Refill" ) );
        selectmenu.addentry( EXAMINE, true, MENU_AUTOASSIGN, _( "Examine" ) );
        if( can_plumb_tank ) {
            selectmenu.addentry( ADD_TO_FLUID_GRID, true, MENU_AUTOASSIGN,
                                 _( "Add to fluid grid" ) );
        }
        if( can_disconnect_tank ) {
            selectmenu.addentry( DISCONNECT_FROM_FLUID_GRID, true, MENU_AUTOASSIGN,
                                 _( "Disconnect from fluid grid" ) );
        }

        selectmenu.text = _( "Select an action" );
        selectmenu.query();

        const auto pos_abs_omt = project_to<coords::omt>( bub_to_abs( examp ) );
        switch( selectmenu.ret ) {
            case DISPENSE:
                if( liquid_handler::handle_liquid( **items.begin() ) ) {
                    add_msg( _( "You squeeze the last drops of %1$s from the %2$s." ),
                             drink_tname, keg_name );
                }
                notify_contents_changed( examp );
                return;

            case HAVE_A_DRINK:
                if( !p.eat( drink ) ) {
                    return; // They didn't actually drink
                }

                if( drink.charges == 0 ) {
                    add_msg( _( "You squeeze the last drops of %1$s from the %2$s." ),
                             drink_tname, keg_name );
                    here.i_clear( examp );
                }
                notify_contents_changed( examp );
                p.moves -= to_moves<int>( 5_seconds );
                return;

            case REFILL: {
                if( drink.volume() >= keg_cap ) {
                    add_msg( _( "The %s is completely full." ), keg_name );
                    return;
                }
                int charges_held = p.charges_of( drink.typeId() );
                if( charges_held < 1 ) {
                    add_msg( m_info, _( "You don't have any %1$s to fill the %2$s with." ),
                             drink_nname, keg_name );
                    return;
                }
                detached_ptr<item> tmp = item::spawn( drink.typeId(), calendar::turn, charges_held );
                tmp = pour_into_keg( examp, std::move( tmp ) );
                if( tmp ) { // tmp->charges contains the charges left after pouring into the keg
                    p.use_charges( drink.typeId(), charges_held - tmp->charges );
                } else { // tmp being empty means all charges were used up
                    p.use_charges( drink.typeId(), charges_held );
                }
                add_msg( _( "You fill the %1$s with %2$s." ), keg_name, drink_nname );
                notify_contents_changed( examp );
                p.moves -= to_moves<int>( 10_seconds );
                return;
            }

            case EXAMINE: {
                add_msg( m_info, _( "It contains %s (%d), %0.f%% full." ),
                         drink_tname, drink.charges, drink.volume() * 100.0 / keg_cap );
                return;
            }

            case ADD_TO_FLUID_GRID: {
                displace_items_except_one_liquid( examp );
                if( !connected_variant ) {
                    return;
                }
                if( !confirm_fluid_grid_contamination_for_items( pos_abs_omt, here.i_at( examp ) ) ) {
                    return;
                }
                here.furn_set( examp, *connected_variant );
                fluid_grid::on_structure_changed( bub_to_abs( examp ) );
                transfer_tank_liquid_to_grid( examp );
                add_msg( m_info, _( "You connect the %s to the fluid grid." ), keg_name );
                return;
            }

            case DISCONNECT_FROM_FLUID_GRID:
                if( !fluid_grid::disconnect_tank( bub_to_abs( examp ) ) ) {
                    add_msg( m_info, _( "The rest of the fluid grid cannot hold this tank's liquid." ) );
                    return;
                }
                if( !disconnected_variant ) {
                    return;
                }
                here.furn_set( examp, *disconnected_variant );
                fluid_grid::on_structure_changed( bub_to_abs( examp ) );
                add_msg( m_info, _( "You disconnect the %s from the fluid grid." ), keg_name );
                return;

            default:
                return;
        }
    }
}

/**
 * Pour liquid into a keg (furniture) on the map. The transferred charges (if any)
 * will be removed from the liquid item.
 * @return Any remaining liquid.
 */
detached_ptr<item> iexamine::pour_into_keg( const tripoint_bub_ms &pos,
        detached_ptr<item> &&liquid )
{
    const units::volume keg_cap = get_keg_capacity( pos );
    if( keg_cap <= 0_ml ) {
        return std::move( liquid );
    }
    map &here = get_map();
    const auto is_plumbed = is_fluid_grid_tank( here.furn( pos ).obj() );
    const auto notify_contents_changed = [&]( const tripoint_bub_ms & where ) {
        if( is_fluid_grid_tank( here.furn( where ).obj() ) ) {
            fluid_grid::on_contents_changed( bub_to_abs( where ) );
        }
    };
    const auto keg_name = here.name( pos );
    item &obj = *liquid;

    if( is_plumbed ) {
        const auto pos_abs_ms = bub_to_abs( pos );
        const auto pos_abs_omt = project_to<coords::omt>( pos_abs_ms );
        if( !confirm_fluid_grid_contamination( pos_abs_omt, liquid->typeId() ) ) {
            return std::move( liquid );
        }
        if( !fluid_grid::assign_tank_liquid( pos_abs_ms, liquid->typeId() ) ) {
            add_msg( m_info, _( "This tank is assigned to a different liquid." ) );
            return std::move( liquid );
        }
        const auto added = fluid_grid::add_liquid_charges( pos_abs_omt, liquid->typeId(),
                           liquid->charges );
        if( added > 0 ) {
            add_msg( _( "You pour %1$s into the %2$s." ), obj.tname(), keg_name );
            liquid->charges -= added;
        }
        if( liquid->charges == 0 ) {
            return detached_ptr<item>();
        }
        return std::move( liquid );
    }

    auto stack = here.i_at( pos );
    if( stack.empty() ) {
        int charges = liquid->charges;
        here.add_item( pos, std::move( liquid ) );
        obj.charges = 0;
        while( charges > 0 && obj.volume() < keg_cap ) {
            obj.charges++;
            charges--;
        }
        add_msg( _( "You pour %1$s into the %2$s." ), obj.tname(), keg_name );
        if( charges > 0 ) {
            detached_ptr<item> ret = item::spawn( obj );
            ret->charges = charges;
            notify_contents_changed( pos );
            return ret;
        }
        notify_contents_changed( pos );
        return detached_ptr<item>();
    } else if( stack.only_item().typeId() != liquid->typeId() ) {
        add_msg( _( "The %s already contains some %s, you can't add a different liquid to it." ),
                 keg_name, item::nname( stack.only_item().typeId() ) );
        return std::move( liquid );
    } else {
        item &drink = stack.only_item();
        if( drink.volume() >= keg_cap ) {
            add_msg( _( "The %s is full." ), keg_name );
            return std::move( liquid );
        }
        while( liquid->charges > 0 && drink.volume() < keg_cap ) {
            drink.charges++;
            liquid->charges--;
        }
        add_msg( _( "You pour %1$s into the %2$s." ), obj.tname(), keg_name );
        if( liquid->charges == 0 ) {
            notify_contents_changed( pos );
            return detached_ptr<item>();
        }
    }

    notify_contents_changed( pos );
    return std::move( liquid );
}

//Note that these three functions are checked by pointer in map::water_from. Yes it's awful.
void iexamine::water_source( player &, const tripoint_bub_ms &examp )
{
    // Routed to map::water_from to handle poison
    liquid_handler::handle_liquid( examp );
}

//Note that these three functions are checked by pointer in map::water_from. Yes it's awful.
void iexamine::clean_water_source( player &, const tripoint_bub_ms & )
{
    liquid_handler::handle_liquid( item::spawn( "water_clean", calendar::start_of_cataclysm,
                                   item::INFINITE_CHARGES ) );
}

//Note that these three functions are checked by pointer in map::water_from. Yes it's awful.
void iexamine::liquid_source( player &, const tripoint_bub_ms &examp )
{
    liquid_handler::handle_liquid( item::spawn( get_map().furn( examp ).obj().provides_liquids,
                                   calendar::turn, item::INFINITE_CHARGES ) );
}

auto iexamine::fluid_grid_fixture( player &p, const tripoint_bub_ms &examp ) -> void
{
    map &here = get_map();
    const auto rubber_hose = itype_id( "hose" );
    const auto has_lootable_items = !here.i_at( examp ).empty();
    if( has_lootable_items ) {
        uilist selection_menu;
        selection_menu.text = _( "Select an action" );
        selection_menu.addentry( 0, true, 'g', _( "Get items" ) );
        selection_menu.addentry( 1, true, 'w', _( "Use fixture" ) );
        selection_menu.query();
        if( selection_menu.ret == 0 ) {
            none( p, examp );
            pickup::pick_up( examp, 0 );
            return;
        }
        if( selection_menu.ret != 1 ) {
            return;
        }
    }

    const auto &furn = here.furn( examp ).obj();
    if( !furn.fluid_grid || furn.fluid_grid->role != fluid_grid_role::fixture ) {
        add_msg( m_info, _( "It is not connected to a fluid grid fixture." ) );
        return;
    }
    const auto &fluid_grid = *furn.fluid_grid;
    const auto fixture_name = here.name( examp );
    if( !fluid_grid.allow_output ) {
        add_msg( m_info, _( "The %s has no usable output." ), fixture_name );
        return;
    }

    const auto pos_abs_ms = bub_to_abs( examp );
    const auto pos_abs_omt = project_to<coords::omt>( pos_abs_ms );

    const auto fluid_stats = fluid_grid::storage_stats_at( pos_abs_omt );
    const auto available_liquids = fluid_stats.stored_by_type
    | std::views::filter( [&]( const auto & entry ) {
        return entry.second > 0_ml && fluid_grid.allows_liquid( entry.first );
    } )
    | std::views::keys
    | std::ranges::to<std::vector>();
    auto assigned_liquid = std::optional<itype_id> {};
    if( !fluid_grid.universal_liquids ) {
        const auto *vars = here.furn_vars( examp );
        if( vars != nullptr ) {
            const auto assigned_id = vars->get( "fluid_grid_assigned_liquid", "" );
            if( !assigned_id.empty() ) {
                assigned_liquid = itype_id( assigned_id );
            }
        }
    }
    if( available_liquids.empty() && ( fluid_grid.universal_liquids || !assigned_liquid ) ) {
        add_msg( m_info, _( "The %s is dry." ), fixture_name );
        return;
    }

    auto liquid_type = available_liquids.empty() ? assigned_liquid.value_or( itype_water ) :
                       available_liquids.front();
    if( fluid_grid.universal_liquids ) {
        if( available_liquids.size() > 1 ) {
            uilist liquid_menu;
            liquid_menu.text = _( "Select a liquid" );
            for( auto index = size_t{ 0 }; index < available_liquids.size(); ++index ) {
                const auto &type = available_liquids[index];
                liquid_menu.addentry( static_cast<int>( index ), true, MENU_AUTOASSIGN,
                                      item::nname( type ) );
            }
            liquid_menu.query();
            if( liquid_menu.ret < 0 ) {
                return;
            }
            liquid_type = available_liquids[static_cast<size_t>( liquid_menu.ret )];
        }
    } else {
        enum options {
            DISPENSE_ASSIGNED_LIQUID,
            UNASSIGN_FIXTURE,
            ASSIGN_LIQUID_BASE = 100,
        };
        uilist liquid_menu;
        liquid_menu.text = _( "Select an action" );
        if( assigned_liquid &&
            std::ranges::find( available_liquids, *assigned_liquid ) != available_liquids.end() ) {
            liquid_menu.addentry( DISPENSE_ASSIGNED_LIQUID, true, MENU_AUTOASSIGN,
                                  _( "Dispense %s" ), item::nname( *assigned_liquid ) );
        }
        if( assigned_liquid ) {
            liquid_menu.addentry( UNASSIGN_FIXTURE, true, MENU_AUTOASSIGN,
                                  _( "Unassign fixture" ) );
        } else {
            for( auto index = size_t{ 0 }; index < available_liquids.size(); ++index ) {
                const auto &type = available_liquids[index];
                liquid_menu.addentry( ASSIGN_LIQUID_BASE + static_cast<int>( index ), true,
                                      MENU_AUTOASSIGN,
                                      _( "Assign fixture to %s" ), item::nname( type ) );
            }
        }
        liquid_menu.query();
        if( liquid_menu.ret >= ASSIGN_LIQUID_BASE &&
            liquid_menu.ret < ASSIGN_LIQUID_BASE + static_cast<int>( available_liquids.size() ) ) {
            const auto index = static_cast<size_t>( liquid_menu.ret - ASSIGN_LIQUID_BASE );
            const auto selected_liquid = available_liquids[index];
            const auto &requirements = requirement_id( "fluid_grid_assign" ).obj();
            if( !check_fluid_grid_requirements( p, requirement_id( "fluid_grid_assign" ) ) ) {
                return;
            }
            if( fluid_grid::set_fixture_assigned_liquid( pos_abs_ms, selected_liquid ) ) {
                consume_fluid_grid_requirements( p, requirements );
                add_msg( m_info, _( "The %1$s is now assigned to dispense %2$s." ), fixture_name,
                         item::nname( selected_liquid ) );
            }
            return;
        }
        if( liquid_menu.ret == UNASSIGN_FIXTURE && assigned_liquid ) {
            const auto &requirements = requirement_id( "fluid_grid_unassign" ).obj();
            if( !check_fluid_grid_requirements( p, requirement_id( "fluid_grid_unassign" ) ) ) {
                return;
            }
            if( fluid_grid::unassign_fixture_liquid( pos_abs_ms ) ) {
                p.i_add( item::spawn( rubber_hose, calendar::turn ) );
                consume_fluid_grid_requirements( p, requirements );
                add_msg( m_info, _( "You unassign the %s." ), fixture_name );
            }
            return;
        }
        if( liquid_menu.ret != DISPENSE_ASSIGNED_LIQUID || !assigned_liquid ||
            std::ranges::find( available_liquids, *assigned_liquid ) == available_liquids.end() ) {
            return;
        }
        liquid_type = *assigned_liquid;
    }
    const auto available = fluid_grid::liquid_charges_at( pos_abs_omt, liquid_type );
    auto target_sm = tripoint_abs_sm{};
    auto target_pos = point_sm_ms{};
    std::tie( target_sm, target_pos ) = project_remain<coords::sm>( pos_abs_ms );
    auto *target_submap = MAPBUFFER_REGISTRY.get(
                              get_map().get_bound_dimension() ).lookup_submap( target_sm );
    if( target_submap == nullptr ) {
        return;
    }

    auto &items = target_submap->get_items( target_pos );
    auto liquid_item = item::spawn( liquid_type, calendar::turn, available );
    auto iter = items.insert( items.end(), std::move( liquid_item ) );
    item *liquid_item_ptr = *iter;
    const auto before = liquid_item_ptr->charges;
    liquid_handler::handle_liquid( *liquid_item_ptr );
    auto used = 0;
    const auto &item_ptrs = items.as_vector();
    const auto still_here = std::ranges::find( item_ptrs, liquid_item_ptr ) != item_ptrs.end();
    if( still_here ) {
        used = before - liquid_item_ptr->charges;
        items.remove( liquid_item_ptr );
    } else {
        used = before;
    }
    if( used <= 0 ) {
        return;
    }

    fluid_grid::drain_liquid_charges( pos_abs_omt, liquid_type, used );
}

auto iexamine::lua_examine( player &p, const tripoint_bub_ms &examp ) -> void
{
    map &here = get_map();
    const auto &furn = here.furn( examp ).obj();
    if( !furn.examine_action_id.empty() ) {
        cata::run_lua_examine( furn.examine_action_id, p, examp );
        return;
    }

    const auto &ter = here.ter( examp ).obj();
    if( !ter.examine_action_id.empty() ) {
        cata::run_lua_examine( ter.examine_action_id, p, examp );
        return;
    }

    debugmsg( "Lua examine called at %s without a Lua examine action id", examp.to_string() );
}

std::vector<itype> furn_t::crafting_pseudo_item_types() const
{
    std::vector<itype> conversion;
    conversion.reserve( crafting_pseudo_items.size() );
    for( const itype_id &itid : crafting_pseudo_items ) {
        conversion.push_back( *itid );
    }
    return conversion;
}

std::vector<itype> furn_t::crafting_ammo_item_types() const
{
    const std::vector<itype> pseudo_list = crafting_pseudo_item_types();

    std::vector<itype> pseudo_ammo_list;
    if( !pseudo_list.empty() ) {
        for( const itype &pseudo : pseudo_list ) {
            if( !pseudo.tool ) {
                continue;
            }
            for( const auto &ammo : pseudo.tool->ammo_id ) {
                pseudo_ammo_list.push_back( *ammo->default_ammotype() );
            }
        }
    }
    return pseudo_ammo_list;
}

static int count_charges_in_list( const itype *type, const map_stack &items )
{
    for( const auto &candidate : items ) {
        if( candidate->type == type ) {
            return candidate->charges;
        }
    }
    return 0;
}

void iexamine::reload_furniture( player &p, const tripoint_bub_ms &examp )
{
    map &here = get_map();
    const furn_t &f = here.furn( examp ).obj();
    const std::vector<itype> ammo_types = f.crafting_ammo_item_types();

    // No fake item, no ammo, something is wrong here.
    if( ammo_types.empty() ) {
        debugmsg( ( "The %s has no crafting_pseudo_items or no defined ammo!" ), f.name() );
        return;
    }

    map_stack items_here = here.i_at( examp );
    std::vector<std::string> ammo_names;
    std::vector<itype> ammo_filtered;
    int ammo_index = 0;

    for( const itype &at : ammo_types ) {
        if( at.get_id() != itype_battery ) {
            ammo_names.emplace_back( at.nname( 1 ) );
            ammo_filtered.emplace_back( at );
        }
    }

    if( ammo_filtered.empty() ) {
        debugmsg( "Furniture %s has no valid ammo to reload!", f.name() );
        return;
    } else if( ammo_names.size() > 1 ) {
        ammo_index = uilist( _( "What would you like to change?" ), ammo_names );
        if( ammo_index < 0 || static_cast<size_t>( ammo_index ) >= ammo_names.size() ) {
            ammo_index = -1;
        }
    }
    if( ammo_index < 0 ) {
        return;
    }

    // HACK: Yes I know I'm converting from itype to itype_id and back again into a pointer.
    // It seems to be needed to make the appropriate connections?
    // Otherwise the part where it queries for the amount doesn't seem to work right.
    const itype *cur_ammo = &*ammo_types.at( ammo_index ).get_id();
    const int amount_in_furn = count_charges_in_list( cur_ammo, items_here );
    const int amount_in_inv = p.charges_of( cur_ammo->get_id() );
    if( amount_in_furn > 0 ) {
        if( p.query_yn( _( "The %1$s contains %2$d %3$s.  Unload?" ), f.name(), amount_in_furn,
                        cur_ammo->nname( amount_in_furn ) ) ) {
            auto items = here.i_at( examp );
            for( auto &itm : items ) {
                if( itm->type == cur_ammo ) {
                    g->u.assign_activity( std::make_unique<player_activity>( std::make_unique<pickup_activity_actor>(
                    std::vector<pickup::pick_drop_selection> { { itm, std::nullopt, {} } }, g->u.bub_pos() ) ) );
                    return;
                }
            }
        }
    }

    // Count every fuel in the furniture, such as charcoal when loading coal.
    const auto max_reload_amount = cur_ammo->charges_per_volume( std::max( here.free_volume( examp ),
                                   0_ml ) );
    if( max_reload_amount <= 0 ) {
        return;
    }

    // Check for charcoal or coal to load around the rack as if crafting
    int amount_nearby = 0;
    if( cur_ammo->get_id() == itype_charcoal || cur_ammo->get_id() == itype_coal_lump ) {
        for( const tripoint_bub_ms &pt : here.points_in_radius( examp, PICKUP_RANGE ) ) {
            if( pt == examp ) {
                continue;
            }
            for( const item *it : here.i_at( pt ) ) {
                if( it->type == cur_ammo ) {
                    amount_nearby += it->charges;
                }
            }
        }
    }

    const int total_available = amount_in_inv + amount_nearby;
    if( total_available == 0 ) {
        //~ Reloading or restocking a piece of furniture, for example a forge.
        add_msg( m_info, _( "You need some %1$s to reload this %2$s." ),
                 cur_ammo->nname( 2 ),
                 f.name() );
        return;
    }
    const int max_amount = std::min( total_available, max_reload_amount );

    // For smoking racks, use total available as default (no artificial limits)
    int default_amount = max_amount;
    int actual_max = max_amount;

    //~ Loading fuel or other items into a piece of furniture.
    std::string source_desc = "";
    if( amount_in_inv > 0 && amount_nearby > 0 ) {
        source_desc = string_format( _( " (%d in inventory, %d nearby)" ), amount_in_inv, amount_nearby );
    } else if( amount_nearby > 0 ) {
        source_desc = string_format( _( " (%d nearby)" ), amount_nearby );
    }

    const std::string popupmsg = string_format( _( "Put how much %1$s into the %2$s?%3$s" ),
                                 cur_ammo->nname( actual_max ), f.name(), source_desc );
    int amount = string_input_popup()
                 .title( popupmsg )
                 .width( 20 )
                 .text( std::to_string( default_amount ) )
                 .only_digits( true )
                 .query_int();
    if( amount <= 0 ) {
        return;
    }

    // Prevent putting in too much coal
    if( amount > actual_max ) {
        amount = actual_max;
    }

    // First use from inventory,
    int remaining = amount;
    if( amount_in_inv > 0 ) {
        const int from_inv = std::min( remaining, amount_in_inv );
        p.use_charges( cur_ammo->get_id(), from_inv );
        remaining -= from_inv;
    }

    // Then use from nearby ground
    if( remaining > 0 && amount_nearby > 0 ) {
        for( const tripoint_bub_ms &pt : here.points_in_radius( examp, PICKUP_RANGE ) ) {
            if( pt == examp || remaining <= 0 ) {
                continue;
            }
            auto ground_items = here.i_at( pt );
            for( auto iter = ground_items.begin(); iter != ground_items.end() && remaining > 0; ) {
                item *it = *iter;
                if( it->type == cur_ammo ) {
                    const int to_take = std::min( remaining, it->charges );
                    if( to_take >= it->charges ) {
                        detached_ptr<item> det;
                        iter = ground_items.erase( iter, &det );
                        remaining -= to_take;
                    } else {
                        it->charges -= to_take;
                        remaining -= to_take;
                        ++iter;
                    }
                } else {
                    ++iter;
                }
            }
        }
    }

    auto items = here.i_at( examp );
    for( auto &itm : items ) {
        if( itm->type == cur_ammo ) {
            itm->charges += amount;
            amount = 0;
            break;
        }
    }
    if( amount != 0 ) {
        here.add_item( examp, item::spawn( cur_ammo->get_id(), calendar::turn, amount ) );
    }

    const int amount_in_furn_after_placing = count_charges_in_list( cur_ammo, items );
    //~ %1$s - furniture, %2$d - number, %3$s items.
    add_msg( _( "The %1$s contains %2$d %3$s." ), f.name(), amount_in_furn_after_placing,
             cur_ammo->nname( amount_in_furn_after_placing ) );

    add_msg( _( "You reload the %s." ), here.furnname( examp ) );
    p.moves -= to_moves<int>( 5_seconds );
}


void iexamine::use_furn_fake_item( player &p, const tripoint_bub_ms &examp )
{
    map &m = get_map();
    const tripoint_abs_ms abspos( bub_to_abs( examp ) );

    if( !m.has_furn( examp ) ) {
        debugmsg( "lost furniture at %s", examp.to_string() );
        return;
    }
    const furn_t &furniture = m.furn( examp ).obj();
    const std::vector<itype> item_type_list = furniture.crafting_pseudo_item_types();
    std::vector<itype> usable_item_types;
    std::vector<std::string> usable_item_names;
    if( item_type_list.empty() ) {
        debugmsg(
            "Furniture ( %s ) with use_furn_fake_item does not have fake item to use.",
            furniture.id.c_str()
        );
        return;
    }
    for( const itype &itt : item_type_list ) {
        if( !itt.has_use() ) {
            continue;
        }
        usable_item_types.push_back( itt );
        usable_item_names.push_back( itt.nname( 1 ) );
    }
    if( usable_item_types.empty() ) {
        debugmsg(
            "Furniture ( %s ) with use_furn_fake_item has no fake item with uses",
            furniture.id.c_str() );
        return;
    }

    int tool_index = 0;
    if( usable_item_types.size() > 1 ) {
        tool_index = uilist( _( "Which tool do you want to use?" ), usable_item_names );
        if( tool_index < 0 || static_cast<size_t>( tool_index ) >= usable_item_types.size() ) {
            tool_index = -1;
        }
    }
    if( tool_index < 0 ) {
        return;
    }

    const itype &cur_tool = usable_item_types.at( tool_index );
    item &fake_item = *item::spawn_temporary( cur_tool.get_id(), calendar::turn, 0 );
    const itype_id ammo = fake_item.ammo_default();
    fake_item.set_flag( flag_PSEUDO );

    enum class charges_type {
        grid, ammo_from_map, none
    };

    charges_type charge_type = charges_type::none;
    fake_item.charges = 0;

    if( fake_item.has_flag( flag_USES_GRID_POWER ) ) {
        const distribution_grid &grid = get_distribution_grid_tracker().grid_at( abspos );
        fake_item.charges = grid.get_resource();
        charge_type = charges_type::grid;
    } else if( ammo != itype_id::NULL_ID() ) {
        // Count every item of the ammo type, such as coal in a charcoal forge.
        for( const item *fuel : m.i_at( examp ) ) {
            if( fuel->is_ammo() && fake_item.ammo_types().contains( fuel->ammo_type() ) ) {
                fake_item.charges += fuel->charges;
            }
        }
        charge_type = charges_type::ammo_from_map;
    }

    const int original_charges = fake_item.charges;
    p.invoke_item( &fake_item, examp );

    // HACK: Evil hack incoming
    activity_handlers::repair_activity_hack::patch_activity_for_furniture( *g->u.activity, examp,
            cur_tool.get_id() );

    const int discharged_ammo = original_charges - fake_item.charges;

    if( discharged_ammo == 0 ) {
        return;
    }

    switch( charge_type ) {
        case charges_type::grid: {
            distribution_grid &grid = get_distribution_grid_tracker().grid_at( abspos );
            const int remainder = grid.mod_resource( -discharged_ammo );
            if( remainder != 0 ) {
                debugmsg( "Fake item %s discharged more charges than have in grid at %s.",
                          cur_tool.get_id().c_str(), abspos.to_string() );
            }
            return;
        }
        case charges_type::ammo_from_map: {
            int by_ref = discharged_ammo;
            m.use_charges( examp, 0, cur_tool.get_id(), by_ref );
            if( by_ref != 0 ) {
                debugmsg( "Discharged fake item %s more ammo than %s has at %s.",
                          cur_tool.get_id().c_str(),
                          furniture.id.c_str(),
                          examp.to_string()
                        );
            }
            return;
        }
        case charges_type::none:
            debugmsg( "Somehow changed charges of fake item %s without ammo type to %d.",
                      cur_tool.get_id().c_str(),
                      fake_item.charges
                    );
            return;
    }
}


static int getNearPumpCount( const tripoint_bub_ms &p )
{
    int result = 0;
    map &here = get_map();
    for( const tripoint_bub_ms &tmp : here.points_in_radius( p, 12 ) ) {
        const auto t = here.ter( tmp );
        if( t == ter_str_id( "t_gas_pump" ) || t == ter_str_id( "t_gas_pump_a" ) ) {
            result++;
        }
    }
    return result;
}

std::optional<tripoint_bub_ms> iexamine::getNearFilledGasTank( const tripoint_bub_ms &center,
        int &gas_units )
{
    map &here = get_map();
    std::optional<tripoint_bub_ms> tank_loc;
    int distance = INT_MAX;
    gas_units = 0;

    for( const tripoint_bub_ms &tmp : here.points_in_radius( center, SEEX * 2 ) ) {
        if( here.ter( tmp ) != ter_str_id( "t_gas_tank" ) ) {
            continue;
        }

        const int new_distance = rl_dist( center, tmp );

        if( new_distance >= distance ) {
            continue;
        }
        if( !tank_loc ) {
            // Return a potentially empty tank, but only if we don't find a closer full one.
            tank_loc.emplace( tmp );
        }
        for( auto &k : here.i_at( tmp ) ) {
            if( k->made_of( LIQUID ) ) {
                distance = new_distance;
                tank_loc.emplace( tmp );
                gas_units = k->charges;
                break;
            }
        }
    }
    return tank_loc;
}

static int getGasDiscountCardQuality( const item &it )
{
    for( const flag_id &tag : it.type->get_flags() ) {
        int discount_value;
        if( sscanf( tag->id.c_str(), "DISCOUNT_VALUE_%i", &discount_value ) == 1 ) {
            return discount_value;
        }
    }
    return 0;
}

static int findBestGasDiscount( player &p )
{
    int discount = 0;

    for( size_t i = 0; i < p.inv_size(); i++ ) {
        item &it = p.inv_find_item( i );

        if( it.has_flag( flag_GAS_DISCOUNT ) ) {

            int q = getGasDiscountCardQuality( it );
            if( q > discount ) {
                discount = q;
            }
        }
    }

    return discount;
}

static std::string str_to_illiterate_str( std::string s )
{
    if( !g->u.has_trait( trait_ILLITERATE ) ) {
        return s;
    } else {
        for( auto &i : s ) {
            i = i + rng( 0, 5 ) - rng( 0, 5 );
            if( i < ' ' ) {
                // some control character, most likely not handled correctly be the print functions
                i = ' ';
            } else if( i == '%' ) {
                // avoid characters that trigger formatting in the various print functions
                i++;
            }
        }
        return s;
    }
}

static std::string getGasDiscountName( int discount )
{
    if( discount == 3 ) {
        return str_to_illiterate_str( _( "Platinum member" ) );
    } else if( discount == 2 ) {
        return str_to_illiterate_str( _( "Gold member" ) );
    } else if( discount == 1 ) {
        return str_to_illiterate_str( _( "Silver member" ) );
    } else {
        return str_to_illiterate_str( _( "Beloved customer" ) );
    }
}

static int getGasPricePerLiter( int discount )
{
    // Those prices are in cents
    static const int prices[4] = { 1400, 1320, 1200, 1000 };
    if( discount < 0 || discount > 3 ) {
        return prices[0];
    } else {
        return prices[discount];
    }
}

std::optional<tripoint_bub_ms> iexamine::getGasPumpByNumber( const tripoint_bub_ms &p, int number )
{
    map &here = get_map();
    int k = 0;
    for( const auto &tmp : here.points_in_radius( p, 12 ) ) {
        const auto t = here.ter( tmp );
        if( ( t == ter_str_id( "t_gas_pump" ) || t == ter_str_id( "t_gas_pump_a" ) ) && number == k++ ) {
            return tmp;
        }
    }
    return std::nullopt;
}

auto iexamine::route_station_fuel( const tripoint_bub_ms &pos ) -> std::optional<bool>
{
    auto units = 0;
    const auto tank = getNearFilledGasTank( pos, units );
    if( !tank ) {
        return std::nullopt;
    }
    const auto pump = getGasPumpByNumber( pos, uistate.ags_pay_gas_selected_pump );
    return pump && toPumpFuel( *tank, *pump, units );
}

bool iexamine::toPumpFuel( const tripoint_bub_ms &src, const tripoint_bub_ms &dst, int units )
{
    map &here = get_map();
    auto items = here.i_at( src );
    for( auto item_it = items.begin(); item_it != items.end(); ++item_it ) {
        item *content = *item_it;
        if( content->made_of( LIQUID ) ) {
            if( content->charges < units ) {
                return false;
            }

            content->charges -= units;

            here.add_item_or_charges( dst, item::spawn( content->type, calendar::turn, units ) );

            if( content->charges < 1 ) {
                items.erase( item_it );
            }

            return true;
        }
    }

    return false;
}

static int fromPumpFuel( const tripoint_bub_ms &dst, const tripoint_bub_ms &src )
{
    map &here = get_map();
    auto items = here.i_at( src );
    for( auto item_it = items.begin(); item_it != items.end(); ++item_it ) {
        item *content = *item_it;
        if( content->made_of( LIQUID ) ) {
            // how much do we have in the pump?

            // add the charges to the destination
            here.add_item_or_charges( dst, item::spawn( content->type, calendar::turn, content->charges ) );

            // remove the liquid from the pump
            int amount = content->charges;
            items.erase( item_it );
            return amount;
        }
    }
    return -1;
}

static void turnOnSelectedPump( const tripoint_bub_ms &p, int number )
{
    map &here = get_map();
    int k = 0;
    for( const tripoint_bub_ms &tmp : here.points_in_radius( p, 12 ) ) {
        const auto t = here.ter( tmp );
        if( t == ter_str_id( "t_gas_pump" ) || t == ter_str_id( "t_gas_pump_a" ) ) {
            if( number == k++ ) {
                here.ter_set( tmp, ter_str_id( "t_gas_pump_a" ) );
            } else {
                here.ter_set( tmp, ter_str_id( "t_gas_pump" ) );
            }
        }
    }
}

void iexamine::pay_gas( player &p, const tripoint_bub_ms &examp )
{

    int choice = -1;
    const int buy_gas = 1;
    const int choose_pump = 2;
    const int hack = 3;
    const int refund = 4;

    if( p.has_trait( trait_ILLITERATE ) ) {
        popup( _( "You're illiterate, and can't read the screen." ) );
    }

    int pumpCount = getNearPumpCount( examp );
    if( pumpCount == 0 ) {
        popup( str_to_illiterate_str( _( "Failure!  No gas pumps found!" ) ) );
        return;
    }

    int tankGasUnits;
    const std::optional<tripoint_bub_ms> pTank_ = getNearFilledGasTank( examp, tankGasUnits );
    if( !pTank_ ) {
        popup( str_to_illiterate_str( _( "Failure!  No gas tank found!" ) ) );
        return;
    }
    const auto pTank = *pTank_;

    if( tankGasUnits == 0 ) {
        popup( str_to_illiterate_str(
                   _( "This station is out of fuel.  We apologize for the inconvenience." ) ) );
        return;
    }

    if( uistate.ags_pay_gas_selected_pump + 1 > pumpCount ) {
        uistate.ags_pay_gas_selected_pump = 0;
    }

    int discount = findBestGasDiscount( p );
    std::string discountName = getGasDiscountName( discount );

    int pricePerUnit = getGasPricePerLiter( discount );

    bool can_hack = ( !p.has_trait( trait_ILLITERATE ) &&
                      ( ( p.has_charges( itype_electrohack, 25 ) ) ||
                        ( p.has_bionic( bio_fingerhack ) && p.get_power_level() > 24_kJ ) ) );

    uilist amenu;
    amenu.selected = 1;
    amenu.text = str_to_illiterate_str( _( "Welcome to AutoGas!" ) );
    amenu.addentry( 0, false, -1, str_to_illiterate_str( _( "What would you like to do?" ) ) );

    amenu.addentry( buy_gas, true, 'b', str_to_illiterate_str( _( "Buy gas." ) ) );
    amenu.addentry( refund, true, 'r', str_to_illiterate_str( _( "Refund cash." ) ) );

    std::string gaspumpselected = str_to_illiterate_str( _( "Current gas pump: " ) ) +
                                  std::to_string( uistate.ags_pay_gas_selected_pump + 1 );
    amenu.addentry( 0, false, -1, gaspumpselected );
    amenu.addentry( choose_pump, true, 'p', str_to_illiterate_str( _( "Choose a gas pump." ) ) );

    amenu.addentry( 0, false, -1, str_to_illiterate_str( _( "Your discount: " ) ) + discountName );
    amenu.addentry( 0, false, -1, str_to_illiterate_str( _( "Your price per gasoline unit: " ) ) +
                    format_money( pricePerUnit ) );

    if( can_hack ) {
        amenu.addentry( hack, true, 'h', _( "Hack console." ) );
    }

    amenu.query();
    choice = amenu.ret;

    if( choose_pump == choice ) {
        uilist amenu;
        amenu.selected = uistate.ags_pay_gas_selected_pump;
        amenu.text = str_to_illiterate_str( _( "Please choose gas pump:" ) );

        for( int i = 0; i < pumpCount; i++ ) {
            amenu.addentry( i, true, -1,
                            str_to_illiterate_str( _( "Pump " ) ) + std::to_string( i + 1 ) );
        }
        amenu.query();
        choice = amenu.ret;

        if( choice < 0 ) {
            return;
        }

        uistate.ags_pay_gas_selected_pump = choice;

        turnOnSelectedPump( examp, uistate.ags_pay_gas_selected_pump );

        return;

    }

    if( buy_gas == choice ) {
        int money = p.charges_of( itype_cash_card );

        if( money < pricePerUnit ) {
            popup( str_to_illiterate_str(
                       _( "Not enough money, please refill your cash card." ) ) ); //or ride on a solar car, ha ha ha
            return;
        }

        int maximum_liters = std::min( money / pricePerUnit, tankGasUnits / 1000 );

        std::string popupmsg = string_format(
                                   _( "How many liters of gasoline to buy?  Max: %d L.  (0 to cancel)" ), maximum_liters );
        int liters = string_input_popup()
                     .title( popupmsg )
                     .width( 20 )
                     .text( std::to_string( maximum_liters ) )
                     .only_digits( true )
                     .query_int();
        if( liters <= 0 ) {
            return;
        }
        if( liters > maximum_liters ) {
            liters = maximum_liters;
        }

        const std::optional<tripoint_bub_ms> pGasPump = getGasPumpByNumber( examp,
                uistate.ags_pay_gas_selected_pump );
        if( !pGasPump || !toPumpFuel( pTank, *pGasPump, liters * 1000 ) ) {
            return;
        }

        sound_event se;
        se.origin = p.bub_pos();
        se.volume = 50;
        se.category = sounds::sound_t::activity;
        se.description = _( "Glug Glug Glug" );
        se.id = "tool";
        se.variant = "gaspump";
        sounds::sound( se );

        int cost = liters * pricePerUnit;
        money -= cost;
        p.use_charges( itype_cash_card, cost );

        add_msg( m_info, _( "Your cash cards now hold %s." ), format_money( money ) );
        p.moves -= to_moves<int>( 5_seconds );
        return;
    }

    if( hack == choice ) {
        try_start_hacking( p, examp );
    }

    if( refund == choice ) {
        const int pos = p.inv_position_by_type( itype_id( "cash_card" ) );

        if( pos == INT_MIN ) {
            add_msg( _( "Never mind." ) );
            return;
        }

        item *cashcard = &( p.i_at( pos ) );
        // Okay, we have a cash card. Now we need to know what's left in the pump.
        const std::optional<tripoint_bub_ms> pGasPump = getGasPumpByNumber( examp,
                uistate.ags_pay_gas_selected_pump );
        int amount = pGasPump ? fromPumpFuel( pTank, *pGasPump ) : 0;
        if( amount >= 0 ) {
            sound_event se;
            se.origin = p.bub_pos();
            se.volume = 50;
            se.category = sounds::sound_t::activity;
            se.description = _( "Glug Glug Glug" );
            se.id = "tool";
            se.variant = "gaspump";
            sounds::sound( se );
            cashcard->charges += amount * pricePerUnit / 1000.0f;
            add_msg( m_info, _( "Your cash cards now hold %s." ),
                     format_money( p.charges_of( itype_cash_card ) ) );
            p.moves -= to_moves<int>( 5_seconds );
            return;
        } else {
            popup( _( "Unable to refund, no fuel in pump." ) );
            return;
        }
    }
}

void iexamine::workbench( player &, const tripoint_bub_ms & )
{
    // Dummied out and only used for function equality check
}

void iexamine::dimensional_portal( player &p, const tripoint_bub_ms &examp )
{
    uilist menu;
    menu.text = _( "What to do with the portal:" );
    menu.desc_enabled = true;

    std::vector<item *> nukes = p.all_items_with_flag( flag_CLOSES_PORTAL );
    menu.addentry_desc( 0, !nukes.empty(), 'e', _( "Close from here" ),
                        _( "Requires a nuclear explosive" ) );
    menu.addentry_desc( 1, true, 'Q', _( "Sacrifice yourself" ),
                        _( "This will kill you, but close the portal" ) );
    menu.query();

    switch( menu.ret ) {
        case 0: {
            item *the_nuke = game_menus::inv::titled_filter_menu( []( const item & it ) {
                return it.has_flag( flag_CLOSES_PORTAL );
            }, static_cast<avatar &>( p ), _( "What to use to close the portal?" ) );
            if( !the_nuke ) {
                add_msg( m_info, _( "Never mind." ) );
                break;
            }

            add_msg( m_good, _( "You throw the armed %s into the portal!" ), the_nuke->tname() );
            the_nuke->detach();
            g->m.translate_radius( t_dimensional_portal, t_thconc_floor, 5, examp, true );
            g->win();
            break;
        }

        case 1:
            p.set_all_parts_hp_cur( 0 );
            g->m.translate_radius( t_dimensional_portal, t_thconc_floor, 5, examp, true );
            g->win();
            break;
        default:
            add_msg( m_info, _( "Never mind." ) );
    }
}

void iexamine::power_portal( player &p, const tripoint_bub_ms &examp )
{
    const tripoint_abs_ms abs_pos( bub_to_abs( examp ) );
    const auto local_dim = g->m.get_bound_dimension();

    // Look up the grid_link_tile for this portal.  Access through the correct
    // mapbuffer so this works regardless of which dimension the player is in.
    tripoint_abs_sm sm_abs;
    point_sm_ms sm_pt;
    std::tie( sm_abs, sm_pt ) = project_remain<coords::sm>( abs_pos );
    submap *sm = MAPBUFFER_REGISTRY.get( local_dim ).lookup_submap( sm_abs );
    if( sm == nullptr ) {
        add_msg( m_bad, _( "The portal is in an unloaded submap." ) );
        return;
    }
    const auto it = sm->active_furniture.find( sm_pt );
    if( it == sm->active_furniture.end() ) {
        add_msg( m_bad, _( "This portal has no active tile data." ) );
        return;
    }
    grid_link_tile *glt = dynamic_cast<grid_link_tile *>( it->second.get() );
    if( glt == nullptr ) {
        add_msg( m_bad, _( "This doesn't seem to be a functioning power portal." ) );
        return;
    }

    // Build status line for the menu.
    std::string status;
    if( !glt->linked ) {
        status = _( "Status: Unlinked" );
    } else if( glt->paused ) {
        status = string_format(
                     _( "Status: PAUSED — insufficient power\nTarget: [%s] (%d,%d,%d)" ),
                     glt->target_dim_id.is_empty() ? _( "primary" ) : glt->target_dim_id.str(),
                     glt->target_pos.raw().x, glt->target_pos.raw().y, glt->target_pos.raw().z );
    } else {
        status = string_format(
                     _( "Status: Active\nTarget: [%s] (%d,%d,%d)" ),
                     glt->target_dim_id.is_empty() ? _( "primary" ) : glt->target_dim_id.str(),
                     glt->target_pos.raw().x, glt->target_pos.raw().y, glt->target_pos.raw().z );
    }



    // Find power-portal keycards in the player's inventory.
    static const itype_id itype_portal_key( "power_portal_key" );
    item *keycard = nullptr;
    p.visit_items( [&]( item * candidate ) {
        if( keycard == nullptr && candidate->typeId() == itype_portal_key ) {
            keycard = candidate;
        }
        return VisitResponse::NEXT;
    } );
    const bool has_keycard = keycard != nullptr;
    const bool key_has_attunement = has_keycard && keycard->has_var( "portal_target_dim" );

    uilist menu;
    menu.text = status;
    menu.desc_enabled = true;
    menu.addentry_desc( 0, has_keycard, 'a',
                        _( "Attune keycard to this portal" ),
                        _( "Stores this portal's location in the keycard.  Overwrites any existing attunement." ) );
    menu.addentry_desc( 1, has_keycard && key_has_attunement && !glt->linked, 'l',
                        _( "Link portal using keycard" ),
                        _( "Establishes a power bridge to the portal stored in the keycard." ) );
    menu.addentry_desc( 2, glt->linked && glt->paused, 'r',
                        _( "Resume link" ),
                        _( "Restarts power transfer.  Both sides need enough power to pay upkeep." ) );
    menu.addentry_desc( 3, glt->linked && !glt->paused, 'p',
                        _( "Pause link" ),
                        _( "Suspends power transfer without severing the connection." ) );
    menu.addentry_desc( 4, glt->linked, 'u',
                        _( "Unlink portal" ),
                        _( "Severs the connection permanently.  Both portals revert to unlinked." ) );
    menu.query();

    distribution_grid_tracker &local_tracker = get_distribution_grid_tracker();

    switch( menu.ret ) {
        case 0: { // Attune keycard
            keycard->set_var( "portal_target_dim", local_dim.str() );
            keycard->set_var( "portal_target_pos", abs_pos );
            add_msg( m_info, _( "You attune the keycard to this power portal." ) );
            break;
        }
        case 1: { // Link using keycard
            const auto target_dim = dimension_id( keycard->get_var( "portal_target_dim",
                                                  std::string{} ) );
            const auto target_pos = keycard->get_var( "portal_target_pos", tripoint_abs_ms::zero() );
            if( target_pos == abs_pos && target_dim == local_dim ) {
                add_msg( m_bad, _( "You can't link a portal to itself." ) );
                break;
            }
            // Update local tile.
            glt->linked        = true;
            glt->paused        = false;
            glt->target_dim_id = target_dim;
            glt->target_pos    = target_pos;
            // Register the local export node (also requests load for far end).
            cross_dimension_export_node node;
            node.source_pos    = abs_pos;
            node.target_dim_id = target_dim;
            node.target_pos    = target_pos;
            local_tracker.add_export_node( std::move( node ) );
            // add_export_node() now auto-registers the reverse node on the
            // remote tracker (creating the tracker if needed).  We still need
            // to update the remote grid_link_tile so that it serialises
            // correctly and on_submap_loaded picks it up on future loads.
            {
                tripoint_abs_sm rem_sm_abs;
                point_sm_ms rem_sm_pt;
                std::tie( rem_sm_abs, rem_sm_pt ) = project_remain<coords::sm>( target_pos );
                auto &remote_mb = MAPBUFFER_REGISTRY.get( target_dim );
                submap *rem_sm = remote_mb.lookup_submap( rem_sm_abs );
                if( rem_sm != nullptr ) {
                    const auto rem_it = rem_sm->active_furniture.find( rem_sm_pt );
                    if( rem_it != rem_sm->active_furniture.end() ) {
                        grid_link_tile *rglt = dynamic_cast<grid_link_tile *>( rem_it->second.get() );
                        if( rglt != nullptr ) {
                            rglt->linked        = true;
                            rglt->paused        = false;
                            rglt->target_dim_id = local_dim;
                            rglt->target_pos    = abs_pos;
                        }
                    }
                }
            }
            add_msg( m_info, _( "Power link established." ) );
            break;
        }
        case 2: { // Resume link
            glt->paused = false;
            local_tracker.resume_export_node( abs_pos );
            distribution_grid_tracker *remote_tracker = get_distribution_grid_tracker_for( glt->target_dim_id );
            if( remote_tracker != nullptr ) {
                remote_tracker->resume_export_node( glt->target_pos );
            }
            add_msg( m_info, _( "Power link resumed." ) );
            break;
        }
        case 3: { // Pause link
            glt->paused = true;
            local_tracker.pause_export_node( abs_pos );
            distribution_grid_tracker *remote_tracker = get_distribution_grid_tracker_for( glt->target_dim_id );
            if( remote_tracker != nullptr ) {
                remote_tracker->pause_export_node( glt->target_pos );
            }
            add_msg( m_info, _( "Power link paused." ) );
            break;
        }
        case 4: { // Unlink
            const tripoint_abs_ms old_target_pos    = glt->target_pos;
            const auto old_target_dim_id = glt->target_dim_id;
            // Sever local side first.
            local_tracker.remove_export_node( abs_pos );
            glt->linked = false;
            glt->paused = false;
            glt->target_dim_id = dimension_id();
            // Always update the remote grid_link_tile (submap may be resident
            // via load handles even if the remote tracker was destroyed).
            {
                tripoint_abs_sm rem_sm_abs;
                point_sm_ms rem_sm_pt;
                std::tie( rem_sm_abs, rem_sm_pt ) = project_remain<coords::sm>( old_target_pos );
                submap *rem_sm = MAPBUFFER_REGISTRY.get( old_target_dim_id ).lookup_submap( rem_sm_abs );
                if( rem_sm != nullptr ) {
                    const auto rem_it = rem_sm->active_furniture.find( rem_sm_pt );
                    if( rem_it != rem_sm->active_furniture.end() ) {
                        grid_link_tile *rglt = dynamic_cast<grid_link_tile *>( rem_it->second.get() );
                        if( rglt != nullptr ) {
                            rglt->linked = false;
                            rglt->paused = false;
                            rglt->target_dim_id = dimension_id();
                        }
                    }
                }
            }
            // Remove remote export node if the tracker exists.
            distribution_grid_tracker *remote_tracker = get_distribution_grid_tracker_for( old_target_dim_id );
            if( remote_tracker != nullptr ) {
                remote_tracker->remove_export_node( old_target_pos );
            }
            add_msg( m_info, _( "Power link severed." ) );
            break;
        }
        default:
            break;
    }
}

void iexamine::portal( player &p, const tripoint_bub_ms &examp )
{
    const tripoint_abs_ms abs_pos( bub_to_abs( examp ) );

    portal_tile *pt = active_tiles::furn_at<portal_tile>( abs_pos );
    if( pt == nullptr ) {
        add_msg( m_info, _( "This portal doesn't appear to be active." ) );
        return;
    }

    // Dynamic generation: first use generates the destination special.
    if( !pt->linked && !pt->dynamic_special.is_null() && pt->dynamic_special.is_valid() ) {
        if( !query_yn( _( "The portal shimmers.  Step through to an unknown destination?" ) ) ) {
            return;
        }
        // Generate the dynamic special in the target dimension at a random overmap location.
        const auto &tdim = pt->target_dim_id;
        auto &omb = get_overmapbuffer( tdim );
        // Pick an origin far enough from the player so the generated area doesn't overlap.
        const tripoint_abs_omt gen_origin( rng( 50, 100 ), rng( 50, 100 ), 0 );
        if( !omb.place_special_at( { .special = pt->dynamic_special, .places = { gen_origin } } ) ) {
            add_msg( m_bad, _( "The portal flickers and finds no destination." ) );
            return;
        }
        // The portal in the generated special sets back-link to this portal's abs_pos.
        pt->target_pos = project_to<coords::ms>( gen_origin );
        pt->linked = true;
        add_msg( m_info, _( "The portal stabilizes." ) );
    }

    if( !pt->linked ) {
        add_msg( m_info, _( "This portal has no configured destination." ) );
        return;
    }

    // Bionic tap linking opportunity.
    if( pt->allow_bionic_tap && p.has_bionic( bionic_id( "bio_portal_tap" ) ) ) {
        if( !p.bio_portal_tap_linked &&
            query_yn( _( "Link your Dimensional Portal Tap bionic to this portal?" ) ) ) {
            p.bio_portal_tap_dim_id = pt->target_dim_id;
            p.bio_portal_tap_pos = pt->target_pos;
            p.bio_portal_tap_linked = true;
            add_msg( m_good, _( "Bionic linked." ) );
            return;
        }
    }

    // Vehicle portal tap linking opportunity.
    if( pt->allow_bionic_tap ) {
        static const std::string flag_portal_tap( "POWER_DRAW_LINKED_PORTAL" );
        const optional_vpart_position vp = get_map().veh_at( examp );
        if( !vp ) {
            // Also check if player is inside a nearby vehicle.
            for( const tripoint_bub_ms &adj : get_map().points_in_radius( p.bub_pos(), 1 ) ) {
                const optional_vpart_position vp2 = get_map().veh_at( adj );
                if( vp2 ) {
                    vehicle &veh = vp2->vehicle();
                    for( int i = 0; i < veh.part_count(); ++i ) {
                        vehicle_part &vpart = veh.part( i );
                        if( !vpart.portal_tap_linked &&
                            vpart.info().has_flag( flag_portal_tap ) &&
                            query_yn( _( "Link vehicle's Dimensional Portal Tap to this portal?" ) ) ) {
                            vpart.portal_tap_linked = true;
                            vpart.portal_tap_dim_id = pt->target_dim_id;
                            vpart.portal_tap_pos = pt->target_pos;
                            add_msg( m_good, _( "Vehicle part linked." ) );
                            return;
                        }
                    }
                }
            }
        }
    }

    if( pt->one_way ) {
        add_msg( m_info, _( "The portal shimmers — it appears to be one-way." ) );
    }

    if( !query_yn( _( "Step through the portal?" ) ) ) {
        return;
    }

    // Resolve destination world_type.
    auto wt_id = world_type_id( pt->target_dim_id.str() );
    if( pt->target_dim_id.is_empty() ) {
        wt_id = world_types::get_default();
    }

    const auto dest_sm = project_to<coords::sm>( pt->target_pos ) -
                         tripoint_rel_sm( g_half_mapsize, g_half_mapsize, 0 );

    if( g->travel_to_dimension( pt->target_dim_id, wt_id, std::nullopt, dest_sm ) ) {
        p.setpos( pt->target_pos );
        p.add_msg_if_player( m_good, _( "You step through the portal." ) );
    }
}

void iexamine::migo_nerve_cluster( player &p, const tripoint_bub_ms &examp )
{
    if( query_yn( _( "This looks important.  Tear open nerve cluster?" ) ) ) {
        auto &buffer = p.get_mapbuffer();
        const auto pos = p.abs_pos() + ( examp - p.bub_pos() );
        p.mod_moves( -200 );
        add_msg( _( "You grab hold of a sinewy tendril and wrench it loose!" ) );
        map_funcs::migo_nerve_cage_removal( buffer, pos, false );
        buffer.set_furn( pos, furn_id( "f_alien_scar" ) );
    }
}

void iexamine::multicooker( player &p, const tripoint_bub_ms &pos )
{
    map &here = get_map();
    const furn_id furniture = here.furn( pos );
    data_vars::data_set *vars = here.furn_vars( pos );
    // Add the JSON variables that furniture from older saves does not have.
    vars->merge( furniture->default_vars, true );
    const tripoint_abs_ms abspos( bub_to_abs( pos ) );
    auto &grid = get_distribution_grid_tracker().grid_at( abspos );
    int battery = grid.get_resource();
    enum {
        mc_start, mc_stop, mc_take, mc_upgrade
    };

    uilist menu;
    menu.text = _( "Choose option:" );

    if( vars->get( "ACTIVE", false ) ) {
        if( vars->contains( "STARTTIME" ) &&
            vars->get( "STARTTIME", 0 ) + vars->get( "COOKTIME", 0 ) > to_turn<int>( calendar::turn ) ) {
            menu.addentry( mc_stop, true, 's', _( "Stop crafting" ) );
        } else {
            menu.addentry( mc_take, true, 't', _( "Remove Product" ) );
        }
    } else {
        if( battery < vars->get( "CHARGE_START", 0 ) ) {
            p.add_msg_if_player( _( "Batteries are low." ) );
            return;
        }
        menu.addentry( mc_start, true, 's', _( "Start crafting " ) );
    }

    menu.query();
    int choice = menu.ret;

    if( choice < 0 ) {
        return;
    }

    if( mc_stop == choice ) {
        if( query_yn( _( "Really stop?" ) ) ) {
            multicooker::end_job( *vars, grid );
        }
        return;
    }

    if( mc_take == choice ) {

        detached_ptr<item> dish = item::spawn( vars->get( "RESULT" ), calendar::turn,
                                               vars->get( "BATCHCOUNT", 1 ) );

        const std::string dish_name = dish->tname( dish->charges, false );
        if( dish->made_of( LIQUID ) ) {
            if( !p.check_eligible_containers_for_crafting( *recipe_id( vars->get( "RECIPE" ) ), 1 ) ) {
                p.add_msg_if_player( m_info, _( "You don't have a suitable container to store your %s." ),
                                     dish_name );
                return;
            }
            liquid_handler::handle_all_liquid( std::move( dish ), PICKUP_RANGE );
        } else {
            p.i_add( std::move( dish ) );
        }

        multicooker::end_job( *vars, grid );
        p.add_msg_if_player( m_good, _( "You got the %s from the %s." ),
                             dish_name, furniture->name() );

        return;
    }

    if( mc_start == choice ) {
        uilist dmenu;
        dmenu.text = _( "Choose desired recipe:" );

        std::vector<const recipe *> dishes;

        inventory crafting_inv = g->u.crafting_inventory();

        for( itype item : furniture->crafting_pseudo_item_types() ) {
            crafting_inv.add_item( *item::spawn_temporary( item.get_id(), calendar::start_of_cataclysm ),
                                   false );
        }
        crafting_inv.update_quality_cache();

        int counter = 0;

        for( const auto &r : g->u.get_learned_recipes() ) {
            if( vars->get( "CATEGORYIDS", std::set<std::string>() ).contains( r->subcategory ) ||
                vars->get( "RECIPEIDS", std::set<std::string>() ).contains( r->ident().str() ) ) {
                dishes.push_back( r );
                const bool can_make = r->deduped_requirements().can_make_with_inventory(
                                          crafting_inv, r->get_component_filter() );
                const auto cost = multicooker::calculate_job_cost( *vars, *r, 1 );
                dmenu.addentry( counter++, can_make, -1, string_format( _( "%s (%1.f charges)" ), r->result_name(),
                                static_cast<double>( cost.charges ) ) );
            }
        }

        dmenu.query();

        int choice = dmenu.ret;

        if( choice < 0 ) {

            if( choice == -1024 ) {
                p.add_msg_if_player( m_warning,
                                     _( "You don't know of anything you could craft with this." ) );
            }

            return;
        } else {
            const recipe *meal = dishes[choice];

            uilist batchmenu;
            batchmenu.text = _( "Choose batch count:" );
            int counter = 0;

            for( int i = 1; i < 51; i++ ) {
                const bool can_make = meal->deduped_requirements().can_make_with_inventory(
                                          crafting_inv, meal->get_component_filter(), i );
                const auto cost = multicooker::calculate_job_cost( *vars, *meal, i );
                batchmenu.addentry( counter++, can_make, -1, string_format( _( "%s batches (%1.f charges)" ), i,
                                    static_cast<double>( cost.charges ) ) );
            }

            batchmenu.query();

            int batchcount = batchmenu.ret;

            if( batchcount < 0 ) {
                return;
            }
            batchcount++;

            const auto all_charges = multicooker::calculate_job_cost( *vars, *meal, batchcount ).charges;

            if( battery < all_charges ) {

                p.add_msg_if_player( m_warning,
                                     _( "The %s needs %d charges to create this." ),
                                     furniture->name(), all_charges );
                return;
            }

            const auto filter = is_crafting_component;
            const requirement_data *reqs =
                meal->deduped_requirements().select_alternative( p, crafting_inv, filter, batchcount );
            if( !reqs ) {
                return;
            }

            crafting::consume_requirements( p, { {}, {}, ( *reqs * batchcount ).get_components() } );

            // The energy check above ran before the components were used, so this cannot fail.
            multicooker::start_job( *vars, grid, *meal, batchcount );

            p.add_msg_if_player( m_good, _( "The %s begins to hum." ), furniture->name() );

            return;
        }
    }
}

auto iexamine::has_action( const map_data_common_t &tile, const std::string &name ) -> bool
{
    // Every action written in Lua shares one C++ function, so its own name tells them apart.
    return tile.examine == &iexamine::lua_examine ? tile.examine_action_id == name
           : tile.examine == iexamine_function_from_string( name );
}

/**
 * Given then name of one of the above functions, returns the matching function
 * pointer. If no match is found, defaults to iexamine::none but prints out a
 * debug message as a warning.
 * @param function_name The name of the function to get.
 * @return A function pointer to the specified function.
 */
iexamine_function iexamine_function_from_string( const std::string &function_name )
{
    if( function_name.rfind( "lua:", 0 ) == 0 ) {
        return &iexamine::lua_examine;
    }

    static const std::map<std::string, iexamine_function> function_map = {{
            { "none", &iexamine::none },
            { "deployed_furniture", &iexamine::deployed_furniture },
            { "gaspump", &iexamine::gaspump },
            { "vending", &iexamine::vending },
            { "toilet", &iexamine::toilet },
            { "elevator", &iexamine::elevator },
            { "rubble", &iexamine::rubble },
            { "safe", &iexamine::safe },
            { "transform", &iexamine::transform },
            { "keg", &iexamine::keg },
            { "translocator", &iexamine::translocator },
            { "water_source", &iexamine::water_source },
            { "clean_water_source", &iexamine::clean_water_source },
            { "liquid_source", &iexamine::liquid_source },
            { "fluid_grid_fixture", &iexamine::fluid_grid_fixture },
            { "lua_examine", &iexamine::lua_examine },
            { "reload_furniture", &iexamine::reload_furniture },
            { "use_furn_fake_item", &iexamine::use_furn_fake_item },
            { "pay_gas", &iexamine::pay_gas },
            { "gunsafe_el", &iexamine::gunsafe_el },
            { "locked_object", &iexamine::locked_object },
            { "locked_object_pickable", &iexamine::locked_object_pickable },
            { "autoclave_empty", &iexamine::autoclave_empty },
            { "fireplace", &iexamine::fireplace },
            { "workbench", &iexamine::workbench },
            { "dimensional_portal", &iexamine::dimensional_portal },
            { "power_portal", &iexamine::power_portal },
            { "portal", &iexamine::portal },
            { "migo_nerve_cluster", &iexamine::migo_nerve_cluster },
            { "multicooker", &iexamine::multicooker },
            { "enchanter", &iexamine::enchanter },
        }
    };

    auto iter = function_map.find( function_name );
    if( iter != function_map.end() ) {
        return iter->second;
    }
    if( cata::has_lua_examine( function_name ) ) {
        return &iexamine::lua_examine;
    }

    //No match found
    debugmsg( "Could not find an iexamine function matching '%s'!", function_name );
    return &iexamine::none;
}

