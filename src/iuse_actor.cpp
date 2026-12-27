#include "iuse_actor.h"
#include "game_constants.h"
#include "item/digital_media.h"
#include "engine_client/engine_client_presentation.h"

#include "action.h"
#include "item/ammo.h"
#include "animation.h"
#include "utils/assign.h"
#include "avatar.h"
#include "avatar_functions.h"
#include "bionics.h"
#include "cached_options.h"
#include "calendar.h"
#include "cata_utility.h"
#include "catacharset.h"
#include "catalua_hooks.h"
#include "catalua_sol.h"
#include "character.h"
#include "character_functions.h"
#include "character_id.h"
#include "creature.h"
#include "debug.h"
#include "effect.h"
#include "enums.h"
#include "explosion.h"
#include "field_ignition_utils.h"
#include "faction.h"
#include "flag.h"
#include "flat_set.h"
#include "game.h"
#include "game_inventory.h"
#include "int_id.h"
#include "inventory.h"
#include "item.h"
#include "item_factory.h"
#include "itype.h"
#include "json.h"
#include "math/line.h"
#include "locations.h"
#include "map/field_type.h"
#include "map/map.h"
#include "map/map_selector.h"
#include "map/mapdata.h"
#include "map/utils/map_utils.h"
#include "map_iterator.h"
#include "memory_fast.h"
#include "messages.h"
#include "monster.h"
#include "morale_types.h"
#include "mtype.h"
#include "mutation.h"
#include "npc.h"
#include "options.h"
#include "output.h"
#include "player.h"
#include "player_activity.h"
#include "pldata.h"
#include "reload/reload.h"
#include "reload/reload_ui.h"
#include "rng.h"
#include "skill.h"
#include "sounds.h"
#include "utils/string_formatter.h"
#include "utils/string_utils.h"
#include "translations.h"
#include "type_id.h"
#include "ui.h"
#include "units/units_utility.h"
#include "vehicle/veh_type.h"
#include "vehicle/vehicle.h"
#include "vehicle/vehicle_part.h"
#include "vehicle/vehicle_selector.h"
#include "vehicle/vpart_position.h"
#include "vehicle/vpart_range.h"
#include "visitable.h"
#include "weather/weather.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <functional>
#include <iterator>
#include <list>
#include <locale>
#include <memory>
#include <ranges>
#include <ret_val.h>
#include <string>
#include <utility>
#include <vector>

static const activity_id ACT_HAND_CRANK( "ACT_HAND_CRANK" );
static const activity_id ACT_MAKE_ZLAVE( "ACT_MAKE_ZLAVE" );
static const activity_id ACT_RELOAD( "ACT_RELOAD" );
static const activity_id ACT_START_FIRE( "ACT_START_FIRE" );
static const activity_id ACT_VIBE( "ACT_VIBE" );
static const activity_id ACT_TRAIN_SKILL( "ACT_TRAIN_SKILL" );

static const efftype_id effect_pet( "pet" );

static const fault_id fault_bionic_nonsterile( "fault_bionic_nonsterile" );


static const itype_id itype_brazier( "brazier" );
static const itype_id itype_fire( "fire" );

static const skill_id skill_survival( "survival" );

static const species_id HUMAN( "HUMAN" );
static const species_id ZOMBIE( "ZOMBIE" );

static const trait_id trait_PYROMANIA( "PYROMANIA" );


static const itype_id itype_UPS( "UPS" );

class npc;

std::unique_ptr<iuse_actor> iuse_transform::clone() const
{
    return std::make_unique<iuse_transform>( *this );
}

