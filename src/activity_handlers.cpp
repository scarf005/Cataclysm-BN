#include "activity_handlers.h"
#include "faction.h"
#include "item/book_scanning.h"

#include <algorithm>
#include <climits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

#include "action.h"
#include "action_time_scale.h"
#include "advanced_inv.h"
#include "armor_layers.h"
#include "avatar.h"
#include "avatar_action.h"
#include "calendar.h"
#include "catalua.h"
#include "character.h"
#include "clzones.h"
#include "color.h"
#include "coordinates.h"
#include "craft_command.h"
#include "crafting.h"
#include "craft/crafting_quality.h"
#include "creature.h"
#include "debug.h"
#include "catalua/catalua_coord.h"
// TODO (https://github.com/cataclysmbn/Cataclysm-BN/issues/1612):
// Remove that include after implementing repair_activity_actor.
#include "catalua/catalua_icallback_actor.h"
#include "catalua_hooks.h"
#include "distribution_grid.h"
#include "enums.h"
#include "event/event.h"
#include "event/event_bus.h"
#include "flag.h"
#include "game.h"
#include "game_constants.h"
#include "game_inventory.h"
#include "handle_liquid.h"
#include "iexamine.h"
#include "int_id.h"
#include "inventory.h"
#include "item.h"
#include "itype.h"
#include "math/line.h"
#include "magic/magic.h"
#include "magic/spell_targeting.h"
#include "map/field_type.h"
#include "map/map.h"
#include "overmap/overmap_walk.h"
#include "map/mapdata.h"
#include "map_iterator.h"
#include "messages.h"
#include "monster.h"
#include "mtype.h"
#include "npc.h"
#include "output.h"
#include "overmap/omdata.h"
#include "overmap/overmapbuffer.h"
#include "player.h"
#include "player_activity.h"
#include "math/point.h"
#include "ranged.h"
#include "recipe.h"
#include "ret_val.h"
#include "rng.h"
#include "sounds.h"
#include "utils/string_formatter.h"
#include "utils/string_id.h"
#include "utils/string_utils.h"
#include "translations.h"
#include "type_id.h"
#include "ui.h"
#include "units.h"
#include "vehicle/veh_interact.h"
#include "vehicle/vehicle.h"
#include "vehicle/vehicle_part.h"
#include "vehicle/vpart_position.h"

static const activity_id ACT_ADV_INVENTORY( "ACT_ADV_INVENTORY" );
static const activity_id ACT_ARMOR_LAYERS( "ACT_ARMOR_LAYERS" );
static const activity_id ACT_ATM( "ACT_ATM" );
static const activity_id ACT_CONSUME_DRINK_MENU( "ACT_CONSUME_DRINK_MENU" );
static const activity_id ACT_CONSUME_FOOD_MENU( "ACT_CONSUME_FOOD_MENU" );
static const activity_id ACT_CONSUME_MEDS_MENU( "ACT_CONSUME_MEDS_MENU" );
static const activity_id ACT_CRAFT( "ACT_CRAFT" );
static constexpr auto craft_is_long_idx = 0;
static constexpr auto craft_bench_type_idx = 1;
static constexpr auto craft_tools_mult_percent_idx = 2;
static constexpr auto craft_tools_mult_next_refresh_idx = 3;
static const activity_id ACT_EAT_MENU( "ACT_EAT_MENU" );
static const activity_id ACT_FERTILIZE_PLOT( "ACT_FERTILIZE_PLOT" );
static const activity_id ACT_FETCH_REQUIRED( "ACT_FETCH_REQUIRED" );
static const activity_id ACT_FILL_LIQUID( "ACT_FILL_LIQUID" );
static const activity_id ACT_MOVE_LOOT( "ACT_MOVE_LOOT" );
static const activity_id ACT_MULTIPLE_BUTCHER( "ACT_MULTIPLE_BUTCHER" );
static const activity_id ACT_MULTIPLE_DISSECT( "ACT_MULTIPLE_DISSECT" );
static const activity_id ACT_MULTIPLE_CHOP_PLANKS( "ACT_MULTIPLE_CHOP_PLANKS" );
static const activity_id ACT_MULTIPLE_CHOP_TREES( "ACT_MULTIPLE_CHOP_TREES" );
static const activity_id ACT_MULTIPLE_CONSTRUCTION( "ACT_MULTIPLE_CONSTRUCTION" );
static const activity_id ACT_MULTIPLE_MINE( "ACT_MULTIPLE_MINE" );
static const activity_id ACT_MULTIPLE_FARM( "ACT_MULTIPLE_FARM" );
static const activity_id ACT_MULTIPLE_FISH( "ACT_MULTIPLE_FISH" );
static const activity_id ACT_REPAIR_ITEM( "ACT_REPAIR_ITEM" );
static const activity_id ACT_SPELLCASTING( "ACT_SPELLCASTING" );
static const activity_id ACT_TIDY_UP( "ACT_TIDY_UP" );
static const activity_id ACT_TRAVELLING( "ACT_TRAVELLING" );
static const activity_id ACT_VEHICLE( "ACT_VEHICLE" );
static const activity_id ACT_VEHICLE_DECONSTRUCTION( "ACT_VEHICLE_DECONSTRUCTION" );
static const activity_id ACT_VEHICLE_REPAIR( "ACT_VEHICLE_REPAIR" );
static const activity_id ACT_TRAIN_SKILL( "ACT_TRAIN_SKILL" );
static const activity_id ACT_WEAR( "ACT_WEAR" );

