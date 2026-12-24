#include "mondeath.h"

#include "avatar.h"
#include "calendar.h"
#include "catalua.h"
#include "coordinates.h"
#include "creature.h"
#include "game.h"
#include "item/harvest.h"
#include "item.h"
#include "item_group.h"
#include "item/item_stack.h"
#include "itype.h"
#include "math/line.h"
#include "make_static.h"
#include "map/field_type.h"
#include "map/map.h"
#include "mattack_actors.h"
#include "mattack_common.h"
#include "messages.h"
#include "monster.h"
#include "mtype.h"
#include "player.h"
#include "math/point.h"
#include "rng.h"
#include "sounds.h"
#include "utils/string_id.h"
#include "translations.h"
#include "type_id.h"
#include "units.h"
#include "value_ptr.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

static const efftype_id effect_no_ammo( "no_ammo" );
static const efftype_id effect_onfire( "onfire" );
static const efftype_id effect_pacified( "pacified" );

static const species_id ZOMBIE( "ZOMBIE" );

static const enchantment_value_id ench_val_OVERKILL( "OVERKILL" );

namespace
{

/// What `death_function` of a monster can name besides the functions in Lua.
struct shared_death {
    std::string_view id;
    void ( *run )( monster & );
};
constexpr auto shared_deaths = std::to_array<shared_death>(
{
    { .id = "NORMAL", .run = &mdeath::normal },
    { .id = "SPLATTER", .run = &mdeath::splatter },
    { .id = "BROKEN", .run = &mdeath::broken },
} );

auto is_splattered( const monster &z ) -> bool { return std::ranges::contains( z.type->dies, "SPLATTER" ); }

} // namespace

auto mdeath::exists( const std::string &id ) -> bool
{
    return std::ranges::contains( shared_deaths, id, &shared_death::id ) || cata::has_lua_death( id );
}

auto mdeath::run( const std::string &id, monster &z ) -> void
{
    // A mod can replace the shared ones too.
    const auto *const shared = std::ranges::find( shared_deaths, id, &shared_death::id );
    if( shared == shared_deaths.end() || cata::has_lua_death( id ) ) {
        cata::run_lua_death( id, z );
    } else {
        shared->run( z );
    }
}

void mdeath::normal( monster &z )
{
    if( z.no_corpse_quiet ) {
        return;
    }

    if( z.type->in_species( ZOMBIE ) ) {
        sfx::play_variant_sound( "mon_death", "zombie_death", sfx::get_heard_volume( z.bub_pos(), 75 ) );
    }

    if( g->u.sees( z ) ) {
        //Currently it is possible to get multiple messages that a monster died.
        add_msg( m_good, _( "The %s dies!" ), z.name() );
    }

    const int max_hp = std::max( z.get_hp_max(), 1 );
    float overflow_damage = -z.get_hp();
    player *ch = dynamic_cast<player *>( z.get_killer() );
    if( ch ) {
        overflow_damage += ch->bonus_from_enchantments( overflow_damage, ench_val_OVERKILL );
    }
    overflow_damage = std::max( overflow_damage, 0.0f );
    const float corpse_damage = 2.5 * overflow_damage / max_hp;
    const bool pulverized = corpse_damage > 5 && overflow_damage > z.get_hp_max();

    z.bleed(); // leave some blood if we have to

    if( !pulverized ) {
        make_mon_corpse( z, static_cast<int>( std::floor( corpse_damage * itype::damage_scale ) ) );
    }
    // Not twice, if the monster also has it as a death function of its own.
    if( !is_splattered( z ) ) {
        splatter( z );
    }
}