void iuse_transform::load( const JsonObject &obj )
{
    obj.read( "target", target, true );

    obj.read( "msg", msg_transform );
    obj.read( "container", container );
    if( obj.has_member( "target_charges" ) && obj.has_member( "rand_target_charges" ) ) {
        obj.throw_error( "Transform actor specified both fixed and random target charges",
                         "target_charges" );
    }
    obj.read( "target_charges", ammo_qty );
    if( obj.has_array( "rand_target_charges" ) ) {
        for( const int charge : obj.get_array( "rand_target_charges" ) ) {
            random_ammo_qty.push_back( charge );
        }
        if( random_ammo_qty.size() < 2 ) {
            obj.throw_error( "You must specify two or more values to choose between", "rand_target_charges" );
        }
    }
    obj.read( "target_ammo", ammo_type );
    obj.read( "set_timer", set_timer );

    obj.read( "countdown", countdown );

    if( !ammo_type.is_empty() && !container.is_empty() ) {
        obj.throw_error( "Transform actor specified both ammo type and container type", "target_ammo" );
    }

    obj.read( "active", active );

    obj.read( "moves", moves );
    if( moves < 0 ) {
        obj.throw_error( "transform actor specified negative moves", "moves" );
    }

    obj.read( "need_fire", need_fire );
    need_fire = std::max( need_fire, 0 );
    if( !obj.read( "need_charges_msg", need_charges_msg ) ) {
        need_charges_msg = to_translation( "The %s is empty!" );
    }

    obj.read( "need_charges", need_charges );
    need_charges = std::max( need_charges, 0 );
    if( !obj.read( "need_fire_msg", need_fire_msg ) ) {
        need_fire_msg = to_translation( "You need a source of fire!" );
    }
    obj.read( "transform_charges", transform_charges );

    obj.read( "need_worn", need_worn );
    obj.read( "need_wielding", need_wielding );
    obj.read( "need_dry", need_dry );

    obj.read( "qualities_needed", qualities_needed );
}

