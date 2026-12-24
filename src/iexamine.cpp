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
#include "construction_partial.h"
#include "craft_command.h"
#include "item/cultivated_harvest.h"
#include "game/damage.h"
#include "data_vars.h"
#include "debug.h"
#include "utils/detached_ptr.h"
#include "dimension_info.h"
#include "distribution_grid.h"
#include "effect.h"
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
#include "int_id.h"
#include "inventory.h"
#include "item.h"
#include "item/item_stack.h"
#include "iuse.h"
#include "iuse_actor.h"
#include "math/line.h"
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

static const itype_id itype_water( "water" );
static const itype_id itype_water_clean( "water_clean" );
static const itype_id itype_electrohack( "electrohack" );
static const itype_id itype_fertilizer( "fertilizer" );

static const skill_id skill_survival( "survival" );

static const ter_str_id t_dimensional_portal( "t_dimensional_portal" );

static const trait_id trait_ILLITERATE( "ILLITERATE" );

static const bionic_id bio_fingerhack( "bio_fingerhack" );
static const bionic_id bio_lighter( "bio_lighter" );
static const bionic_id bio_lockpick( "bio_lockpick" );
static const bionic_id bio_tools( "bio_tools" );

static const std::string flag_GROWTH_HARVEST( "GROWTH_HARVEST" );

// @TODO maybe make this a property of the item (depend on volume/type)

/**
 * Nothing player can interact with here.
 */
void iexamine::none( player &/*p*/, const tripoint_bub_ms &examp )
{
    add_msg( _( "That is a %s." ), get_map().name( examp ) );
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

auto iexamine::fluid_grid_tank_capacity( const furn_t &furn ) -> std::optional<units::volume>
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

auto iexamine::confirm_fluid_grid_contamination( const tripoint_abs_omt &pos_abs_omt,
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

auto iexamine::get_keg_capacity( const tripoint_bub_ms &pos ) -> units::volume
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

/// Pours liquid into a keg on the map. What it takes comes off the liquid item.
/// Returns the liquid that is left.
auto iexamine::pour_into_keg( const tripoint_bub_ms &pos,
                              detached_ptr<item> &&liquid ) -> detached_ptr<item>
{
    const auto keg_cap = get_keg_capacity( pos );
    if( keg_cap <= 0_ml ) {
        return std::move( liquid );
    }
    map &here = get_map();
    const auto is_plumbed = fluid_grid_tank_capacity( here.furn( pos ).obj() ).has_value();
    const auto notify_contents_changed = [&]( const tripoint_bub_ms & where ) {
        if( fluid_grid_tank_capacity( here.furn( where ).obj() ) ) {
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

auto iexamine::lua_examine( player &p, const tripoint_bub_ms &examp ) -> void
{
    auto &here = get_map();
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

auto furn_t::crafting_pseudo_item_types() const -> std::vector<itype>
{
    std::vector<itype> conversion;
    conversion.reserve( crafting_pseudo_items.size() );
    for( const itype_id &itid : crafting_pseudo_items ) {
        conversion.push_back( *itid );
    }
    return conversion;
}

auto furn_t::crafting_ammo_item_types() const -> std::vector<itype>
{
    const auto pseudo_list = crafting_pseudo_item_types();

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

void iexamine::use_furn_fake_item( player &p, const tripoint_bub_ms &examp )
{
    auto &m = get_map();
    const auto abspos = bub_to_abs( examp );

    if( !m.has_furn( examp ) ) {
        debugmsg( "lost furniture at %s", examp.to_string() );
        return;
    }
    const auto &furniture = m.furn( examp ).obj();
    const auto item_type_list = furniture.crafting_pseudo_item_types();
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

    auto tool_index = 0;
    if( usable_item_types.size() > 1 ) {
        tool_index = uilist( _( "Which tool do you want to use?" ), usable_item_names );
        if( tool_index < 0 || static_cast<size_t>( tool_index ) >= usable_item_types.size() ) {
            tool_index = -1;
        }
    }
    if( tool_index < 0 ) {
        return;
    }

    const auto &cur_tool = usable_item_types.at( tool_index );
    auto &fake_item = *item::spawn_temporary( cur_tool.get_id(), calendar::turn, 0 );
    const auto ammo = fake_item.ammo_default();
    fake_item.set_flag( flag_PSEUDO );

    enum class charges_type {
        grid, ammo_from_map, none
    };

    auto charge_type = charges_type::none;
    fake_item.charges = 0;

    if( fake_item.has_flag( flag_USES_GRID_POWER ) ) {
        const auto &grid = get_distribution_grid_tracker().grid_at( abspos );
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

    const auto original_charges = fake_item.charges;
    p.invoke_item( &fake_item, examp );

    // HACK: Evil hack incoming
    activity_handlers::repair_activity_hack::patch_activity_for_furniture( *g->u.activity, examp,
            cur_tool.get_id() );

    const auto discharged_ammo = original_charges - fake_item.charges;

    if( discharged_ammo == 0 ) {
        return;
    }

    switch( charge_type ) {
        case charges_type::grid: {
            auto &grid = get_distribution_grid_tracker().grid_at( abspos );
            const auto remainder = grid.mod_resource( -discharged_ammo );
            if( remainder != 0 ) {
                debugmsg( "Fake item %s discharged more charges than have in grid at %s.",
                          cur_tool.get_id().c_str(), abspos.to_string() );
            }
            return;
        }
        case charges_type::ammo_from_map: {
            auto by_ref = discharged_ammo;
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

void iexamine::workbench( player &, const tripoint_bub_ms & )
{
    // Dummied out and only used for function equality check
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
            { "lua_examine", &iexamine::lua_examine },
            { "use_furn_fake_item", &iexamine::use_furn_fake_item },
            { "autoclave_empty", &iexamine::autoclave_empty },
            { "workbench", &iexamine::workbench },
            { "portal", &iexamine::portal },
            { "migo_nerve_cluster", &iexamine::migo_nerve_cluster },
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