static void scatter_chunks( const itype_id &chunk_name, int chunk_amt, monster &z, int distance,
                            int pile_size = 1 )
{
    // can't have less than one item in a pile or it would cause an infinite loop
    pile_size = std::max( pile_size, 1 );
    // can't have more items in a pile than total items
    pile_size = std::min( chunk_amt, pile_size );
    distance = std::abs( distance );
    map &here = get_map();
    for( int i = 0; i < chunk_amt; i += pile_size ) {
        bool drop_chunks = true;
        tripoint_bub_ms tarp( z.bub_pos() + point_rel_ms( rng( -distance, distance ), rng( -distance,
                              distance ) ) );
        const auto traj = line_to( z.bub_pos(), tarp );
        auto prev_point = z.bub_pos();
        for( size_t j = 0; j < traj.size(); j++ ) {
            tarp = traj[j];

            bool obstructed = false;
            if( here.obstructed_by_vehicle_rotation( prev_point, tarp ) ) {
                if( one_in( 2 ) ) {
                    tarp.x() = prev_point.x();
                } else {
                    tarp.y() = prev_point.y();
                }
                obstructed = true;
            }

            if( one_in( 2 ) && z.bloodType() ) {
                here.add_splatter( z.bloodType(), tarp );
            } else if( z.gibType() ) {
                here.add_splatter( z.gibType(), tarp, rng( 1, j + 1 ) );
            }

            if( here.impassable( tarp ) ) {
                here.bash( tarp, distance );
                if( here.impassable( tarp ) ) {
                    // Target is obstacle, not destroyed by bashing,
                    // stop trajectory in front of it, if this is the first
                    // point (e.g. wall adjacent to monster), don't drop anything on it
                    if( j > 0 ) {
                        tarp = traj[j - 1];
                    } else {
                        drop_chunks = false;
                    }
                    break;
                }
            }
            //Don't lower j until after it's used in bashing
            if( obstructed ) {
                j--;
            }
            prev_point = tarp;
        }
        if( drop_chunks ) {
            here.add_item_or_charges( tarp, item::spawn( chunk_name, calendar::turn, pile_size ) );
        }
    }
}

void mdeath::splatter( monster &z )
{
    map &here = get_map();
    const bool gibbable = !z.type->has_flag( MF_NOGIB );

    const int max_hp = std::max( z.get_hp_max(), 1 );
    const float overflow_damage = std::max( -z.get_hp(), 0 );
    const float corpse_damage = 2.5 * overflow_damage / max_hp;
    // A monster with this as a death function of its own always bursts.
    const auto pulverized = is_splattered( z ) ||
                            ( corpse_damage > 5 && overflow_damage > z.get_hp_max() );

    const field_type_id type_blood = z.bloodType();
    const field_type_id type_gib = z.gibType();

    if( gibbable ) {
        const auto area = here.points_in_radius( z.bub_pos(), 1 );
        int number_of_gibs = std::min( std::floor( corpse_damage ) - 1, 1 + max_hp / 5.0f );

        if( pulverized && z.type->size >= creature_size::medium ) {
            number_of_gibs += rng( 1, 6 );
            sfx::play_variant_sound( "mon_death", "zombie_gibbed", sfx::get_heard_volume( z.bub_pos(), 90 ) );
        }

        for( int i = 0; i < number_of_gibs; ++i ) {
            if( type_blood ) {
                here.add_splatter( type_gib, random_entry( area ), rng( 1, i + 1 ) );
            }
            if( type_gib ) {
                here.add_splatter( type_gib, random_entry( area ) );
            }
        }
    }
    // 1% of the weight of the monster is the base, with overflow damage as a multiplier
    int gibbed_weight = rng( 0, std::round( to_gram( z.get_weight() ) / 100.0 *
                                            ( overflow_damage / max_hp + 1 ) ) );
    const uint64_t z_weight = to_gram( z.get_weight() );
    // limit gibbing to 15%
    gibbed_weight = std::min( static_cast<uint64_t>( gibbed_weight ), z_weight * 15 / 100 );

    if( pulverized && gibbable ) {
        float overflow_ratio = overflow_damage / max_hp + 1;
        int gib_distance = std::round( rng( 2, 4 ) );
        for( const auto &entry : *z.type->harvest ) {
            // only flesh and bones survive.
            if( entry.type == "flesh" || entry.type == "bone" ) {
                // the larger the overflow damage, the less you get
                itype_id item_id( entry.drop );
                const int chunk_amt = entry.mass_ratio / overflow_ratio / 10 * z_weight /
                                      to_gram( item_id->weight );
                scatter_chunks( item_id, chunk_amt, z, gib_distance,
                                chunk_amt / ( gib_distance - 1 ) );
                gibbed_weight -= entry.mass_ratio / overflow_ratio / 20 * z_weight;
            }
        }
        // add corpse with gib flag
        detached_ptr<item> corpse = item::make_corpse( z.type->id, calendar::turn, z.unique_name,
                                    z.get_upgrade_time() );
        // Set corpse to damage that aligns with being pulped
        corpse->set_damage( 4000 );
        corpse->set_flag( STATIC( flag_id( "GIBBED" ) ) );
        if( z.has_effect( effect_no_ammo ) ) {
            corpse->set_var( "no_ammo", "no_ammo" );
        }
        here.add_item_or_charges( z.bub_pos(), std::move( corpse ) );
    }
}