static const itype_id itype_battery( "battery" );

static const zone_type_id zone_type_FARM_PLOT( "FARM_PLOT" );

using namespace activity_handlers;

const std::map< activity_id, std::function<void( player_activity *, player * )> >
activity_handlers::do_turn_functions = {
    { activity_id( "ACT_SCAN_BOOK" ), scan_book_do_turn },
    { ACT_CRAFT, craft_do_turn },
    { ACT_FILL_LIQUID, fill_liquid_do_turn },
    { ACT_WEAR, wear_do_turn },
    { ACT_MULTIPLE_FISH, multiple_fish_do_turn },
    { ACT_MULTIPLE_CONSTRUCTION, multiple_construction_do_turn },
    { ACT_MULTIPLE_MINE, multiple_mine_do_turn },
    { ACT_MULTIPLE_BUTCHER, multiple_butcher_do_turn },
    { ACT_MULTIPLE_DISSECT, multiple_butcher_do_turn },
    { ACT_MULTIPLE_FARM, multiple_farm_do_turn },
    { ACT_FETCH_REQUIRED, fetch_do_turn },
    { ACT_EAT_MENU, eat_menu_do_turn },
    { ACT_VEHICLE_DECONSTRUCTION, vehicle_deconstruction_do_turn },
    { ACT_VEHICLE_REPAIR, vehicle_repair_do_turn },
    { ACT_MULTIPLE_CHOP_TREES, chop_trees_do_turn },
    { ACT_CONSUME_FOOD_MENU, consume_food_menu_do_turn },
    { ACT_CONSUME_DRINK_MENU, consume_drink_menu_do_turn },
    { ACT_CONSUME_MEDS_MENU, consume_meds_menu_do_turn },
    { ACT_MOVE_LOOT, move_loot_do_turn },
    { ACT_ADV_INVENTORY, adv_inventory_do_turn },
    { ACT_ARMOR_LAYERS, armor_layers_do_turn },
    { ACT_ATM, atm_do_turn },
    { ACT_TRAVELLING, travel_do_turn }, // unsure bout this one lol
    { ACT_TIDY_UP, tidy_up_do_turn },
    { ACT_TIDY_UP, tidy_up_do_turn },
    { ACT_MULTIPLE_CHOP_PLANKS, multiple_chop_planks_do_turn },
    { ACT_FERTILIZE_PLOT, fertilize_plot_do_turn },
};

const std::map< activity_id, std::function<void( player_activity *, player * )> >
activity_handlers::finish_functions = {
    { activity_id( "ACT_SCAN_BOOK" ), scan_book_finish },
    { ACT_VEHICLE, vehicle_finish },
    { ACT_ATM, atm_finish },
    { ACT_EAT_MENU, eat_menu_finish },
    { ACT_CONSUME_FOOD_MENU, eat_menu_finish },
    { ACT_CONSUME_DRINK_MENU, eat_menu_finish },
    { ACT_CONSUME_MEDS_MENU, eat_menu_finish },
    { ACT_SPELLCASTING, spellcasting_finish },
};

bool activity_handlers::resume_for_multi_activities( player &p )
{
    if( !p.backlog.empty() ) {
        activity_ptr &back_act = p.backlog.front();
        if( back_act->is_multi_type() ) {
            p.assign_activity( p.backlog.front()->id() );
            p.backlog.clear();
            return true;
        }
    }
    return false;
}

