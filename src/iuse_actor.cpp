#include "iuse_actor.h"

#include "calendar.h"
#include "character.h"
#include "character_functions.h"
#include "debug.h"
#include "engine_client/engine_client_presentation.h"
#include "explosion.h"
#include "field_ignition_utils.h"
#include "flag.h"
#include "game.h"
#include "game_inventory.h"
#include "int_id.h"
#include "item.h"
#include "item/ammo.h"
#include "item_factory.h"
#include "itype.h"
#include "json.h"
#include "locations.h"
#include "map/field_type.h"
#include "map/map.h"
#include "map/map_selector.h"
#include "map_iterator.h"
#include "math/line.h"
#include "morale_types.h"
#include "output.h"
#include "player.h"
#include "reload/reload.h"
#include "reload/reload_ui.h"
#include "rng.h"
#include "sounds.h"
#include "translations.h"
#include "type_id.h"
#include "ui.h"
#include "units/units_utility.h"
#include "utils/assign.h"
#include "utils/string_formatter.h"
#include "utils/string_utils.h"
#include "weather/weather.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <iterator>
#include <memory>
#include <optional>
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

std::unique_ptr<iuse_actor> explosion_iuse::clone() const
{
    return std::make_unique<explosion_iuse>( *this );
}

// For an explosion (which releases some kind of gas), this function
// calculates the points around that explosion where to create those
// gas fields.
// Those points must have a clear line of sight and a clear path to
// the center of the explosion.
// They must also be passable.
static std::vector<tripoint_bub_ms> points_for_gas_cloud( const tripoint_bub_ms &center,
        int radius )
{
    map &here = get_map();
    std::vector<tripoint_bub_ms> result;
    for( const auto &p : closest_points_first( center, radius ) ) {
        if( here.impassable( p ) ) {
            continue;
        }
        if( p != center ) {
            if( !here.clear_path( center, p, radius, 1, 100 ) ) {
                // Can not splatter gas from center to that point, something is in the way
                continue;
            }
        }
        result.push_back( p );
    }
    return result;
}

void explosion_iuse::load( const JsonObject &obj )
{
    if( obj.has_object( "explosion" ) ) {
        auto expl = obj.get_object( "explosion" );
        explosion = load_explosion_data( expl );
    }

    obj.read( "draw_explosion_radius", draw_explosion_radius );
    if( obj.has_member( "draw_explosion_color" ) ) {
        draw_explosion_color = color_from_string( obj.get_string( "draw_explosion_color" ) );
    }
    obj.read( "do_flashbang", do_flashbang );
    obj.read( "flashbang_player_immune", flashbang_player_immune );
    obj.read( "fields_radius", fields_radius );
    if( obj.has_member( "fields_type" ) || fields_radius > 0 ) {
        fields_type = field_type_id( obj.get_string( "fields_type" ) );
    }
    obj.read( "fields_min_intensity", fields_min_intensity );
    obj.read( "fields_max_intensity", fields_max_intensity );
    if( fields_max_intensity == 0 ) {
        fields_max_intensity = fields_type.obj().get_max_intensity();
    }
    obj.read( "emp_blast_radius", emp_blast_radius );
    obj.read( "scrambler_blast_radius", scrambler_blast_radius );
    assign( obj, "sound_volume", sound_volume );
    obj.read( "sound_msg", sound_msg );
    obj.read( "no_deactivate_msg", no_deactivate_msg );
}

int explosion_iuse::use( player &p, item &it, bool t, const tripoint_bub_ms &pos ) const
{
    if( t ) {
        engine_client::presentation::record_activation( { .at = pos, .lit = it, .turns = it.charges } );
        if( sound_volume >= 0_dB ) {
            sound_event se;
            se.origin = pos;
            se.volume = units::to_decibel( sound_volume );
            se.category = sounds::sound_t::alarm;
            se.movement_noise = true;
            se.description = sound_msg.empty() ? _( "Tick." ) : _( sound_msg );
            se.id = "misc";
            se.variant = "bomb_ticking";
            sounds::sound( se );
        }
    } else if( it.charges > 0 ) {
        if( p.has_item( it ) ) {
            if( no_deactivate_msg.empty() ) {
                p.add_msg_if_player( m_warning,
                                     _( "You've already set the %s's timer you might want to get away from it." ), it.tname() );
            } else {
                p.add_msg_if_player( m_info, _( no_deactivate_msg ), it.tname() );
            }
        }
        return 0;
    }
    if( it.charges == 0 ) {
        trigger_explosion( pos, it.activated_by );
    }
    return 1;
}