int iuse_transform::use( player &p, item &it, bool t, const tripoint_bub_ms &pos ) const
{
    if( t ) {
        return 0; // invoked from active item processing, do nothing.
    }

    if( it.has_flag( flag_id( "DIGITAL_READER" ) ) && target->can_use( "MP3_ON" ) &&
        !digital_music_ready( p, it ) ) {
        return 0;
    }

    const bool possess = p.has_item( it ) ||
                         ( it.has_flag( flag_ALLOWS_REMOTE_USE ) && square_dist( p.bub_pos(), pos ) == 1 );

    if( possess && need_worn && !p.is_worn( it ) ) {
        p.add_msg_if_player( m_info, _( "You need to wear the %1$s before activating it." ), it.tname() );
        return 0;
    }
    if( possess && need_wielding && !p.is_wielding( it ) ) {
        p.add_msg_if_player( m_info, _( "You need to wield the %1$s before activating it." ), it.tname() );
        return 0;
    }
    // No charge consumption at this point, there are still points of failure later.
    if( need_charges || transform_charges ) {
        if( it.has_flag( flag_POWERARMOR_MOD ) && character_funcs::can_interface_armor( p ) ) {
            if( possess ) {
                const int bio_power = units::to_kilojoule( p.get_power_level() );
                if( bio_power < need_charges || bio_power < transform_charges ) {
                    p.add_msg_if_player( m_info, need_charges_msg, it.tname() );
                    return 0;
                }
            } else {
                return 0;
            }
        } else {
            const int item_charges = it.units_remaining( p );
            if( item_charges < need_charges || item_charges < transform_charges ) {
                p.add_msg_if_player( m_info, need_charges_msg, it.tname() );
                return 0;
            }
        }
    }


    if( need_fire && possess ) {
        if( !p.use_charges_if_avail( itype_fire, need_fire ) ) {
            p.add_msg_if_player( m_info, need_fire_msg, it.tname() );
            return 0;
        }
        if( p.is_underwater() ) {
            p.add_msg_if_player( m_info, _( "You can't do that while underwater" ) );
            return 0;
        }
    }

    int time;
    if( set_timer && !p.is_npc() ) {
        bool got_value = query_int( time, _( "Set the timer to (0 to cancel)?" ) );
        if( !got_value || time <= 0 ) {
            p.add_msg_if_player( _( "Never mind." ) );
            return 0;
        }
        p.add_msg_if_player( _( "You set the timer on the %s's to %d." ), it.tname(), time );
        // Default value in case an NPC uses one.
    } else {
        const itype_id act_bomb_type = target;
        time = act_bomb_type.obj().maximum_charges();
    }

    // All checks complete the damn thing can finally transform
    // Consume charges if necessary at this point.
    if( transform_charges ) {
        p.consume_charges( it, transform_charges );
    }

    if( possess && !msg_transform.empty() ) {
        p.add_msg_if_player( m_neutral, msg_transform, it.tname() );
    }
    // We want this separate and not if/else because the preceding statement will always return true if a transform message is defined.
    if( p.is_npc() && get_player_character().sees( p ) ) {
        if( !it.has_flag( flag_COMBAT_NPC_ON ) ) {
            add_msg( m_info, _( "%s activates their %s." ), p.disp_name(),
                     it.display_name() );
        } else {
            add_msg( m_info, _( "%s deactivates their %s." ), p.disp_name(),
                     it.display_name() );
        }
    }

    if( possess ) {
        p.moves -= moves;
    }

    // Update Luminosity as object is "removed"
    get_map().update_lum( it, false );

    if( p.is_worn( it ) ) {
        p.on_item_takeoff( it );
    }
    if( container.is_empty() ) {
        it.convert( target );
        if( ammo_qty >= 0 || !random_ammo_qty.empty() ) {
            int qty;
            if( !random_ammo_qty.empty() ) {
                const auto index = rng( 1, random_ammo_qty.size() - 1 );
                qty = rng( random_ammo_qty[index - 1], random_ammo_qty[index] );
            } else {
                qty = ammo_qty;
            }
            if( !ammo_type.is_empty() ) {
                it.ammo_set( ammo_type, qty );
            } else if( !it.ammo_current().is_null() ) {
                it.ammo_set( it.ammo_current(), qty );
            } else {
                it.set_charges( qty );
            }
            // If we're setting target charges then check for integral mods too.
            if( it.type->gun ) {
                for( const itype_id &mod : it.type->gun->built_in_mods ) {
                    detached_ptr<item> content = item::spawn( mod, calendar::turn, qty );
                    content->set_flag( flag_IRREMOVABLE );
                    it.put_in( std::move( content ) );
                }
                for( const itype_id &mod : it.type->gun->default_mods ) {
                    it.put_in( item::spawn( mod, calendar::turn, qty ) );
                }

            }
        } else if( set_timer ) {
            it.set_charges( time );
        }
    } else {
        it.convert( container );
        it.put_in( item::spawn( target, calendar::turn, std::max( ammo_qty, 1 ) ) );
    }
    if( p.is_worn( it ) ) {
        p.reset_encumbrance();
        // This is most likely wrong: it doubles temperature shift for the turn!
        p.update_bodytemp( get_map(), get_weather() );
        p.on_item_wear( it );
    }
    p.inv_update_invlet_cache_with_item( it );
    // Update luminosity as object is "added"
    get_map().update_lum( it, true );
    ( active || countdown ) ? it.activate() : it.deactivate();
    if( it.is_active() ) {
        engine_client::presentation::record_activation( {
            .at = p.bub_pos(), .lit = it,
            .turns = it.get_use( "explosion" ) ? std::optional<int>( it.charges ) : std::nullopt } );
    }
    it.set_counter( countdown > 0 ? countdown : it.type->countdown_interval );
    // Check for gaining or losing night vision, eye encumbrance effects, clairvoyance from transforming relics, etc.
    p.recalc_sight_limits();
    get_map().invalidate_lightmap_caches();

    return 0;
}