void mdeath::broken( monster &z )
{
    // Bail out if flagged (simulates eyebot flying away)
    if( z.no_corpse_quiet ) {
        return;
    }
    std::string item_id = z.type->id.str();
    if( item_id.starts_with( "mon_" ) ) {
        item_id.erase( 0, 4 );
    }
    // make "broken_manhack", or "broken_eyebot", ...
    item_id.insert( 0, "broken_" );
    detached_ptr<item> broken_mon = item::spawn( item_id, calendar::turn );
    const int max_hp = std::max( z.get_hp_max(), 1 );
    const float overflow_damage = std::max( -z.get_hp(), 0 );
    const float corpse_damage = 2.5 * overflow_damage / max_hp;
    broken_mon->set_damage( static_cast<int>( std::floor( corpse_damage * itype::damage_scale ) ) );
    item &broken_mon_ref = *broken_mon;
    g->m.add_item_or_charges( z.bub_pos(), std::move( broken_mon ) );
    //TODO!: push up these temporaries
    if( z.type->has_flag( MF_DROPS_AMMO ) ) {
        auto processed_ammo_ids = std::set<itype_id> {};
        for( const std::pair<const itype_id, int> &ammo_entry : z.type->starting_ammo ) {
            for( const auto &slot_ammo_id : z.ammo_slot_items( ammo_entry.first ) ) {
                if( processed_ammo_ids.contains( slot_ammo_id ) || z.ammo[slot_ammo_id] <= 0 ) {
                    continue;
                }
                processed_ammo_ids.insert( slot_ammo_id );
                bool spawned = false;
                for( const std::pair<const std::string, mtype_special_attack> &attack : z.type->special_attacks ) {
                    if( attack.second->id == "gun" ) {
                        item &gun = *item::spawn_temporary( dynamic_cast<const gun_actor *>
                                                            ( attack.second.get() )->gun_type );
                        bool same_ammo = false;
                        for( const ammotype &at : gun.ammo_types() ) {
                            if( at == item::spawn_temporary( slot_ammo_id )->ammo_type() ) {
                                same_ammo = true;
                                break;
                            }
                        }
                        const bool uses_mags = !gun.magazine_compatible().empty();
                        if( same_ammo && uses_mags ) {
                            std::vector<detached_ptr<item>> mags;
                            int ammo_count = z.ammo[slot_ammo_id];
                            while( ammo_count > 0 ) {
                                detached_ptr<item> mag = item::spawn( gun.type->magazine_default.find( item::spawn_temporary(
                                        slot_ammo_id )->ammo_type() )->second );
                                mag->ammo_set( slot_ammo_id,
                                               std::min( ammo_count, mag->type->magazine->capacity ) );
                                ammo_count -= mag->type->magazine->capacity;
                                mags.push_back( std::move( mag ) );
                            }
                            g->m.spawn_items( z.bub_pos(), std::move( mags ) );
                            spawned = true;
                            break;
                        }
                    }
                }
                if( !spawned ) {
                    g->m.spawn_item( z.bub_pos(), slot_ammo_id, z.ammo[slot_ammo_id], 1,
                                     calendar::turn );
                }
            }
        }
    }

    // TODO: make mdeath::splatter work for robots
    if( ( broken_mon_ref.damage() >= broken_mon_ref.max_damage() ) && g->u.sees( z.bub_pos() ) ) {
        add_msg( m_good, _( "The %s is destroyed!" ), z.name() );
    } else if( g->u.sees( z.bub_pos() ) ) {
        add_msg( m_good, _( "The %s collapses!" ), z.name() );
    }
}