void explosion_iuse::trigger_explosion( const tripoint_bub_ms &pos, Creature *source ) const
{
    if( explosion ) {
        explosion_handler::explosion( pos, explosion, source );
    }

    if( draw_explosion_radius >= 0 ) {
        explosion_handler::draw_explosion( pos, draw_explosion_radius, draw_explosion_color, "explosion" );
    }
    if( do_flashbang ) {
        explosion_handler::flashbang( pos, flashbang_player_immune, "explosion" );
    }
    map &here = get_map();
    if( fields_radius >= 0 && fields_type.id() ) {
        std::vector<tripoint_bub_ms> gas_sources = points_for_gas_cloud( pos, fields_radius );
        for( auto &gas_source : gas_sources ) {
            const int field_intensity = rng( fields_min_intensity, fields_max_intensity );
            here.add_field( gas_source, fields_type, field_intensity, 1_turns );
        }
        if( source == &get_player_character() && source->has_trait( trait_PYROMANIA ) ) {
            if( fields_type == fd_fire || fd_incendiary ) {
                Character &p = get_player_character();
                p.add_morale( MORALE_PYROMANIA_STARTFIRE, 15, 15, 8_hours, 6_hours );
                p.rem_morale( MORALE_PYROMANIA_NOFIRE );
                p.add_msg_if_player( m_good, _( "Fire…  Good…" ) );
            }
        }
    }
    if( scrambler_blast_radius >= 0 ) {
        for( const tripoint_bub_ms &dest : here.points_in_radius( pos, scrambler_blast_radius ) ) {
            explosion_handler::scrambler_blast( dest );
        }
    }
    if( emp_blast_radius >= 0 ) {
        for( const tripoint_bub_ms &dest : here.points_in_radius( pos, emp_blast_radius ) ) {
            explosion_handler::emp_blast( dest );
        }
    }
}