void activity_handlers::fill_liquid_do_turn( player_activity *act, player *p )
{
    static constexpr size_t liquid_target_amount_index = 3;
    static constexpr int liquid_transfer_all = -1;

    player_activity &act_ref = *act;
    map &here = get_map();
    try {

        const auto vehicle_at = [&here]( const tripoint_abs_ms & pos ) -> vehicle & { // *NOPAD*
            const auto vp = here.veh_at( pos );
            // Another vehicle can stand there by now. It is taken for the old one only if its first part is on this tile.
            if( !vp || vp->vehicle().abs_part_location( 0 ) != pos )
            {
                throw std::runtime_error( "Lost track of vehicle source or target for fill_liquid activity" );
            }
            return vp->vehicle();
        };

        // 1. Prepare source lambda
        liquid_source_type source_type = static_cast<liquid_source_type>( act_ref.values.at( 0 ) );
        auto transfer = [source_type, &here, &vehicle_at,
                     &act_ref]( const std::function < detached_ptr<item>( detached_ptr<item> &&it ) > & cb ) {
            auto pos = act_ref.coords.at( 0 );
            static const units::volume volume_per_second = units::from_liter( 4.0F / 6.0F );
            const auto amount_index = act_ref.values.size() > liquid_target_amount_index ?
                                      liquid_target_amount_index : act_ref.values.size();
            const auto remaining_limit = amount_index < act_ref.values.size() ?
                                         act_ref.values[ amount_index ] : liquid_transfer_all;
            int transferred = 0;
            bool finished = true;
            switch( source_type ) {
                case LST_INFINITE_MAP:
                    if( remaining_limit == 0 ) {
                        return true;
                    } else {
                        detached_ptr<item> source = here.water_from( abs_to_bub( pos ) );
                        const auto charges_per_turn = std::max( 1, source->charges_per_volume( volume_per_second ) );
                        const auto charges = remaining_limit > 0 ? std::min( charges_per_turn, remaining_limit ) :
                                             charges_per_turn;
                        source->charges = charges;
                        source = cb( std::move( source ) );
                        transferred = charges - ( source ? source->charges : 0 );
                        finished = transferred == 0;
                    }
                    break;
                case LST_VEHICLE:
                    if( remaining_limit == 0 ) {
                        return true;
                    } else {
                        auto &veh = vehicle_at( pos );
                        const auto tank = act_ref.values.at( 1 );
                        if( tank >= veh.part_count() || !veh.part( tank ).is_tank() ) {
                            throw std::runtime_error( "Lost track of vehicle source for fill_liquid activity" );
                        }
                        auto &base = veh.part( tank ).get_base();
                        if( base.contents.empty() ) {
                            return true;
                        }
                        item &source_it = base.contents.back();
                        const auto charges_per_turn = std::max( 1, source_it.charges_per_volume( volume_per_second ) );
                        const auto charges = remaining_limit > 0 ? std::min( charges_per_turn, remaining_limit ) :
                                             charges_per_turn;
                        const auto original = source_it.charges;
                        source_it.attempt_split( charges, cb );
                        transferred = original - source_it.charges;
                        finished = source_it.charges == 0 || transferred == 0;
                    }
                    break;
            }
            if( amount_index < act_ref.values.size() && act_ref.values[ amount_index ] > 0 ) {
                act_ref.values[ amount_index ] = std::max( 0, act_ref.values[ amount_index ] - transferred );
                finished = finished || act_ref.values[ amount_index ] == 0;
            }
            return finished;
        };
        auto finished = true;
        // 2. Transfer charges.
        switch( static_cast<liquid_target_type>( act_ref.values.at( 2 ) ) ) {
            case LTT_VEHICLE:
                finished = transfer( [&p, &veh = vehicle_at( act_ref.coords.at( 1 ) )]( detached_ptr<item> &&it ) {
                    return p->pour_into( veh, std::move( it ) );
                } );
                break;
            case LTT_MAP: {
                const auto bub_loc = abs_to_bub( act_ref.coords.at( 1 ) );
                if( iexamine::has_keg( bub_loc ) ) {
                    finished = transfer( [&bub_loc]( detached_ptr<item> &&it ) {
                        return iexamine::pour_into_keg( bub_loc, std::move( it ) );
                    } );
                } else {
                    finished = transfer( [&p, &bub_loc, &here]( detached_ptr<item> &&it ) {
                        p->add_msg_if_player( _( "You pour %1$s onto the ground." ), it->tname() );
                        here.add_item_or_charges( bub_loc, std::move( it ) );
                        return detached_ptr<item>();
                    } );
                }
            }
            break;
            case LTT_MONSTER:
                //Do nothing here
                break;
            case LTT_CONTAINER:
                auto &container = act_ref.targets.at( 0 );
                if( !container ) {
                    throw std::runtime_error( "could not find target container for liquid transfer" );
                }

                finished = transfer( [&p, &container]( detached_ptr<item> &&it ) {
                    return p->pour_into( *container,  std::move( it ) );
                } );

                break;
        }
        if( finished ) {
            act_ref.set_to_null();
        }

    } catch( const std::runtime_error &err ) {
        debugmsg( "error in activity data: \"%s\"", err.what() );
        act_ref.set_to_null();
        return;
    }
}

void activity_handlers::vehicle_finish( player_activity *act, player *p )
{
    map &here = get_map();
    //Grab this now, in case the vehicle gets shifted
    const bool legacy = act->values.size() == 8;
    tripoint_abs_ms pos;
    if( legacy ) {
        pos = tripoint_abs_ms( act->values[0], act->values[1], p->bub_pos().z() );
    } else {
        pos = tripoint_abs_ms( act->values[0], act->values[1], act->values[2] );
    }
    const optional_vpart_position vp = here.veh_at( pos );
    veh_interact::complete_vehicle( *p );
    // complete_vehicle set activity type to NULL if the vehicle
    // was completely dismantled, otherwise the vehicle still exist and
    // is to be examined again.
    if( act->is_null() ) {
        if( npc *npc_ = dynamic_cast<npc *>( p ) ) {
            npc_->revert_after_activity();
            npc_->set_moves( 0 );
        }
        return;
    }
    act->set_to_null();
    if( !p->is_npc() ) {
        if( act->values.size() < 7 ) {
            debugmsg( "process_activity invalid ACT_VEHICLE values:%d",
                      act->values.size() );
        } else {
            if( vp ) {
                here.invalidate_map_cache( g->get_levz() );
                tripoint_mnt_veh cursor_pos;
                if( legacy ) {
                    cursor_pos = tripoint_mnt_veh( act->values[ 2 ], act->values[ 3 ], 0 );
                } else {
                    cursor_pos = tripoint_mnt_veh( act->values[ 3 ], act->values[ 4 ], act->values[ 5 ] );
                }
                if( !resume_for_multi_activities( *p ) ) {
                    g->exam_vehicle( vp->vehicle(), cursor_pos );
                }
                return;
            } else {
                debugmsg( "process_activity ACT_VEHICLE: vehicle not found" );
            }
        }
    }
}

// TODO (https://github.com/cataclysmbn/Cataclysm-BN/issues/1612):
// Remove that repair code after repair_activity_actor.

