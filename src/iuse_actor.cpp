#include "iuse_actor.h"

#include "calendar.h"
#include "character.h"
#include "character_functions.h"
#include "debug.h"
#include "explosion.h"
#include "field_ignition_utils.h"
#include "flag.h"
#include "game.h"
#include "int_id.h"
#include "item.h"
#include "item_factory.h"
#include "itype.h"
#include "json.h"
#include "locations.h"
#include "map/field_type.h"
#include "map/map.h"
#include "morale_types.h"
#include "player.h"
#include "reload/reload.h"
#include "reload/reload_ui.h"
#include "rng.h"
#include "translations.h"
#include "type_id.h"
#include "utils/assign.h"
#include "weather/weather.h"

#include <algorithm>
#include <cmath>
#include <ranges>
#include <string>
#include <utility>
#include <vector>

static const trait_id trait_PYROMANIA( "PYROMANIA" );

auto iuse_transform::load( const JsonObject &obj ) -> void
{
    lua_iuse_actor::load( obj );
    const auto opts = get_options();
    target = opts.get<itype_id>( "target" );
    active = opts.get<bool>( "active" );
    set_timer = opts.get<bool>( "set_timer" );
    ammo_qty = opts.get<int>( "target_charges" );
}

auto delayed_transform_iuse::time_to_do( const item &it ) const -> int
{
    return get_options().get<int>( "transform_age" ) - to_turns<int>( it.age() );
}

auto set_transform_iuse::load( const JsonObject &obj ) -> void
{
    iuse_transform::load( obj );
    flag = get_options().get<std::string>( "flag" );
}

auto set_transformed_iuse::load( const JsonObject &obj ) -> void
{
    iuse_transform::load( obj );
    dependencies = get_options().get<std::string>( "dependencies" );
    restricted = get_options().get<bool>( "restricted" );
}

auto place_monster_iuse::load( const JsonObject &obj ) -> void
{
    lua_iuse_actor::load( obj );
    mtypeid = get_options().get<mtype_id>( "monster_id" );
}

auto firestarter_actor::load( const JsonObject &obj ) -> void
{
    lua_iuse_actor::load( obj );
    moves_cost_fast = get_options().get<int>( "moves" );
    need_sunlight = get_options().get<bool>( "need_sunlight" );
}

auto explosion_iuse::load( const JsonObject &obj ) -> void
{
    lua_iuse_actor::load( obj );
    auto opts = get_options();
    fields_radius = opts.get<int>( "fields_radius" );
    emp_blast_radius = opts.get<int>( "emp_blast_radius" );
    do_flashbang = opts.get<bool>( "do_flashbang" );
    if( obj.has_object( "explosion" ) ) {
        explosion = load_explosion_data( obj.get_object( "explosion" ) );
        opts["explosion"] = explosion_data( explosion );
        if( const auto &fragment = explosion.fragment ) {
            opts["fragment_damage"] = static_cast<int>( fragment->impact.total_damage() );
            opts["fragment_range"] = fragment->range;
        }
    }
    auto volume = -1_dB;
    assign( obj, "sound_volume", volume );
    opts["sound_volume"] = units::to_decibel( volume );
}

auto firestarter_actor::resolve_firestarter_use( player &p, const tripoint_bub_ms &pos ) -> void
{
    map &here = get_map();
    const auto fuel = flammable_fields( here.get_field( pos ) );
    const auto fuel_intensity = fuel.intensity;
    for( const auto type : fuel.types ) {
        here.remove_field( pos, type );
    }
    if( here.add_field( pos, fd_fire, fuel_field_fire_intensity( fuel_intensity ),
                        fuel_field_fire_age( fuel_intensity ) ) ) {
        if( !p.has_trait( trait_PYROMANIA ) ) {
            p.add_msg_if_player( _( "You successfully light a fire." ) );
        } else {
            if( one_in( 4 ) ) {
                p.add_msg_if_player( m_mixed,
                                     _( "You light a fire, but it isn't enough.  You need to light more." ) );
            } else {
                p.add_msg_if_player( m_good, _( "You happily light a fire." ) );
                p.add_morale( MORALE_PYROMANIA_STARTFIRE, 5, 10, 6_hours, 4_hours );
                p.rem_morale( MORALE_PYROMANIA_NOFIRE );
            }
        }
    }
}

auto firestarter_actor::sunlight_mod( const tripoint_bub_ms &pos ) -> float
{
    const auto light_level = g->natural_light_level( pos.z() );
    if( get_weather().weather_id->sun_intensity >= sun_intensity_type::normal &&
        light_level >= 60.0f && weather::is_sheltered( get_map(), pos ) ) {
        return std::pow( light_level / 80.0f, 8 );
    }

    return 0.0f;
}

auto holster_actor::load( const JsonObject &obj ) -> void
{
    lua_iuse_actor::load( obj );
    auto opts = get_options();
    holster_prompt = opts.get<std::string>( "holster_prompt" );
    holster_msg = opts.get<std::string>( "holster_msg" );
    // Keep assign's legacy units and relative and proportional JSON overrides.
    assign( obj, "max_volume", max_volume );
    if( !assign( obj, "min_volume", min_volume ) ) {
        min_volume = max_volume / 3;
    }

    assign( obj, "max_weight", max_weight );
    opts["max_volume"] = units::volume( max_volume );
    opts["min_volume"] = units::volume( min_volume );
    opts["max_weight"] = units::mass( max_weight );
    multi = opts.get<int>( "multi" );
    draw_cost = opts.get<int>( "draw_cost" );
    for( const auto &skill : obj.get_string_array( "skills" ) ) {
        skills.emplace_back( skill );
    }
    flags = obj.get_string_array( "flags" );
}