static std::vector<detached_ptr<item>> butcher_cbm_item( const itype_id &what,
                                    const time_point &birthday, const std::vector<flag_id> &flags,
                                    const std::vector<fault_id> &faults )
{
    detached_ptr<item> something = item::spawn( what, birthday );
    for( const flag_id &flg : flags ) {
        something->set_flag( flg );
    }
    for( const fault_id &flt : faults ) {
        something->faults.emplace( flt );
    }
    std::vector<detached_ptr<item>> ret;
    ret.push_back( std::move( something ) );
    return ret;
}

static std::vector<detached_ptr<item>> butcher_cbm_group( const item_group_id &group,
                                    const time_point &birthday, const std::vector<flag_id> &flags,
                                    const std::vector<fault_id> &faults )
{
    std::vector<detached_ptr<item>> spawned = item_group::items_from( group, birthday );
    for( detached_ptr<item> &it : spawned ) {
        for( const flag_id &flg : flags ) {
            it->set_flag( flg );
        }
        for( const fault_id &flt : faults ) {
            it->faults.emplace( flt );
        }
    }
    return spawned;
}

void make_mon_corpse( monster &z, int damageLvl )
{
    detached_ptr<item> corpse = item::make_corpse( z.type->id, calendar::turn, z.unique_name,
                                z.get_upgrade_time() );
    corpse->set_damage( damageLvl );
    if( z.has_effect( effect_onfire ) ) {
        corpse->burnt += ( z.get_hp_max() / 2 ) * ( damageLvl + 1 );
    }
    if( z.has_effect( effect_pacified ) && z.type->in_species( ZOMBIE ) ) {
        // Pacified corpses have a chance of becoming unpacified when regenerating.
        corpse->set_var( "zlave", one_in( 2 ) ? "zlave" : "mutilated" );
    }
    if( z.has_effect( effect_no_ammo ) ) {
        corpse->set_var( "no_ammo", "no_ammo" );
    }
    if( !z.no_extra_death_drops ) {
        // Pre-gen bionic on death rather than on butcher
        for( const harvest_entry &entry : *z.type->harvest ) {
            if( entry.type == "bionic" || entry.type == "bionic_group" ) {
                std::vector<detached_ptr<item>> contained_bionics =
                                                 entry.type == "bionic"
                                                 ? butcher_cbm_item( itype_id( entry.drop ), calendar::turn, entry.flags, entry.faults )
                                                 : butcher_cbm_group( item_group_id( entry.drop ), calendar::turn, entry.flags, entry.faults );
                for( detached_ptr<item> &it : contained_bionics ) {
                    // Disgusting hack: use components instead of contents to hide stuff
                    corpse->add_component( std::move( it ) );
                }
            }
        }
    }
    for( detached_ptr<item> &it : z.remove_corpse_components() ) {
        corpse->add_component( std::move( it ) );
    }
    get_map().add_item_or_charges( z.bub_pos(), std::move( corpse ) );
}