namespace activity_handlers
{
namespace repair_activity_hack
{

// Total idea is that:
// 1. Modify activity to make sure that repair action wouldn't search item in inventory.
// 2. Put coords of interesting vehicle part or furniture.
// 3. Before applying each stage of repair, search for possible fake item.
//
// This relies on fact that repairing with real tools
// never use `player_activity::coords`
// and use `player::activity::values` with only one item.

namespace
{
enum class hack_type_t : int {
    vehicle = 0,
    furniture = 1
};

std::optional<hack_type_t> get_hack_type( const player_activity &activity )
{
    // Uses real tool
    if( activity.values.size() < 2 ) {
        return std::nullopt;
    }
    assert( !activity.coords.empty() );
    // Old save data, probably
    if( activity.values.size() == 2 ) {
        return hack_type_t::vehicle;
    }
    return static_cast<hack_type_t>( activity.values[2] );
}

tripoint_bub_ms get_position( const player_activity &activity )
{
    return abs_to_bub( activity.coords.at( 0 ) );
}

item *get_fake_tool( hack_type_t hack_type, const player_activity &activity )
{
    const tripoint_bub_ms position = get_position( activity );
    const map &m = get_map();
    //TODO!: chhhecks of big
    item *fake_item = &null_item_reference();

    switch( hack_type ) {
        case hack_type_t::vehicle: {
            const optional_vpart_position pos = m.veh_at( position );
            if( !pos ) {
                debugmsg( "Failed to find vehicle while using it for repair at %s", position.to_string() );
                return fake_item;
            }
            const vehicle &veh = pos->vehicle();

            fake_item = item::spawn_temporary( activity.str_values[1], calendar::turn, 0 );
            fake_item->charges = veh.fuel_left( itype_battery );

            break;
        }
        case hack_type_t::furniture: {
            if( !m.has_furn( position ) ) {
                debugmsg( "Failed to find furniture while using it for repair at %s", position.to_string() );
                // Return nullitem in that case
                return fake_item;
            }
            const furn_t &furniture = m.furn( position ).obj();
            const std::vector<itype> item_type_list = furniture.crafting_pseudo_item_types();

            if( item_type_list.empty() ) {
                return fake_item;
            }

            for( const itype &item_type : item_type_list ) {
                if( item_type.get_id() == static_cast<itype_id>( activity.str_values[1] ) ) {
                    const auto abspos = activity.coords.at( 0 );
                    const distribution_grid &grid = get_distribution_grid_tracker().grid_at( abspos );
                    fake_item = item::spawn_temporary( item_type.get_id(), calendar::turn, 0 );
                    fake_item->charges = grid.get_resource( true );
                    break;
                }
            }
            break;
        }
    }

    fake_item->set_flag( flag_PSEUDO );
    return fake_item;
}

void discharge_real_power_source(
    hack_type_t hack_type,
    const tripoint_bub_ms &position,
    item &tool,
    const int original_charges
)
{
    const int used_charges = original_charges - tool.charges;

    if( used_charges <= 0 ) {
        return;
    }

    const map &m = get_map();

    int unfulfilled_demand = 0;
    switch( hack_type ) {
        case hack_type_t::vehicle: {
            optional_vpart_position pos = m.veh_at( position );
            if( !pos ) {
                return;
            }
            vehicle &veh = pos->vehicle();
            unfulfilled_demand = veh.discharge_battery( used_charges );
            break;
        }
        case hack_type_t::furniture: {
            const auto abspos = bub_to_abs( position );
            distribution_grid &grid = get_distribution_grid_tracker().grid_at( abspos );
            unfulfilled_demand = grid.mod_resource( -used_charges );
            break;
        }
    }
    if( unfulfilled_demand != 0 ) {
        debugmsg(
            "Fake tool discharged grid/veh more than grid/veh had!  Unfulfilled demand %d kJ",
            unfulfilled_demand
        );
    }
}

} // namespace

auto get_power_tool( const player_activity &activity ) -> item * // *NOPAD*
{
    if( const auto type = get_hack_type( activity ) ) {
        return get_fake_tool( *type, activity );
    }
    const auto &tools = activity.get_tools();
    return tools.empty() || !tools.front() ? nullptr : &*tools.front();
}

auto drain_power_source( const player_activity &activity, item &tool,
                         const int original_charges ) -> void
{
    if( const auto type = get_hack_type( activity ) ) {
        discharge_real_power_source( *type, get_position( activity ), tool, original_charges );
    }
}

void patch_activity_for_vehicle(
    player_activity &activity,
    const tripoint_bub_ms &veh_part_position,
    const vehicle &veh,
    int interact_part_idx,
    const itype_id &it )
{
    // Player may start another activity on welder/soldering iron
    // Check it here instead of vehicle interaction code
    // because we want to encapsulate hack here.
    if( activity.id() != ACT_REPAIR_ITEM ) {
        return;
    }

    const int crafter_index = veh.part_with_feature( interact_part_idx, "CRAFTER", true );
    // This tells activity, that real item doesn't exists in inventory.
    activity.index = INT_MIN;
    // Data for lookup vehicle part
    activity.coords = { bub_to_abs( veh_part_position ) };
    activity.values = {
        // Because we called only on start of repair
        0,
        crafter_index,
        static_cast<int>( hack_type_t::vehicle )
    };
    activity.str_values.emplace_back( static_cast<std::string>( it ) );
}

void patch_activity_for_furniture( player_activity &activity,
                                   const tripoint_bub_ms &furniture_position,
                                   const itype_id &itt )
{
    // Player may start another activity on welder/soldering iron
    // Check it here instead of furniture interaction code
    // because we want to encapsulate hack here.
    if( activity.id() != ACT_REPAIR_ITEM && activity.id() != ACT_TRAIN_SKILL ) {
        return;
    }

    // This tells activity, that real item doesn't exists in inventory.
    activity.index = INT_MIN;
    // Data for lookup furniture
    activity.coords = { bub_to_abs( furniture_position ) };
    activity.values = {
        // Because we called only on start of repair
        0,
        0, // Useless for us, set only to be compatible with vehicle
        static_cast<int>( hack_type_t::furniture )
    };
    activity.str_values.emplace_back( static_cast<std::string>( itt ) );
}

} // namespace repair_activity_hack
} // namespace activity_handlers