bool holster_actor::can_holster( const item &obj ) const
{
    if( obj.volume() > max_volume || obj.volume() < min_volume ) {
        return false;
    }
    if( max_weight > 0_gram && obj.weight() > max_weight ) {
        return false;
    }
    if( obj.is_active() ) {
        return false;
    }
    return std::any_of( flags.begin(), flags.end(), [&]( const std::string & f ) {
        return obj.has_flag( flag_id( f ) );
    } ) ||
    std::find( skills.begin(), skills.end(), obj.gun_skill() ) != skills.end();
}

detached_ptr<item> holster_actor::store( player &p, item &holster, detached_ptr<item> &&obj ) const
{
    if( obj->is_null() || holster.is_null() ) {
        debugmsg( "Null item was passed to holster_actor" );
        return std::move( obj );
    }

    // if selected item is unsuitable inform the player why not
    if( obj->volume() > max_volume ) {
        p.add_msg_if_player( m_info, _( "Your %1$s is too big to fit in your %2$s" ),
                             obj->tname(), holster.tname() );
        return std::move( obj );
    }

    if( obj->volume() < min_volume ) {
        p.add_msg_if_player( m_info, _( "Your %1$s is too small to fit in your %2$s" ),
                             obj->tname(), holster.tname() );
        return std::move( obj );
    }

    if( max_weight > 0_gram && obj->weight() > max_weight ) {
        p.add_msg_if_player( m_info, _( "Your %1$s is too heavy to fit in your %2$s" ),
                             obj->tname(), holster.tname() );
        return std::move( obj );
    }

    if( obj->is_active() ) {
        p.add_msg_if_player( m_info, _( "You don't think putting your %1$s in your %2$s is a good idea" ),
                             obj->tname(), holster.tname() );
        return std::move( obj );
    }

    if( std::none_of( flags.begin(), flags.end(), [&]( const std::string & f ) {
    return obj->has_flag( flag_id( f ) );
    } ) &&
    std::find( skills.begin(), skills.end(), obj->gun_skill() ) == skills.end() ) {
        p.add_msg_if_player( m_info, _( "You can't put your %1$s in your %2$s" ),
                             obj->tname(), holster.tname() );
        return std::move( obj );
    }

    p.add_msg_if_player( holster_msg.empty() ? _( "You holster your %s" ) : _( holster_msg ),
                         obj->tname(), holster.tname() );

    // Holsters ignore penalty effects (e.g. GRABBED) when determining number of moves to consume
    character_funcs::store_in_container( p, holster, std::move( obj ), false, draw_cost );
    return detached_ptr<item>();
}

auto bandolier_actor::load( const JsonObject &obj ) -> void
{
    lua_iuse_actor::load( obj );
    const auto opts = get_options();
    capacity = opts.get<int>( "capacity" );
    draw_cost = opts.get<int>( "draw_cost" );
    ammo = obj.get_tags<ammotype>( "ammo" );
}

bool bandolier_actor::is_valid_ammo_type( const itype &t ) const
{
    if( !t.ammo ) {
        return false;
    }
    return ammo.contains( t.ammo->type );
}

bool bandolier_actor::can_store( const item &bandolier, const item &obj ) const
{
    if( !bandolier.contents.empty() && ( bandolier.contents.front().typeId() != obj.typeId() ||
                                         bandolier.contents.front().charges >= capacity ) ) {
        return false;
    }

    return is_valid_ammo_type( *obj.type );
}

bool bandolier_actor::reload( player &p, item &obj ) const
{
    if( !obj.is_bandolier() ) {
        debugmsg( "Invalid item passed to bandolier_actor" );
        return false;
    }
    // find all nearby compatible ammo (matching type currently contained if appropriate)
    auto found = p.nearby( [&]( const item * e, const item * parent ) {
        return parent != &obj && can_store( obj, *e );
    } );

    if( found.empty() ) {
        p.add_msg_if_player( m_bad, _( "No matching ammo for the %1$s" ), obj.type_name() );
        return false;
    }

    using namespace std::views;
    auto opts = found
    | transform( [&]( auto * round ) { return item_reload_option( &p, &obj, &obj, *round ); } )
    | std::ranges::to<std::vector>();
    auto sel = reload_ui::select_ammo( p, obj, std::move( opts ) );
    if( !sel ) {
        return false; // canceled menu
    }

    p.mod_moves( -sel.moves() );

    // add or stack the ammo dependent upon existing contents
    if( obj.contents.empty() ) {
        obj.put_in( sel.ammo->split( sel.qty() ) );
    } else {
        obj.contents.front().charges += sel.qty();
        if( sel.ammo->charges > sel.qty() ) {
            sel.ammo->charges -= sel.qty();
        } else {
            sel.ammo->detach();
        }
    }

    p.add_msg_if_player( _( "You store the %1$s in your %2$s" ),
                         obj.contents.front().tname( sel.qty() ),
                         obj.type_name() );

    return true;
}

units::volume bandolier_actor::max_stored_volume() const
{
    auto max_ammo_volume = units::volume{};
    for( const auto *type : item_controller->find( [&]( const itype & t ) { return is_valid_ammo_type( t ); } ) ) {
        max_ammo_volume = std::max( max_ammo_volume, type->volume / type->stack_size );
    }
    return max_ammo_volume * capacity;
}