ret_val<bool> iuse_transform::can_use( const Character &p, const item &, bool,
                                       const tripoint_bub_ms & ) const
{
    if( need_dry && p.is_underwater() ) {
        return ret_val<bool>::make_failure( _( "This item cannot be used while underwater." ) );
    }
    if( qualities_needed.empty() ) {
        return ret_val<bool>::make_success();
    }

    std::map<quality_id, int> unmet_reqs;
    inventory inv;
    inv.form_from_map( p.bub_pos(), 1, &p, true, true );
    for( const auto &quality : qualities_needed ) {
        if( !p.has_quality( quality.first, quality.second ) &&
            !inv.has_quality( quality.first, quality.second ) ) {
            unmet_reqs.insert( quality );
        }
    }
    if( unmet_reqs.empty() ) {
        return ret_val<bool>::make_success();
    }
    std::string unmet_reqs_string = enumerate_as_string( unmet_reqs.begin(), unmet_reqs.end(),
    [&]( const std::pair<quality_id, int> &unmet_req ) {
        return string_format( "%s %d", unmet_req.first.obj().name, unmet_req.second );
    } );
    return ret_val<bool>::make_failure( vgettext( "You need a tool with %s.", "You need tools with %s.",
                                        unmet_reqs.size() ), unmet_reqs_string );
}

void iuse_transform::finalize( const itype_id & )
{
    if( !target.is_valid() ) {
        debugmsg( "Invalid transform target: %s", target.c_str() );
    }

    if( !container.is_empty() ) {
        if( !container.is_valid() ) {
            debugmsg( "Invalid transform container: %s", container.c_str() );
        }

        item *dummy = item::spawn_temporary( target );
        if( ammo_qty > 1 && !dummy->count_by_charges() ) {
            debugmsg( "Transform target with container must be an item with charges, got non-charged: %s",
                      target.c_str() );
        }
    }
}