void activity_handlers::wear_do_turn( player_activity *act, player *p )
{
    activity_on_turn_wear( *act, *p );
}

// This activity opens the menu (it's not meant to queue consumption of items)
void activity_handlers::eat_menu_do_turn( player_activity *, player * )
{
    avatar_action::eat( g->u );
}

void activity_handlers::consume_food_menu_do_turn( player_activity *, player * )
{
    avatar_action::eat( g->u, game_menus::inv::consume_food( g->u ) );
}

void activity_handlers::consume_drink_menu_do_turn( player_activity *, player * )
{
    avatar_action::eat( g->u, game_menus::inv::consume_drink( g->u ) );
}

void activity_handlers::consume_meds_menu_do_turn( player_activity *, player * )
{
    avatar_action::eat( g->u, game_menus::inv::consume_meds( g->u ) );
}

void activity_handlers::move_loot_do_turn( player_activity *act, player *p )
{
    activity_on_turn_move_loot( *act, *p );
}

void activity_handlers::adv_inventory_do_turn( player_activity *, player *p )
{
    p->cancel_activity();
    create_advanced_inv();
}

void activity_handlers::travel_do_turn( player_activity *act, player *p )
{
    if( !p->omt_path.empty() ) {
        tripoint_abs_ms waypoint;
        if( const auto step = overmap_walk::advance_travel( {
                .position = p->abs_pos(),
                .route = p->omt_path,
                .interrupted = false,
                .leg_done = true,
            } ) ) {
            if( step->arrived || !step->target ) {
                p->add_msg_if_player( m_info, _( "You have reached your destination." ) );
                act->set_to_null();
                return;
            }
            waypoint = *step->target;
        } else {
            p->omt_path.pop_back();
            if( p->omt_path.empty() ) {
                p->add_msg_if_player( m_info, _( "You have reached your destination." ) );
                act->set_to_null();
                return;
            }
            const tripoint_abs_omt next_omt = p->omt_path.back();
            if( p->omt_path.size() == 1 ) {
                // if next omt is the final one, target its midpoint
                waypoint = midpoint( project_bounds<coords::ms>( next_omt ) );
            } else {
                // otherwise target the middle of the edge nearest to our current location
                const auto cur_omt_mid = midpoint( project_bounds<coords::ms>( p->abs_omt_pos() ) );
                waypoint = clamp( cur_omt_mid, project_bounds<coords::ms>( next_omt ) );
            }
        }
        map &here = get_map();
        // TODO: fix point types
        auto centre_sub = abs_to_bub( waypoint );
        if( !here.passable( centre_sub ) ) {
            tripoint_range<tripoint_bub_ms> candidates = here.points_in_radius( centre_sub, 2 );
            for( const auto &elem : candidates ) {
                if( here.passable( elem ) ) {
                    centre_sub = elem;
                    break;
                }
            }
        }
        const auto route_to = here.route( p->bub_pos(), centre_sub,
                                          p->get_legacy_pathfinding_settings(),
                                          p->get_legacy_path_avoid() );
        if( !route_to.empty() ) {
            const activity_id act_travel = ACT_TRAVELLING;
            p->set_destination( route_to, std::make_unique<player_activity>( act_travel ) );
        } else {
            p->add_msg_if_player( _( "You cannot reach that destination" ) );
        }
    } else {
        p->add_msg_if_player( m_info, _( "You have reached your destination." ) );
    }
    act->set_to_null();
}

void activity_handlers::armor_layers_do_turn( player_activity *, player *p )
{
    p->cancel_activity();
    show_armor_layers_ui( *p );
}

void activity_handlers::atm_do_turn( player_activity *, player *p )
{
    cata::run_lua_examine( "atm", *p, p->bub_pos() );
}

void activity_handlers::tidy_up_do_turn( player_activity *act, player *p )
{
    generic_multi_activity_handler( *act, *p );
}

void activity_handlers::multiple_fish_do_turn( player_activity *act, player *p )
{
    generic_multi_activity_handler( *act, *p );
}

void activity_handlers::multiple_construction_do_turn( player_activity *act, player *p )
{
    generic_multi_activity_handler( *act, *p );
}

void activity_handlers::multiple_mine_do_turn( player_activity *act, player *p )
{
    generic_multi_activity_handler( *act, *p );
}

void activity_handlers::multiple_chop_planks_do_turn( player_activity *act, player *p )
{
    generic_multi_activity_handler( *act, *p );
}

void activity_handlers::multiple_butcher_do_turn( player_activity *act, player *p )
{
    generic_multi_activity_handler( *act, *p );
}

void activity_handlers::vehicle_deconstruction_do_turn( player_activity *act, player *p )
{
    generic_multi_activity_handler( *act, *p );
}

void activity_handlers::vehicle_repair_do_turn( player_activity *act, player *p )
{
    generic_multi_activity_handler( *act, *p );
}

void activity_handlers::chop_trees_do_turn( player_activity *act, player *p )
{
    generic_multi_activity_handler( *act, *p );
}

void activity_handlers::multiple_farm_do_turn( player_activity *act, player *p )
{
    generic_multi_activity_handler( *act, *p );
}