void explosion_iuse::info( const item &, std::vector<iteminfo> &dump ) const
{
    if( explosion.damage > 0 ) {
        dump.emplace_back( "TOOL", _( "Blast damage at epicenter: " ),
                           explosion.damage );
        dump.emplace_back( "TOOL", _( "Blast radius: " ), static_cast<int>( explosion.radius ) );
    }
    const auto &sd = explosion.fragment;
    if( sd ) {
        dump.emplace_back( "TOOL", _( "Shrapnel damage: " ),
                           static_cast<int>( sd->impact.total_damage() ) );
        dump.emplace_back( "TOOL", _( "Shrapnel range: " ), sd->range );
    }

    // TODO: List other effects, like EMP and clouds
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

std::unique_ptr<iuse_actor> holster_actor::clone() const
{
    return std::make_unique<holster_actor>( *this );
}

void holster_actor::load( const JsonObject &obj )
{
    holster_prompt = obj.get_string( "holster_prompt", "" );
    holster_msg = obj.get_string( "holster_msg", "" );
    assign( obj, "max_volume", max_volume );
    if( !assign( obj, "min_volume", min_volume ) ) {
        min_volume = max_volume / 3;
    }

    assign( obj, "max_weight", max_weight );
    multi      = obj.get_int( "multi",      multi );
    draw_cost  = obj.get_int( "draw_cost",  draw_cost );

    auto tmp = obj.get_string_array( "skills" );
    std::transform( tmp.begin(), tmp.end(), std::back_inserter( skills ),
    []( const std::string & elem ) {
        return skill_id( elem );
    } );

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

int holster_actor::use( player &p, item &it, bool, const tripoint_bub_ms & ) const
{
    if( p.is_wielding( it ) ) {
        p.add_msg_if_player( _( "You need to unwield your %s before using it." ), it.tname() );
        return 0;
    }

    int pos = 0;
    std::vector<std::string> opts;

    if( static_cast<int>( it.contents.num_item_stacks() ) < multi ) {
        std::string prompt = holster_prompt.empty() ? _( "Holster item" ) : _( holster_prompt );
        opts.push_back( prompt );
        pos = -1;
    }

    std::vector<item *> top_contents{ it.contents.all_items_top() };
    std::transform( top_contents.begin(), top_contents.end(), std::back_inserter( opts ),
    []( const item * elem ) {
        return string_format( _( "Draw %s" ), elem->display_name() );
    } );

    item *internal_item = nullptr;
    if( opts.size() > 1 ) {
        int ret = uilist( string_format( _( "Use %s" ), it.tname() ), opts );
        if( ret < 0 ) {
            pos = -2;
        } else {
            pos += ret;
            // A negative place is the entry that stows.
            if( pos >= 0 ) {
                internal_item = top_contents[pos];
            }
        }
    } else if( !it.contents.empty() ) {
        internal_item = &it.contents.front();
    }

    if( pos < -1 ) {
        p.add_msg_if_player( _( "Never mind." ) );
        return 0;
    }

    if( pos >= 0 ) {
        // Worn holsters ignore penalty effects (e.g. GRABBED) when determining number of moves to consume
        bool penalties;
        int cost;
        if( p.is_worn( it ) ) {
            penalties = false;
            cost = draw_cost;
        } else {
            penalties = true;
            cost = INVENTORY_HANDLING_PENALTY;
        }
        character_funcs::try_wield_contents( p, it, internal_item, penalties, cost );

    } else {
        item *loc = game_menus::inv::holster( p, it );

        if( !loc ) {
            p.add_msg_if_player( _( "Never mind." ) );
            return 0;
        }
        store( p, it, loc->detach() );
    }

    return 0;
}

void holster_actor::info( const item &, std::vector<iteminfo> &dump ) const
{
    std::string message = vgettext( "Can be activated to store a suitable item.",
                                    "Can be activated to store suitable items.", multi );
    dump.emplace_back( "DESCRIPTION", message );
    dump.emplace_back( "TOOL", _( "Num items: " ), "<num>", iteminfo::no_flags, multi );
    dump.emplace_back( "TOOL", _( "Item volume: Min: " ),
                       string_format( "<num> %s", volume_units_abbr() ),
                       iteminfo::is_decimal | iteminfo::no_newline | iteminfo::lower_is_better,
                       convert_volume( min_volume.value() ) );
    dump.emplace_back( "TOOL", _( "  Max: " ),
                       string_format( "<num> %s", volume_units_abbr() ),
                       iteminfo::is_decimal,
                       convert_volume( max_volume.value() ) );

    if( max_weight > 0_gram ) {
        dump.emplace_back( "TOOL", _( "Max item weight: " ),
                           string_format( _( "<num> %s" ), weight_units() ),
                           iteminfo::is_decimal,
                           convert_weight( max_weight ) );
    }
}

units::volume holster_actor::max_stored_volume() const
{
    return max_volume * multi;
}

std::unique_ptr<iuse_actor> bandolier_actor::clone() const
{
    return std::make_unique<bandolier_actor>( *this );
}

void bandolier_actor::load( const JsonObject &obj )
{
    capacity = obj.get_int( "capacity", capacity );
    ammo.clear();
    for( auto &e : obj.get_tags( "ammo" ) ) {
        ammo.insert( ammotype( e ) );
    }

    draw_cost = obj.get_int( "draw_cost", draw_cost );
}

std::string bandolier_actor::check() const
{
    std::string res = "";
    for( const auto &ammotype : ammo ) {
        if( !ammotype.is_valid() ) {
            res += string_format( "invalid ammotype %s\n", ammotype.str() );
        }
    }
    return res;
}

void bandolier_actor::info( const item &, std::vector<iteminfo> &dump ) const
{
    if( !ammo.empty() ) {
        auto str = enumerate_as_string( ammo.begin(), ammo.end(),
        [&]( const ammotype & a ) {
            return string_format( "<stat>%s</stat>", a->name() );
        }, enumeration_conjunction::or_ );

        dump.emplace_back( "TOOL", string_format(
                               vgettext( "Can be activated to store a single round of ",
                                         "Can be activated to store up to <stat>%i</stat> rounds of ", capacity ),
                               capacity ),
                           str );
    }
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

    // convert these into reload options and display the selection prompt
    std::vector<item_reload_option> opts;
    std::transform( std::make_move_iterator( found.begin() ), std::make_move_iterator( found.end() ),
    std::back_inserter( opts ), [&]( item * e ) {
        return item_reload_option( &p, &obj, &obj, *e );
    } );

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

int bandolier_actor::use( player &p, item &it, bool, const tripoint_bub_ms & ) const
{
    if( p.is_wielding( it ) ) {
        p.add_msg_if_player( _( "You need to unwield your %s before using it." ),
                             it.type_name() );
        return 0;
    }

    uilist menu;
    menu.text = _( "Store ammo" );

    std::vector<std::function<void()>> actions;

    menu.addentry( -1, it.contents.empty() || it.contents.front().charges < capacity,
                   'r', _( "Store ammo in %s" ), it.type_name() );

    actions.emplace_back( [&] { reload( p, it ); } );

    menu.addentry( -1, !it.contents.empty(), 'u', _( "Unload %s" ), it.type_name() );

    actions.emplace_back( [&] {

        it.contents.front().attempt_detach( [&p]( detached_ptr<item> &&it )
        {
            it = p.i_add_or_drop( std::move( it ) );
            if( it ) {
                p.add_msg_if_player( _( "Never mind." ) );
            }
            return std::move( it );
        } );
    } );

    menu.query();
    if( menu.ret >= 0 ) {
        actions[ menu.ret ]();
    }

    return 0;
}

units::volume bandolier_actor::max_stored_volume() const
{
    // This is relevant only for bandoliers with the non-rigid flag

    // Find all valid ammo
    auto ammo_types = item_controller->find( [&]( const itype & t ) {
        return is_valid_ammo_type( t );
    } );
    // Figure out which has the greatest volume and calculate on that basis
    units::volume max_ammo_volume{};
    for( const auto *ammo_type : ammo_types ) {
        max_ammo_volume = std::max( max_ammo_volume, ammo_type->volume / ammo_type->stack_size );
    }
    return max_ammo_volume * capacity;
}