void iuse_transform::info( const item &it, std::vector<iteminfo> &dump ) const
{
    item &dummy = *item::spawn_temporary( target, calendar::turn, std::max( ammo_qty, 1 ) );
    if( it.has_flag( flag_FIT ) ) {
        dummy.set_flag( flag_FIT );
    }
    dump.emplace_back( "TOOL", string_format( _( "<bold>Turns into</bold>: %s" ),
                       dummy.tname() ) );
    if( countdown > 0 ) {
        dump.emplace_back( "TOOL", _( "Countdown: " ), countdown );
    }

    const auto *explosion_use = dummy.get_use( "explosion" );
    if( explosion_use != nullptr ) {
        explosion_use->get_actor_ptr()->info( it, dump );
    }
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

std::unique_ptr<iuse_actor> delayed_transform_iuse::clone() const
{
    return std::make_unique<delayed_transform_iuse>( *this );
}

void delayed_transform_iuse::load( const JsonObject &obj )
{
    iuse_transform::load( obj );
    not_ready_msg = obj.get_string( "not_ready_msg" );
    transform_age = obj.get_int( "transform_age" );
}

int delayed_transform_iuse::time_to_do( const item &it ) const
{
    // TODO: change return type to time_duration
    return transform_age - to_turns<int>( it.age() );
}

int delayed_transform_iuse::use( player &p, item &it, bool t, const tripoint_bub_ms &pos ) const
{
    if( time_to_do( it ) > 0 ) {
        p.add_msg_if_player( m_info, _( not_ready_msg ) );
        return 0;
    }
    return iuse_transform::use( p, it, t, pos );
}

std::unique_ptr<iuse_actor> set_transform_iuse::clone() const
{
    return std::make_unique<set_transform_iuse>( *this );
}

void set_transform_iuse::load( const JsonObject &obj )
{
    iuse_transform::load( obj );
    obj.read( "turn_off", turn_off );
    obj.read( "flag", flag );
    if( !obj.read( "set_charges_msg", set_charges_msg ) ) {
        set_charges_msg = to_translation( "The %s is empty!" );
    }

    if( !obj.read( "set_charges", set_charges ) ) {
        set_charges = 0;
    }
    set_charges = std::max( set_charges, 0 );
}

int set_transform_iuse::use( player &p, item &it, bool t, const tripoint_bub_ms &pos ) const
{
    if( t ) {
        return 0; // invoked from active item processing, do nothing.
    }

    const bool possess = p.has_item( it ) ||
                         ( it.has_flag( flag_ALLOWS_REMOTE_USE ) && square_dist( p.bub_pos(), pos ) == 1 );

    if( set_charges ) {
        if( it.is_power_armor() && character_funcs::can_interface_armor( p ) ) {
            if( !p.has_power() ) {
                if( possess ) {
                    p.add_msg_if_player( m_info, set_charges_msg, it.tname() );
                }
                return 0;
            }
        } else if( it.units_remaining( p ) < set_charges ) {
            if( possess ) {
                p.add_msg_if_player( m_info, set_charges_msg, it.tname() );
            }
            return 0;
        }
    }

    iuse_transform::use( p, it, t, pos );

    const flag_id f( flag );
    for( auto &elem : p.worn ) {
        if( elem->has_flag( f ) && elem->is_active() == turn_off ) {
            if( elem->type->can_use( "set_transformed" ) ) {
                const set_transformed_iuse *actor = dynamic_cast<const set_transformed_iuse *>
                                                    ( elem->get_use( "set_transformed" )->get_actor_ptr() );
                if( actor == nullptr ) {
                    debugmsg( "iuse_actor type descriptor and actual type mismatch" );
                } else {
                    actor->bypass( p, *elem, t, pos );
                }
            } else {
                debugmsg( "Expected set_transformed function" );
            }
        }
    }
    return 0;
}

std::unique_ptr<iuse_actor> set_transformed_iuse::clone() const
{
    return std::make_unique<set_transformed_iuse>( *this );
}

void set_transformed_iuse::load( const JsonObject &obj )
{
    iuse_transform::load( obj );
    obj.read( "restricted", restricted );
    obj.read( "dependencies", dependencies );
}

int set_transformed_iuse::use( player &p, item &it, bool t, const tripoint_bub_ms &pos ) const
{
    if( t ) {
        return 0; // invoked from active item processing, do nothing.
    }

    iuse_transform::use( p, it, t, pos );

    return 0;
}

int set_transformed_iuse::bypass( player &p, item &it, bool t, const tripoint_bub_ms &pos ) const
{
    return iuse_transform::use( p, it, t, pos );
}

ret_val<bool> set_transformed_iuse::can_use( const Character &, const item &, bool,
        const tripoint_bub_ms & ) const
{
    if( restricted ) {
        return ret_val<bool>::make_failure( _( "Activate via main piece." ) );
    }
    return ret_val<bool>::make_success();

}

std::unique_ptr<iuse_actor> place_monster_iuse::clone() const
{
    return std::make_unique<place_monster_iuse>( *this );
}

void place_monster_iuse::load( const JsonObject &obj )
{
    mtypeid = mtype_id( obj.get_string( "monster_id" ) );
    obj.read( "friendly_msg", friendly_msg );
    obj.read( "hostile_msg", hostile_msg );
    obj.read( "difficulty", difficulty );
    obj.read( "moves", moves );
    obj.read( "place_randomly", place_randomly );
    obj.read( "is_pet", is_pet );
    if( obj.has_array( "skills" ) ) {
        JsonArray skills_ja = obj.get_array( "skills" );
        for( JsonValue s : skills_ja ) {
            skills.emplace( s.get_string() );
        }
    }
}

int place_monster_iuse::use( player &p, item &it, bool, const tripoint_bub_ms &pos ) const
{
    mtype_id spawn_id = mtypeid;

    int diff_mod = 1;
    // Thrown and dropped items are active.
    // Place their monster next to `pos` without asking for a direction.
    auto place_random = place_randomly || it.is_active();
    // ugly hack, sorry
    if( it.has_var( "place_monster_override" ) ) {
        spawn_id = mtype_id( it.get_var( "place_monster_override" ) );
        // currently cant use this to tame an otherwise untameable animal
        diff_mod = 999;
    }

    if( it.has_flag( flag_RADIO_MOD ) ) {
        place_random = true;
        it.activate();
    }

    shared_ptr_fast<monster> newmon_ptr = make_shared_fast<monster>( spawn_id );
    monster &newmon = *newmon_ptr;
    newmon.init_from_item( it );

    const tripoint_bub_ms &pnt = it.is_active() ? pos : p.bub_pos();

    if( it.has_var( "place_monster_override" ) ) {
        newmon.no_extra_death_drops = true;
        it.deactivate();
    }
    cata::run_hooks( "on_creature_spawn", [&]( sol::table & params ) {
        params["creature"] = &newmon;
    } );
    cata::run_hooks( "on_monster_spawn", [&]( sol::table & params ) {
        params["monster"] = &newmon;
    } );
    if( place_random ) {
        // place_critter_around returns the same pointer as its parameter (or null)
        // Allow position to be different from the player for tossed or launched items
        if( !g->place_critter_around( newmon_ptr, pnt, 1 ) ) {
            p.add_msg_if_player( m_info, _( "There is no adjacent square to release the %s in!" ),
                                 newmon.name() );
            // If remotely triggered due to ACT_ON_RANGED_HIT, set it back to being inactive so it won't spawn infinitely
            it.deactivate();
            return 0;
        }
    } else {
        const std::string query = string_format( _( "Place the %s where?" ), newmon.name() );
        const std::optional<tripoint_bub_ms> pnt_ = choose_adjacent( query );
        if( !pnt_ ) {
            return 0;
        }
        // place_critter_at returns the same pointer as its parameter (or null)
        if( !g->place_critter_at( newmon_ptr, *pnt_ ) ) {
            p.add_msg_if_player( m_info, _( "You cannot place a %s there." ), newmon.name() );
            return 0;
        }
    }
    // If it's active then we know it was triggered by ACT_ON_RANGED_HIT and did not deactivate from lack of room earlier
    // If so, don't drain moves from remote deployment since it would trigger after the throw
    if( !it.is_active() ) {
        p.moves -= moves;
    }
    if( !newmon.has_flag( MF_INTERIOR_AMMO ) ) {
        for( const auto &[slot_ammo_id, max_ammo] : newmon.type->starting_ammo ) {
            for( const auto &compatible_ammo_id : newmon.ammo_slot_items( slot_ammo_id ) ) {
                newmon.ammo[compatible_ammo_id] = 0;
            }

            auto remaining_capacity = max_ammo;
            auto loaded_any_ammo = false;
            for( const auto &compatible_ammo_id : newmon.ammo_slot_items( slot_ammo_id ) ) {
                if( remaining_capacity <= 0 ) {
                    break;
                }
                item &ammo_item = *item::spawn_temporary( compatible_ammo_id, calendar::start_of_cataclysm );
                const auto available = p.charges_of( compatible_ammo_id );
                if( available <= 0 ) {
                    continue;
                }
                ammo_item.charges = std::min( available, remaining_capacity );
                p.use_charges( compatible_ammo_id, ammo_item.charges );
                //~ First %s is the ammo item (with plural form and count included), second is the monster name
                p.add_msg_if_player( vgettext( "You load %1$d x %2$s round into the %3$s.",
                                               "You load %1$d x %2$s rounds into the %3$s.", ammo_item.charges ),
                                     ammo_item.charges, ammo_item.type_name( ammo_item.charges ),
                                     newmon.name() );
                newmon.ammo[compatible_ammo_id] = ammo_item.charges;
                remaining_capacity -= ammo_item.charges;
                loaded_any_ammo = true;
            }

            if( !loaded_any_ammo ) {
                item &slot_ammo_item = *item::spawn_temporary( slot_ammo_id, calendar::start_of_cataclysm );
                p.add_msg_if_player( m_info,
                                     _( "If you had standard factory-built %1$s bullets, you could load the %2$s." ),
                                     slot_ammo_item.type_name( 2 ), newmon.name() );
            }
        }
    }
    int skill_offset = 0;
    for( const skill_id &sk : skills ) {
        skill_offset += p.get_skill_level( sk );
    }
    /** @EFFECT_INT increases chance of a placed turret being friendly */
    /** Full-on pets also auto-succeed if we've already succeeded before deactivating it */
    if( ( rng( 0, p.int_cur ) + skill_offset < rng( 0, 2 * ( difficulty * diff_mod ) ) &&
          !it.has_flag( flag_SPAWN_FRIENDLY ) ) || it.has_flag( flag_SPAWN_HOSTILE ) ) {
        if( hostile_msg.empty() ) {
            p.add_msg_if_player( m_bad, _( "The %s scans you and makes angry beeping noises!" ),
                                 newmon.name() );
        } else {
            p.add_msg_if_player( m_bad, "%s", _( hostile_msg ) );
        }
    } else {
        if( friendly_msg.empty() ) {
            p.add_msg_if_player( m_warning, _( "The %s emits an IFF beep as it scans you." ),
                                 newmon.name() );
        } else {
            p.add_msg_if_player( m_warning, "%s", _( friendly_msg ) );
        }
        newmon.friendly = -1;
        if( is_pet ) {
            newmon.add_effect( effect_pet, 1_turns );
        }
    }
    // mark artifical womb as dirty, and convert it
    if( it.has_var( "place_monster_override" ) ) {
        it.convert( itype_id( "embryo_empty" ) );
        it.clear_vars();
        it.faults.emplace( fault_bionic_nonsterile );
    }
    // Transfer label from the item to monster nickname
    if( it.has_var( "item_label" ) ) {
        newmon.unique_name = it.get_var( "item_label" );
    }
    // TODO: add a flag instead of monster id or something?
    if( newmon.type->id == mtype_id( "mon_laserturret" ) && !g->is_in_sunlight( newmon.bub_pos() ) ) {
        p.add_msg_if_player( _( "A flashing LED on the laser turret appears to indicate low light." ) );
    }
    return 1;
}

void firestarter_actor::load( const JsonObject &obj )
{
    moves_cost_fast = obj.get_int( "moves", moves_cost_fast );
    moves_cost_slow = obj.get_int( "moves_slow", moves_cost_fast * 10 );
    need_sunlight = obj.get_bool( "need_sunlight", false );
}

std::unique_ptr<iuse_actor> firestarter_actor::clone() const
{
    return std::make_unique<firestarter_actor>( *this );
}

bool firestarter_actor::prep_firestarter_use( const player &p, tripoint_bub_ms &pos )
{
    // checks for fuel are handled by use and the activity, not here
    if( pos == p.bub_pos() ) {
        if( const std::optional<tripoint_bub_ms> pnt_ = choose_adjacent( _( "Light where?" ) ) ) {
            pos = *pnt_;
        } else {
            return false;
        }
    }
    if( pos == p.bub_pos() ) {
        p.add_msg_if_player( m_info, _( "You would set yourself on fire." ) );
        p.add_msg_if_player( _( "But you're already smokin' hot." ) );
        return false;
    }
    map &here = get_map();
    if( here.get_field( pos, fd_fire ) ) {
        // check if there's already a fire
        p.add_msg_if_player( m_info, _( "There is already a fire." ) );
        return false;
    }
    // Check for a brazier.
    bool has_unactivated_brazier = false;
    for( const item * const &i : here.i_at( pos ) ) {
        if( i->typeId() == itype_brazier ) {
            has_unactivated_brazier = true;
        }
    }
    return !has_unactivated_brazier ||
           query_yn(
               _( "There's a brazier there but you haven't set it up to contain the fire.  Continue?" ) );
}

void firestarter_actor::resolve_firestarter_use( player &p, const tripoint_bub_ms &pos )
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

ret_val<bool> firestarter_actor::can_use( const Character &p, const item &it, bool,
        const tripoint_bub_ms & ) const
{
    if( p.is_underwater() ) {
        return ret_val<bool>::make_failure( _( "You can't do that while underwater." ) );
    }

    if( !( it.has_flag( flag_USE_UPS ) && p.has_charges( itype_UPS, it.ammo_required() ) ) &&
        ( it.ammo_remaining() < it.ammo_required() ) ) {
        return ret_val<bool>::make_failure( _( "This tool doesn't have enough charges." ) );
    }

    if( need_sunlight && light_mod( p.bub_pos() ) <= 0.0f ) {
        return ret_val<bool>::make_failure( _( "You need direct sunlight to light a fire with this." ) );
    }

    return ret_val<bool>::make_success();
}

float firestarter_actor::light_mod( const tripoint_bub_ms &pos ) const
{
    if( !need_sunlight ) {
        return 1.0f;
    }

    const float light_level = g->natural_light_level( pos.z() );
    if( get_weather().weather_id->sun_intensity >= sun_intensity_type::normal &&
        light_level >= 60.0f && weather::is_sheltered( get_map(), pos ) ) {
        return std::pow( light_level / 80.0f, 8 );
    }

    return 0.0f;
}

int firestarter_actor::moves_cost_by_fuel( const tripoint_bub_ms &pos ) const
{
    map &here = get_map();
    if( here.flammable_items_at( pos, 100 ) ) {
        return moves_cost_fast;
    }

    if( here.flammable_items_at( pos, 10 ) ) {
        return ( moves_cost_slow + moves_cost_fast ) / 2;
    }

    return moves_cost_slow;
}

int firestarter_actor::use( player &p, item &it, bool t, const tripoint_bub_ms &spos ) const
{
    if( t ) {
        return 0;
    }

    auto pos = spos;
    float light = light_mod( p.bub_pos() );
    if( !prep_firestarter_use( p, pos ) ) {
        return 0;
    }

    double skill_level = p.get_skill_level( skill_survival );
    /** @EFFECT_SURVIVAL speeds up fire starting */
    float moves_modifier = std::pow( 0.8, std::min( 5.0, skill_level ) );
    const int moves_base = moves_cost_by_fuel( pos );
    const double moves_per_turn = to_moves<double>( 1_turns );
    const int min_moves = std::min<int>(
                              moves_base, std::sqrt( 1 + moves_base / moves_per_turn ) * moves_per_turn );
    const int moves = std::max<int>( min_moves, moves_base * moves_modifier ) / light;
    if( moves > to_moves<int>( 1_minutes ) ) {
        // If more than 1 minute, inform the player
        p.add_msg_if_player( m_info, need_sunlight ?
                             _( "If the current weather holds, it will take around %d minutes to light a fire." ) :
                             _( "At your skill level, it will take around %d minutes to light a fire." ),
                             moves / to_moves<int>( 1_minutes ) );
    } else if( moves < to_moves<int>( 2_turns ) && get_map().is_flammable( pos ) ) {
        // If less than 2 turns, don't start a long action
        resolve_firestarter_use( p, pos );
        p.mod_moves( -moves );
        return it.type->charges_to_use();
    }

    // skill gains are handled by the activity, but stored here in the index field
    const int potential_skill_gain =
        moves_modifier + moves_cost_fast / 100.0 + 2;
    p.assign_activity( ACT_START_FIRE, moves, potential_skill_gain,
                       0, it.tname() );
    p.activity->add_tool( &it );
    p.activity->values.push_back( g->natural_light_level( pos.z() ) );
    p.activity->placement = bub_to_abs( pos );
    // charges to use are handled by the activity
    return 0;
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