void activity_handlers::fetch_do_turn( player_activity *act, player *p )
{
    generic_multi_activity_handler( *act, *p );
}

void activity_handlers::craft_do_turn( player_activity *act, player *p )
{
    item *craft = &*act->targets.front();

    // item_location::get_item() will return nullptr if the item is lost
    if( !craft ) {
        p->add_msg_player_or_npc(
            _( "You no longer have the in progress craft in your possession.  "
               "You stop crafting.  "
               "Reactivate the in progress craft to continue crafting." ),
            _( "<npcname> no longer has the in progress craft in their possession.  "
               "<npcname> stops crafting." ) );
        p->cancel_activity();
        return;
    }

    if( !craft->is_craft() ) {
        debugmsg( "ACT_CRAFT target '%s' is not a craft.  Aborting ACT_CRAFT.", craft->tname() );
        p->cancel_activity();
        return;
    }

    const recipe &rec = craft->get_making();
    const auto bench_pos = act->coords.front();
    // Ugly
    bench_type bench_t = bench_type( act->values[craft_bench_type_idx] );

    while( act->values.size() <= craft_tools_mult_next_refresh_idx ) {
        act->values.push_back( 0 );
    }

    const auto now_turn = to_turn<int>( calendar::turn );
    if( now_turn >= act->values[craft_tools_mult_next_refresh_idx] ) {
        const auto tools_mult = crafting_tools_speed_multiplier( *p, rec );
        act->values[craft_tools_mult_percent_idx] = std::round( tools_mult * 100.0f );
        act->values[craft_tools_mult_next_refresh_idx] = INT_MAX;
    }

    const auto tools_mult_cached = static_cast<float>( act->values[craft_tools_mult_percent_idx] ) /
                                   100.0f;
    const float crafting_speed = crafting_speed_multiplier( *p, *craft, bench_location{ bench_t, act->coords.front() },
                                 tools_mult_cached );
    const int assistants = p->available_assistant_count( craft->get_making() );
    const bool is_long = act->values[craft_is_long_idx];

    if( crafting_speed <= 0.0f ) {
        p->add_msg_player_or_npc( m_bad,
                                  _( "You cannot continue crafting." ),
                                  _( "<npcname> cannot continue crafting." ) );
        p->cancel_activity();
        return;
    }

    // item_counter represents the percent progress relative to the base batch time
    // stored precise to 5 decimal places ( e.g. 67.32 percent would be stored as 6'732'000 )
    const int old_counter = craft->get_counter();

    // Base moves for batch size with no speed modifier or assistants
    // Must ensure >= 1 so we don't divide by 0;
    const double base_total_moves = std::max( 1, rec.batch_time( craft->charges, 1.0f, 0 ) );
    // Current expected total moves, includes crafting speed modifiers and assistants
    const double cur_total_moves = std::max( 1, rec.batch_time( craft->charges, crafting_speed,
                                   assistants ) );
    // Delta progress in moves adjusted for current crafting speed
    const double delta_progress = action_time_scale::activity_progress_from_actor_moves( *p ) *
                                  base_total_moves / cur_total_moves;
    // Current progress in moves
    const double current_progress = old_counter * base_total_moves / 10'000'000.0 + delta_progress;
    // Current progress as a percent of base_total_moves to 2 decimal places
    const auto new_counter_f = current_progress / base_total_moves * 10'000'000.0;
    // This is to ensure we don't over count skill steps
    const auto new_counter = static_cast<int>( std::min( std::round( new_counter_f ), 10'000'000.0 ) );
    auto five_percent_steps = new_counter / 500'000 - old_counter / 500'000;
    craft->set_counter( new_counter );

    p->set_moves( 0 );

    if( five_percent_steps > 0 ) {
        p->craft_skill_gain( *craft, five_percent_steps );
    }

    // if item_counter has reached 100% or more
    if( craft->get_counter() >= 10'000'000 ) {
        //TODO!: CHEEKY check
        item *craft_copy = craft;
        p->cancel_activity();
        complete_craft( *p, *craft_copy );
        act->targets.front()->detach();
        if( is_long ) {
            if( p->making_would_work( p->lastrecipe, craft_copy->charges ) ) {
                p->last_craft->execute( abs_to_bub( bench_pos ) );
            }
        }
    } else if( craft->get_counter() >= craft->get_next_failure_point() ) {
        bool destroy = craft->handle_craft_failure( *p );
        // If the craft needs to be destroyed, do it and stop crafting.
        if( destroy ) {
            p->add_msg_player_or_npc( _( "There is nothing left of the %s to craft from." ),
                                      _( "There is nothing left of the %s <npcname> was crafting." ), craft->tname() );
            act->targets.front()->detach();
            p->cancel_activity();
        }
    }
}

void activity_handlers::atm_finish( player_activity *act, player * )
{
    // ATM sets index to 0 to indicate it's finished.
    if( !act->index ) {
        act->set_to_null();
    }
}

void activity_handlers::eat_menu_finish( player_activity *, player * )
{
    // Only exists to keep the eat activity alive between turns
    return;
}

std::vector<tripoint_bub_ms> get_sorted_tiles_by_distance( const tripoint_bub_ms &coord,
        const std::unordered_set<tripoint_bub_ms> &tiles )
{
    const auto cmp = [coord]( tripoint_bub_ms a, tripoint_bub_ms b ) {
        const int da = rl_dist( coord, a );
        const int db = rl_dist( coord, b );

        return da < db;
    };

    std::vector<tripoint_bub_ms> sorted( tiles.begin(), tiles.end() );
    std::ranges::sort( sorted, cmp );

    return sorted;
}

std::vector<tripoint_abs_ms> get_sorted_tiles_by_distance( const tripoint_abs_ms &coord,
        const std::unordered_set<tripoint_abs_ms> &tiles )
{
    const auto cmp = [coord]( tripoint_abs_ms a, tripoint_abs_ms b ) {
        const int da = rl_dist( coord, a );
        const int db = rl_dist( coord, b );

        return da < db;
    };

    std::vector<tripoint_abs_ms> sorted( tiles.begin(), tiles.end() );
    std::ranges::sort( sorted, cmp );

    return sorted;
}

template<typename fn>
static void cleanup_tiles( std::unordered_set<tripoint_abs_ms> &tiles, fn &cleanup )
{
    auto it = tiles.begin();
    while( it != tiles.end() ) {
        auto current = it++;

        if( cleanup( abs_to_bub( *current ) ) ) {
            tiles.erase( current );
        }
    }
}

static void perform_zone_activity_turn( player *p,
                                        const zone_type_id &ztype,
                                        const std::function<bool( const tripoint_bub_ms & )> &tile_filter,
                                        const std::function<void ( player &p, const tripoint_bub_ms & )> &tile_action,
                                        const std::string &finished_msg )
{
    const zone_manager &mgr = zone_manager::get_manager();
    map &here = get_map();
    const auto abspos = p->abs_pos();
    std::unordered_set<tripoint_abs_ms> unsorted_tiles = mgr.get_near( ztype, abspos );

    cleanup_tiles( unsorted_tiles, tile_filter );

    // sort remaining tiles by distance
    const std::vector<tripoint_abs_ms> &tiles = get_sorted_tiles_by_distance( abspos, unsorted_tiles );

    for( const auto &tile : tiles ) {
        const auto tile_loc = abs_to_bub( tile );

        auto route = here.route( p->bub_pos(), tile_loc,
                                 p->get_legacy_pathfinding_settings(),
                                 p->get_legacy_path_avoid() );
        if( route.size() > 1 ) {
            route.pop_back();

            p->set_destination( route, p->remove_activity() );
            p->activity = std::make_unique<player_activity>( );
            return;
        } else {
            // we are at destination already
            /* Perform action */
            tile_action( *p, tile_loc );
            if( p->moves <= 0 ) {
                return;
            }
        }
    }
    add_msg( m_info, finished_msg );
    p->activity->set_to_null();
}

void activity_handlers::fertilize_plot_do_turn( player_activity *act, player *p )
{
    itype_id fertilizer;
    auto check_fertilizer = [&]( bool ask_user = true ) -> void {
        if( act->str_values.empty() )
        {
            act->str_values.emplace_back( "" );
        }
        fertilizer = itype_id( act->str_values[0] );

        /* If unspecified, or if we're out of what we used before, ask */
        if( ask_user && ( fertilizer.is_empty() || !p->has_charges( fertilizer, 1 ) ) )
        {
            fertilizer = iexamine::choose_fertilizer( *p, "plant",
                    false /* Don't confirm action with player */ );
            act->str_values[0] = fertilizer.str();
        }
    };

    auto have_fertilizer = [&]() {
        return !fertilizer.is_empty() && p->has_charges( fertilizer, 1 );
    };

    const auto reject_tile = [&]( const tripoint_bub_ms & tile ) {
        check_fertilizer();
        ret_val<bool> can_fert = iexamine::can_fertilize( *p, tile, fertilizer );
        return !can_fert.success();
    };

    const auto fertilize = [&]( player & p, const tripoint_bub_ms & tile ) {
        check_fertilizer();
        if( have_fertilizer() ) {
            iexamine::fertilize_plant( p, tile, fertilizer );
            if( !have_fertilizer() ) {
                add_msg( m_info, _( "You have run out of %s." ), item::nname( fertilizer ) );
            }
        }
    };

    check_fertilizer();
    if( !have_fertilizer() ) {
        act->set_to_null();
        return;
    }

    perform_zone_activity_turn( p,
                                zone_type_FARM_PLOT,
                                reject_tile,
                                fertilize,
                                _( "You fertilized every plot you could." ) );
}

static void blood_magic( player *p, int cost )
{
    std::vector<uilist_entry> uile;
    std::vector<bodypart_id> parts;
    int i = 0;
    for( const bodypart_id &bp : p->get_all_body_parts( true ) ) {
        const int hp_cur = p->get_part_hp_cur( bp );
        uilist_entry entry( i, hp_cur > cost, i + 49, body_part_hp_bar_ui_text( bp ) );

        const std::pair<std::string, nc_color> &hp = get_hp_bar( hp_cur, p->get_part_hp_max( bp ) );
        entry.ctxt = colorize( hp.first, hp.second );
        uile.emplace_back( entry );
        parts.push_back( bp );
        i++;
    }
    int action = -1;
    while( action < 0 ) {
        action = uilist( _( "Choose part\nto draw blood from." ), uile );
    }
    p->mod_part_hp_cur( parts[action], - cost );
    p->mod_pain( std::max( 1, cost / 3 ) );
}

void activity_handlers::spellcasting_finish( player_activity *act, player *p )
{
    act->set_to_null();
    const int level_override = act->get_value( 0 );
    spell_id sp( act->name );

    // if level is -1 then we know it's a player spell, otherwise we build it from the ground up
    spell temp_spell( sp );
    spell &spell_being_cast = ( level_override == -1 ) ? p->magic->get_spell( sp ) : temp_spell;

    // if level != 1 then we need to set the spell's level
    if( level_override != -1 ) {
        while( spell_being_cast.get_level() < level_override && !spell_being_cast.is_max_level() ) {
            spell_being_cast.gain_level();
        }
    }

    const bool no_fail = act->get_value( 1 ) == 1;
    const bool no_mana = act->get_value( 2 ) == 0;

    // choose target for spell (if the spell has a range > 0)

    auto target = p->bub_pos();
    bool target_is_valid = false;
    if( spell_being_cast.range() > 0 && !spell_being_cast.is_valid_target( target_none ) &&
        !spell_being_cast.has_flag( RANDOM_TARGET ) ) {
        g->refresh_player_visibility_cache_if_needed( true );
        do {
            avatar &you = *p->as_avatar();
            std::vector<tripoint_bub_ms> trajectory = target_handler::mode_spell( you, spell_being_cast,
                    no_fail,
                    no_mana );
            g->refresh_player_visibility_cache_if_needed( true );

            if( !trajectory.empty() ) {
                target = trajectory.back();
                target_is_valid = spell_target_can_be_resolved( spell_being_cast, *p, target );
            } else {
                target_is_valid = false;
            }
            if( !target_is_valid ) {
                if( query_yn( _( "Stop casting spell?  Time spent will be lost." ) ) ) {
                    return;
                }
            }
        } while( !target_is_valid );
    } else if( spell_being_cast.has_flag( RANDOM_TARGET ) ) {
        const std::optional<tripoint_bub_ms> target_ = spell_being_cast.random_valid_target( *p,
                p->bub_pos() );
        if( !target_ ) {
            p->add_msg_if_player( game_message_params{ m_bad, gmf_bypass_cooldown },
                                  _( "Your spell can't find a suitable target." ) );
            return;
        }
        target = *target_;
    }

    // no turning back now. it's all said and done.
    bool success = no_fail || rng_float( 0.0f, 1.0f ) >= spell_being_cast.spell_fail( *p );
    int exp_gained = spell_being_cast.casting_exp( *p );
    if( !success ) {
        p->add_msg_if_player( game_message_params{ m_bad, gmf_bypass_cooldown },
                              _( "You lose your concentration!" ) );
        if( !spell_being_cast.is_max_level() && level_override == -1 ) {
            // still get some experience for trying
            spell_being_cast.gain_exp( exp_gained / 5 );
            p->add_msg_if_player( m_good, _( "You gain %i experience.  New total %i." ), exp_gained / 5,
                                  spell_being_cast.xp() );
        }
        return;
    }

    if( spell_being_cast.has_flag( spell_flag::VERBAL ) ) {
        sound_event se;
        se.origin = p->bub_pos();
        se.volume = p->get_shout_volume() - 15;
        se.category = sounds::sound_t::speech;
        se.description = _( "cast a spell" );
        se.from_player = p->is_avatar();
        se.from_npc = !se.from_player;
        se.faction = p->get_faction()->id;
        se.monfaction = p->get_faction()->mon_faction;
        sounds::sound( se );
    }

    p->add_msg_if_player( spell_being_cast.message(), spell_being_cast.name() );

    spell_being_cast.cast_all_effects( *p, target );

    if( !no_mana ) {
        // pay the cost
        int cost = spell_being_cast.energy_cost( *p );
        switch( spell_being_cast.energy_source() ) {
            case mana_energy:
                p->magic->mod_mana( *p, -cost );
                break;
            case stamina_energy:
                p->mod_stamina( -cost, spell_being_cast.has_flag( spell_flag::PHYSICAL ) );
                break;
            case bionic_energy:
                p->mod_power_level( -units::from_kilojoule( cost ) );
                break;
            case hp_energy:
                blood_magic( p, cost );
                break;
            case fatigue_energy:
                p->mod_fatigue( cost );
                break;
            case none_energy:
            default:
                break;
        }
        spell_being_cast.use_components( *p );
    }
    if( level_override == -1 ) {
        if( !spell_being_cast.is_max_level() ) {
            // reap the reward
            int old_level = spell_being_cast.get_level();
            if( old_level == 0 ) {
                spell_being_cast.gain_level();
                p->add_msg_if_player( m_good,
                                      _( "Something about how this spell works just clicked!  You gained a level!" ) );
            } else {
                spell_being_cast.gain_exp( exp_gained );
                p->add_msg_if_player( m_good, _( "You gain %i experience.  New total %i." ), exp_gained,
                                      spell_being_cast.xp() );
            }
            if( spell_being_cast.get_level() != old_level ) {
                g->events().send<event_type::player_levels_spell>( spell_being_cast.id(),
                        spell_being_cast.get_level() );
            }
        }
    }
    if( !act->targets.empty() && act->targets.front() ) {
        item &it = *act->targets.front();
        if( !it.has_flag( flag_USE_PLAYER_ENERGY ) ) {
            p->consume_charges( it, it.type->charges_to_use() );
        }
    }
    const auto hook_results = cata::run_hooks(
                                  "on_spell_cast",
    [ & ]( sol::table & params ) {
        params["char"] = p;
        params["spell"] = spell_being_cast;
        params["target_pos"] = cata::detail::lua_coords::to_lua( target );
    } );
    if( spell_being_cast.type->lua_callbacks ) {
        spell_being_cast.type->lua_callbacks->call_on_cast( *p->as_character(), spell_being_cast, target );
    }
}

//This is just used for robofac_intercom_mission_2
