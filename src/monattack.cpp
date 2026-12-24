#include "monattack.h"

#include "action_time_scale.h"
#include "avatar.h"
#include "ballistics.h"
#include "bionics.h"
#include "game/bodypart.h"
#include "calendar.h"
#include "character.h"
#include "character_id.h"
#include "character_martial_arts.h"
#include "creature.h"
#include "game/creature_functions.h"
#include "game/damage.h"
#include "debug.h"
#include "dispersion.h"
#include "effect.h"
#include "enums.h"
#include "event/event.h"
#include "event/event_bus.h"
#include "explosion.h"
#include "flag.h"
#include "flat_set.h"
#include "fungal_effects.h"
#include "game.h"
#include "int_id.h"
#include "item.h"
#include "item/item_stack.h"
#include "itype.h"
#include "iuse.h"
#include "iuse_actor.h"
#include "math/line.h"
#include "map/field_type.h"
#include "map/map.h"
#include "map/mapdata.h"
#include "map/utils/map_functions.h"
#include "map_iterator.h"
#include "martialarts.h"
#include "item/material.h"
#include "messages.h"
#include "mondefense.h"
#include "game/monfaction.h"
#include "input.h"
#include "monster.h"
#include "mtype.h"
#include "npc.h"
#include "output.h"
#include "player.h"
#include "math/point.h"
#include "projectile.h"
#include "rng.h"
#include "sounds.h"
#include "speech.h"
#include "utils/string_formatter.h"
#include "math/tileray.h"
#include "translations.h"
#include "type_id.h"
#include "ui.h"
#include "ui_manager.h"
#include "units.h"
#include "value_ptr.h"
#include "weighted_list.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <climits>
#include <cmath>
#include <cstdlib>
#include <list>
#include <map>
#include <memory>
#include <ostream>
#include <set>
#include <string>
#include <utility>
#include <vector>

static const activity_id ACT_RELOAD( "ACT_RELOAD" );

static const ammo_effect_str_id ammo_effect_NO_OVERSHOOT( "NO_OVERSHOOT" );
static const ammo_effect_str_id ammo_effect_APPLY_SAP( "APPLY_SAP" );

static const efftype_id effect_bite( "bite" );
static const efftype_id effect_bleed( "bleed" );
static const efftype_id effect_blind( "blind" );
static const efftype_id effect_boomered( "boomered" );
static const efftype_id effect_corroding( "corroding" );
static const efftype_id effect_countdown( "countdown" );
static const efftype_id effect_dazed( "dazed" );
static const efftype_id effect_deaf( "deaf" );
static const efftype_id effect_downed( "downed" );
static const efftype_id effect_dragging( "dragging" );
static const efftype_id effect_glowing( "glowing" );
static const efftype_id effect_grabbed( "grabbed" );
static const efftype_id effect_grabbing( "grabbing" );
static const efftype_id effect_grown_of_fuse( "grown_of_fuse" );
static const efftype_id effect_has_bag( "has_bag" );
static const efftype_id effect_infected( "infected" );
static const efftype_id effect_monster_disarmed( "monster_disarmed" );
static const efftype_id effect_onfire( "onfire" );
static const efftype_id effect_operating( "operating" );
static const efftype_id effect_paid( "paid" );
static const efftype_id effect_paralyzepoison( "paralyzepoison" );
static const efftype_id effect_pet( "pet" );
static const efftype_id effect_raising( "raising" );
static const efftype_id effect_shrieking( "shrieking" );
static const efftype_id effect_stunned( "stunned" );
static const efftype_id effect_under_op( "under_operation" );

static const itype_id itype_ant_egg( "ant_egg" );
static const itype_id itype_badge_doctor( "badge_doctor" );
static const itype_id itype_bot_c4_hack( "bot_c4_hack" );
static const itype_id itype_bot_flashbang_hack( "bot_flashbang_hack" );
static const itype_id itype_bot_gasbomb_hack( "bot_gasbomb_hack" );
static const itype_id itype_bot_grenade_hack( "bot_grenade_hack" );
static const itype_id itype_bot_mininuke_hack( "bot_mininuke_hack" );
static const itype_id itype_bot_pacification_hack( "bot_pacification_hack" );
static const itype_id itype_e_handcuffs( "e_handcuffs" );

static const skill_id skill_melee( "melee" );
static const skill_id skill_unarmed( "unarmed" );

static const species_id LEECH_PLANT( "LEECH_PLANT" );
static const species_id ZOMBIE( "ZOMBIE" );

static const std::string flag_AUTODOC_COUCH( "AUTODOC_COUCH" );

static const mtype_id mon_ant_acid_larva( "mon_ant_acid_larva" );
static const mtype_id mon_ant_acid_queen( "mon_ant_acid_queen" );
static const mtype_id mon_ant_larva( "mon_ant_larva" );
static const mtype_id mon_defective_robot_nurse( "mon_nursebot_defective" );
static const mtype_id mon_fungaloid_young( "mon_fungaloid_young" );
static const mtype_id mon_headless_dog_thing( "mon_headless_dog_thing" );
static const mtype_id mon_hound_tindalos_afterimage( "mon_hound_tindalos_afterimage" );
static const mtype_id mon_leech_blossom( "mon_leech_blossom" );
static const mtype_id mon_leech_root_drone( "mon_leech_root_drone" );
static const mtype_id mon_leech_root_runner( "mon_leech_root_runner" );
static const mtype_id mon_leech_stalk( "mon_leech_stalk" );
static const mtype_id mon_turret_searchlight( "mon_turret_searchlight" );
static const mtype_id mon_zombie_gasbag_crawler( "mon_zombie_gasbag_crawler" );
static const mtype_id mon_zombie_gasbag_impaler( "mon_zombie_gasbag_impaler" );
static const mtype_id mon_zombie_skeltal_minion( "mon_zombie_skeltal_minion" );

static const bionic_id bio_uncanny_dodge( "bio_uncanny_dodge" );

// shared utility functions
static bool within_visual_range( monster *z, int max_range )
{
    return !( rl_dist( z->bub_pos(), g->u.bub_pos() ) > max_range || !z->sees( g->u ) );
}

static bool within_target_range( const monster *const z, const Creature *const target, int range )
{
    return target != nullptr &&
           rl_dist( z->bub_pos(), target->bub_pos() ) <= range &&
           z->sees( *target );
}

static Creature *sting_get_target( monster *z, float range = 5.0f )
{
    Creature *target = z->attack_target();

    if( target == nullptr ) {
        return nullptr;
    }

    // Can't see/reach target, no attack
    if( !z->sees( *target ) ||
        !g->m.clear_path( z->bub_pos(), target->bub_pos(), range, 1, 100 ) ) {
        return nullptr;
    }

    return rl_dist( z->bub_pos(), target->bub_pos() ) <= range ? target : nullptr;
}

static bool sting_shoot( monster *z, Creature *target, damage_instance &dam, float range )
{
    if( target->uncanny_dodge() ) {
        target->add_msg_if_player( m_bad, _( "The %s shoots a dart but you dodge it." ),
                                   z->name() );
        return false;
    }

    projectile proj;
    proj.speed = 10;
    proj.range = range;
    proj.impact.add( dam );
    proj.add_effect( ammo_effect_NO_OVERSHOOT );

    dealt_projectile_attack atk = projectile_attack( proj, z->bub_pos(), target->bub_pos(),
                                  dispersion_sources{ 500 }, z );
    if( atk.dealt_dam.total_damage() > 0 ) {
        target->add_msg_if_player( m_bad, _( "The %s shoots a dart into you!" ), z->name() );
        return true;
    } else {
        if( atk.missed_by == 1 ) {
            target->add_msg_if_player( m_good,
                                       _( "The %s shoots a dart at you, but misses!" ),
                                       z->name() );
        } else {
            target->add_msg_if_player( m_good,
                                       _( "The %s shoots a dart but it bounces off your armor." ),
                                       z->name() );
        }
        return false;
    }
}

auto mattack::is_disarmed( const monster &z ) -> bool
{
    return z.type->monster_weapon && z.has_effect( effect_monster_disarmed );
}

auto mattack::is_adjacent( const monster *z, const Creature *target,
                           const bool allow_zlev ) -> bool
{
    if( target == nullptr ) {
        return false;
    }

    if( rl_dist( z->bub_pos(), target->bub_pos() ) != 1 ) {
        return false;
    }

    if( !z->can_squeeze_to( target->bub_pos() ) ) {
        return false;
    }

    if( z->bub_pos().z() == target->bub_pos().z() ) {
        return true;
    }

    if( !allow_zlev ) {
        return false;
    }

    // The square above must have no floor (currently only open air).
    // The square below must have no ceiling (i.e. be outside).
    const bool target_above = target->bub_pos().z() > z->bub_pos().z();
    const auto &up   = target_above ? target->bub_pos() : z->bub_pos();
    const auto &down = target_above ? z->bub_pos() : target->bub_pos();
    return g->m.ter( up ) == t_open_air && g->m.is_outside( down );
}

namespace
{
constexpr auto shriek_stun_hearing_protection_threshold = 40;

auto has_shriek_stun_hearing_protection( const Creature &target ) -> bool
{
    if( target.is_immune_effect( effect_deaf ) ) {
        return true;
    }

    const auto *const character = target.as_character();
    return character != nullptr && character->get_char_hearing_protection() +
           character->get_char_hearing_protection( true ) >= shriek_stun_hearing_protection_threshold;
}

} // namespace

bool mattack::none( monster * )
{
    return true;
}

bool mattack::eat_crop( monster *z )
{
    for( const auto &p : g->m.points_in_radius( z->bub_pos(), 1 ) ) {
        if( g->m.has_flag( "PLANT", p ) && one_in( 4 ) ) {
            g->m.furn_set( p, furn_str_id( g->m.furn( p )->plant->base ) );
            g->m.i_clear( p );
            return true;
        }
    }
    return true;
}

bool mattack::eat_food( monster *z )
{
    for( const auto &p : g->m.points_in_radius( z->bub_pos(), 1 ) ) {
        //Protect crop seeds from carnivores, give omnivores eat_crop special also
        if( g->m.has_flag( "PLANT", p ) ) {
            continue;
        }
        // Don't snap up food RIGHT under the player's nose.
        if( z->friendly && rl_dist( g->u.bub_pos(), p ) <= 2 ) {
            continue;
        }
        auto items = g->m.i_at( p );
        for( auto &item : items ) {
            //Fun limit prevents scavengers from eating feces
            if( !item->is_food() || item->get_comestible_fun() < -20 ) {
                continue;
            }
            //Don't eat own eggs
            if( z->type->baby_egg != item->type->get_id() ) {
                int consumed = 1;
                if( item->count_by_charges() ) {
                    g->m.use_charges( p, 0, item->type->get_id(), consumed );
                } else {
                    g->m.use_amount( p, 0, item->type->get_id(), consumed );
                }
                return true;
            }
        }
    }
    return true;
}

bool mattack::antqueen( monster *z )
{
    std::vector<tripoint_bub_ms> egg_points;
    std::vector<monster *> ants;
    // Count up all adjacent tiles the contain at least one egg.
    for( const auto &dest : g->m.points_in_radius( z->bub_pos(), 2 ) ) {
        if( g->m.impassable( dest ) ) {
            continue;
        }

        if( monster *const mon = g->critter_at<monster>( dest ) ) {
            if( mon->type->default_faction == mfaction_id( "ant" ) && mon->type->upgrades ) {
                ants.push_back( mon );
            }

            continue;
        }

        if( g->is_empty( dest ) && g->m.has_items( dest ) ) {
            for( auto &i : g->m.i_at( dest ) ) {
                if( i->typeId() == itype_ant_egg ) {
                    egg_points.push_back( dest );
                    // Done looking at this tile
                    break;
                }
            }
        }
    }

    if( !ants.empty() ) {
        // It takes a while
        z->moves -= 100;
        monster *ant = random_entry( ants );
        if( g->u.sees( *z ) && g->u.sees( *ant ) ) {
            add_msg( m_warning, _( "The %1$s feeds an %2$s and it grows!" ), z->name(),
                     ant->name() );
        }
        ant->poly( ant->type->upgrade_into );
    } else if( egg_points.empty() ) {
        // There's no eggs nearby--lay one.
        if( g->u.sees( *z ) ) {
            add_msg( _( "The %s lays an egg!" ), z->name() );
        }
        g->m.spawn_item( z->bub_pos(), "ant_egg", 1, 0, calendar::turn );
    } else {
        // There are eggs nearby.  Let's hatch some.
        // It takes a while
        z->moves -= 20 * egg_points.size();
        if( g->u.sees( *z ) ) {
            add_msg( m_warning, _( "The %s tends nearby eggs, and they hatch!" ), z->name() );
        }
        for( const tripoint_bub_ms &egg_pos : egg_points ) {
            map_stack items = g->m.i_at( egg_pos );
            for( map_stack::iterator it = items.begin(); it != items.end(); ) {
                if( ( *it )->typeId() != itype_ant_egg ) {
                    ++it;
                    continue;
                }
                const mtype_id &mt = z->type->id == mon_ant_acid_queen ? mon_ant_acid_larva : mon_ant_larva;
                // Max one hatch per tile
                if( monster *const mon = g->place_critter_at( mt, egg_pos ) ) {
                    mon->make_ally( *z );
                    it = items.erase( it );
                    break;
                }
            }
        }
    }

    return true;
}

bool mattack::shriek_stun( monster *z )
{
    if( !z->can_act() || !z->has_effect( effect_shrieking ) ) {
        return false;
    }

    Creature *target = z->attack_target();
    if( target == nullptr ) {
        return false;
    }

    int dist = rl_dist( z->bub_pos(), target->bub_pos() );
    // Currently the cone is 2D, so don't use it for 3D attacks
    if( dist > 7 ||
        z->bub_pos().z() != target->bub_pos().z() ||
        !z->sees( *target ) ) {
        return false;
    }

    units::angle target_angle = coord_to_angle( z->bub_pos(), target->bub_pos() );
    units::angle cone_angle = 20_degrees;
    map &here = get_map();
    for( const tripoint_bub_ms &cone : here.points_in_radius( z->bub_pos(), 4 ) ) {
        units::angle tile_angle = coord_to_angle( z->bub_pos(), cone );
        units::angle diff = units::fabs( target_angle - tile_angle );
        // Skip the target, because it's outside cone or it's the source
        if( diff + cone_angle > 360_degrees || diff > cone_angle || cone == z->bub_pos() ) {
            continue;
        }
        // Affect the target
        // Small bash to every square, silent to not flood message box
        here.bash( cone, 4, true );

        // If a monster is there, chance for stun
        Creature *target = g->critter_at( cone );
        if( target == nullptr ) {
            continue;
        }
        if( one_in( dist / 2 ) && !has_shriek_stun_hearing_protection( *target ) ) {
            target->add_effect( effect_dazed, rng( 1_minutes, 2_minutes ), bodypart_str_id::NULL_ID(),
                                rng( 1, ( 15 - dist ) / 3 ) );
        }

    }

    return true;
}

bool mattack::acid( monster *z )
{
    if( !z->can_act() ) {
        return false;
    }

    Creature *target = z->attack_target();
    if( target == nullptr ) {
        return false;
    }

    // Can't see/reach target, no attack
    if( !z->sees( *target ) ||
        !g->m.clear_path( z->bub_pos(), target->bub_pos(), 10, 1, 100 ) ) {
        return false;
    }
    // It takes a while
    z->moves -= 300;
    sound_event se;
    se.origin = z->bub_pos();
    se.volume = 60;
    se.category = sounds::sound_t::combat;
    se.description = _( "a spitting noise." );
    se.from_monster = true;
    se.monfaction = z->faction.id();
    se.id = "misc";
    se.variant = "spitting";
    sounds::sound( se );

    projectile proj;
    proj.speed = 10;
    // Mostly just for momentum
    proj.impact.add_damage( DT_ACID, 5 );
    proj.range = 10;
    proj.add_effect( ammo_effect_NO_OVERSHOOT );
    auto dealt = projectile_attack( proj, z->bub_pos(), target->bub_pos(), dispersion_sources{ 5400 },
                                    z );
    const tripoint_bub_ms &hitp = dealt.end_point;
    const Creature *hit_critter = dealt.hit_critter;
    if( hit_critter == nullptr && g->m.hit_with_acid( hitp ) && g->u.sees( hitp ) ) {
        add_msg( _( "A glob of acid hits the %s!" ),
                 g->m.tername( hitp ) );
        if( g->m.impassable( hitp ) ) {
            // TODO: Allow it to spill on the side it hit from
            return true;
        }
    }

    for( int i = -3; i <= 3; i++ ) {
        for( int j = -3; j <= 3; j++ ) {
            auto dest = hitp + tripoint( i, j, 0 );
            if( g->m.passable( dest ) &&
                g->m.clear_path( dest, hitp, 6, 1, 100 ) &&
                ( ( one_in( std::abs( j ) ) && one_in( std::abs( i ) ) ) || ( i == 0 && j == 0 ) ) ) {
                g->m.add_field( dest, fd_acid, 2 );
            }
        }
    }

    return true;
}

bool mattack::acid_barf( monster *z )
{
    if( !z->can_act() ) {
        return false;
    }

    // Let it be used on non-player creatures
    Creature *target = z->attack_target();
    if( target == nullptr || !is_adjacent( z, target, false ) ) {
        return false;
    }

    z->moves -= 80;
    // Make sure it happens before uncanny dodge
    g->m.add_field( target->bub_pos(), fd_acid, 1 );
    bool uncanny = target->uncanny_dodge();
    // Can we dodge the attack? Uses player dodge function % chance (melee.cpp)
    if( uncanny || dodge_check( z, target ) ) {
        auto msg_type = target == &g->u ? m_warning : m_info;
        target->add_msg_player_or_npc( msg_type,
                                       _( "The %s barfs acid at you, but you dodge!" ),
                                       _( "The %s barfs acid at <npcname>, but they dodge!" ),
                                       z->name() );
        if( !uncanny ) {
            target->on_dodge( z, z->type->melee_skill * 2 );
        }

        return true;
    }

    bodypart_str_id hit = target->get_random_body_part().id();
    int dam = rng( 5, 12 );
    dam = target->deal_damage( z, hit.id(), damage_instance( DT_ACID,
                               dam ) ).total_damage();
    target->add_env_effect( effect_corroding, hit, 5, time_duration::from_turns( dam / 2 + 5 ), hit );

    if( dam > 0 ) {
        auto msg_type = target == &g->u ? m_bad : m_info;
        target->add_msg_player_or_npc( msg_type,
                                       //~ 1$s is monster name, 2$s bodypart in accusative
                                       _( "The %1$s barfs acid on your %2$s for %3$d damage!" ),
                                       //~ 1$s is monster name, 2$s bodypart in accusative
                                       _( "The %1$s barfs acid on <npcname>'s %2$s for %3$d damage!" ),
                                       z->name(),
                                       body_part_name_accusative( hit ),
                                       dam );

        if( hit == body_part_eyes ) {
            target->add_env_effect( effect_blind, body_part_eyes, 3, 1_minutes );
        }
    } else {
        target->add_msg_player_or_npc(
            _( "The %1$s barfs acid on your %2$s, but it washes off the armor!" ),
            _( "The %1$s barfs acid on <npcname>'s %2$s, but it washes off the armor!" ),
            z->name(),
            body_part_name_accusative( hit ) );
    }

    target->on_hit( z, hit );

    return true;
}

bool mattack::shockstorm( monster *z )
{
    if( !z->can_act() ) {
        return false;
    }
    if( z->type->monster_weapon && z->has_effect( effect_monster_disarmed ) ) {
        return false;
    }

    Creature *target = z->attack_target();
    if( target == nullptr ) {
        return false;
    }

    bool seen = g->u.sees( *z );
    // Can't see/reach target, no attack
    if( !z->sees( *target ) ||
        !g->m.clear_path( z->bub_pos(), target->bub_pos(), 12, 1, 100 ) ) {
        return false;
    }

    // It takes a while
    z->moves -= 50;

    if( seen ) {
        auto msg_type = target == &g->u ? m_bad : m_neutral;
        add_msg( msg_type, _( "A bolt of electricity arcs towards %s!" ), target->disp_name() );
    }
    if( !g->u.is_deaf() ) {
        sfx::play_variant_sound( "fire_gun", "bio_lightning", sfx::get_heard_volume( z->bub_pos(), 95 ),
                                 true );
    }
    tripoint_bub_ms tarp( target->bub_pos().x() + rng( -1, 1 ) + rng( -1, 1 ),
                          target->bub_pos().y() + rng( -1, 1 ) + rng( -1, 1 ),
                          target->bub_pos().z() );
    std::vector<tripoint_bub_ms> bolt = line_to( z->bub_pos(), tarp, 0, 0 );
    // Fill the LOS with electricity
    for( auto &i : bolt ) {
        if( !one_in( 4 ) ) {
            g->m.add_field( i, fd_electricity, rng( 1, 3 ) );
        }
    }
    // 5x5 cloud of electricity at the square hit
    for( const auto &dest : g->m.points_in_radius( tarp, 2 ) ) {
        if( !one_in( 4 ) ) {
            g->m.add_field( dest, fd_electricity, rng( 1, 3 ) );
        }
    }

    return true;
}

bool mattack::shocking_reveal( monster *z )
{
    shockstorm( z );
    return true;
}

auto mattack::pull_metal_weapon_success_chance( const int base_success, const int distance ) -> int
{
    // Approximate magnetic force falloff: close pulls keep the old chance, then weaken by
    // distance squared.
    constexpr auto unattenuated_distance = 2;
    const auto effective_distance = std::max( distance, unattenuated_distance );
    return std::clamp( base_success * unattenuated_distance * unattenuated_distance /
                       ( effective_distance * effective_distance ), 0, 100 );
}

bool mattack::pull_metal_weapon( monster *z )
{
    ////////////////////////////////////////////////////////////////////////////////////////////////
    // Constants and Configuration

    // max distance that "pull_metal_weapon" can be applied to the target.
    constexpr auto max_distance = 12;

    // attack movement costs
    constexpr int att_cost_pull = 150;

    // minimum str to resist "pull_metal_weapon"
    constexpr int min_str = 4;

    Creature *target = z->attack_target();
    if( target == nullptr ) {
        return false;
    }

    // Can't see/reach target, no attack
    if( !z->sees( *target ) || !map_funcs::physical_clear_path( {
    .m = g->m,
    .from = z->bub_pos(),
        .to = target->bub_pos(),
        .range = max_distance,
        .cost_min = 1,
        .cost_max = 100,
    } ) ) {
        return false;
    }
    player *foe = dynamic_cast< player * >( target );
    if( foe != nullptr ) {
        const item &weapon = foe->primary_weapon();
        // Wielded steel or iron items except for built-in things like bionic claws or monomolecular blade
        if( !weapon.has_flag( flag_NO_UNWIELD ) &&
            ( weapon.made_of( material_id( "iron" ) ) ||
              weapon.made_of( material_id( "hardsteel" ) ) ||
              weapon.made_of( material_id( "steel" ) ) ||
              weapon.made_of( material_id( "budget_steel" ) ) ) ) {
            int wp_skill = foe->get_skill_level( skill_melee );
            // It takes a while
            z->moves -= att_cost_pull;
            int success = 100;
            ///\EFFECT_STR increases resistance to pull_metal_weapon special attack
            if( foe->str_cur > min_str ) {
                ///\EFFECT_MELEE increases resistance to pull_metal_weapon special attack
                success = std::max( 100 - ( 6 * ( foe->str_cur - 6 ) ) - ( 6 * wp_skill ), 0 );
            }
            success = pull_metal_weapon_success_chance( success,
                      rl_dist( z->bub_pos(), target->bub_pos() ) );
            auto m_type = foe == &g->u ? m_bad : m_neutral;
            if( rng( 1, 100 ) <= success ) {
                target->add_msg_player_or_npc( m_type, _( "%s is pulled away from your hands!" ),
                                               _( "%s is pulled away from <npcname>'s hands!" ), weapon.tname() );
                z->add_item( foe->remove_primary_weapon() );
                if( foe->has_activity( ACT_RELOAD ) ) {
                    foe->cancel_activity();
                }
                if( target->is_avatar() ) {
                    popup( _( "%s is pulled away from your hands!" ), weapon.tname() );
                } else if( target->is_npc() && target->as_npc()->is_following() ) {
                    popup( _( "%1$s is pulled away from %2$s's hands!" ),
                           weapon.tname(),
                           target->as_npc()->get_name() );
                }
            } else {
                target->add_msg_player_or_npc( m_type,
                                               _( "The %s unsuccessfully attempts to pull your weapon away." ),
                                               _( "The %s unsuccessfully attempts to pull <npcname>'s weapon away." ), z->name() );
            }
        }
    }

    return true;
}

bool mattack::boomer( monster *z )
{
    if( !z->can_act() ) {
        return false;
    }

    Creature *target = z->attack_target();
    if( target == nullptr || rl_dist( z->bub_pos(), target->bub_pos() ) > 3 || !z->sees( *target ) ) {
        return false;
    }

    map &here = get_map();

    std::vector<tripoint_bub_ms> line = here.find_clear_path( z->bub_pos(), target->bub_pos() );
    // It takes a while
    z->moves -= 250;
    bool u_see = g->u.sees( *z );
    if( u_see ) {
        add_msg( m_warning, _( "The %s spews bile!" ), z->name() );
    }
    auto prev_point = z->bub_pos();
    bool obstructed = false;
    for( auto &i : line ) {
        if( here.obstructed_by_vehicle_rotation( prev_point, i ) ) {
            if( one_in( 2 ) ) {
                i.x() = prev_point.x();
            } else {
                i.y() = prev_point.y();
            }
            obstructed = true;
        }

        here.add_field( i, fd_bile, 1 );

        // If bile hit a solid tile, return.
        if( obstructed || here.impassable( i ) ) {
            here.add_field( i, fd_bile, 3 );
            if( g->u.sees( i ) ) {
                add_msg( _( "Bile splatters on the %s!" ),
                         here.tername( i ) );
            }
            return true;
        }
        prev_point = i;
    }
    if( !target->uncanny_dodge() ) {
        ///\EFFECT_DODGE increases chance to avoid boomer effect
        if( rng( 0, 10 ) > target->get_dodge() || one_in( target->get_dodge() ) ) {
            target->add_env_effect( effect_boomered, body_part_eyes, 3, 12_turns );
        } else if( u_see ) {
            target->add_msg_player_or_npc( _( "You dodge it!" ),
                                           _( "<npcname> dodges it!" ) );
        }
        target->on_dodge( z, 5 );
    }

    return true;
}

bool mattack::boomer_glow( monster *z )
{
    if( !z->can_act() ) {
        return false;
    }

    Creature *target = z->attack_target();
    if( target == nullptr || rl_dist( z->bub_pos(), target->bub_pos() ) > 3 || !z->sees( *target ) ) {
        return false;
    }

    map &here = get_map();

    std::vector<tripoint_bub_ms> line = here.find_clear_path( z->bub_pos(), target->bub_pos() );
    // It takes a while
    z->moves -= 250;
    bool u_see = g->u.sees( *z );
    if( u_see ) {
        add_msg( m_warning, _( "The %s spews bile!" ), z->name() );
    }
    auto prev_point = z->bub_pos();
    bool obstructed = false;
    for( auto &i : line ) {
        if( here.obstructed_by_vehicle_rotation( prev_point, i ) ) {
            if( one_in( 2 ) ) {
                i.x() = prev_point.x();
            } else {
                i.y() = prev_point.y();
            }
            obstructed = true;
        }
        here.add_field( i, fd_bile, 1 );
        if( obstructed || here.impassable( i ) ) {
            here.add_field( i, fd_bile, 3 );
            if( g->u.sees( i ) ) {
                add_msg( _( "Bile splatters on the %s!" ), here.tername( i ) );
            }
            return true;
        }
        prev_point = i;
    }
    if( !target->uncanny_dodge() ) {
        ///\EFFECT_DODGE increases chance to avoid glowing boomer effect
        if( rng( 0, 10 ) > target->get_dodge() || one_in( target->get_dodge() ) ) {
            target->add_env_effect( effect_boomered, body_part_eyes, 5, 25_turns );
            target->on_dodge( z, 5 );
            for( int i = 0; i < rng( 2, 4 ); i++ ) {
                bodypart_str_id bp = random_body_part();
                target->add_env_effect( effect_glowing, bp, 4, 4_minutes );
                if( target->has_effect( effect_glowing ) ) {
                    break;
                }
            }
        } else {
            target->add_msg_player_or_npc( _( "You dodge it!" ),
                                           _( "<npcname> dodges it!" ) );
        }
    }

    return true;
}

bool mattack::resurrect( monster *z )
{
    // Chance to recover some of our missing speed (yes this will regain
    // loses from being revived ourselves as well).
    // Multiplying by (current base speed / max speed) means that the
    // rate of speed regaining is unaffected by what our current speed is, i.e.
    // we will regain the same amount per minute at speed 50 as speed 200.
    if( one_in( static_cast<int>( 15 * static_cast<double>( z->get_speed_base() ) / static_cast<double>
                                  ( z->type->speed ) ) ) ) {
        // Restore 10% of our current speed, capping at our type maximum
        z->set_speed_base( std::min( z->type->speed,
                                     static_cast<int>( z->get_speed_base() + .1 * z->type->speed ) ) );
    }

    int raising_level = 0;
    if( z->has_effect( effect_raising ) ) {
        raising_level = z->get_effect_int( effect_raising ) * 40;
    }

    bool sees_necromancer = g->u.sees( *z );
    std::vector<std::pair<tripoint_bub_ms, item *>> corpses;
    // Find all corpses that we can see within 10 tiles.
    int range = 10;
    bool found_eligible_corpse = false;
    int lowest_raise_score = INT_MAX;
    for( const tripoint_bub_ms &p : g->m.points_in_radius( z->bub_pos(), range ) ) {
        if( !g->is_empty( p ) || g->m.get_field_intensity( p, fd_fire ) > 1 ||
            !g->m.sees( z->bub_pos(), p, -1 ) ) {
            continue;
        }

        for( auto &i : g->m.i_at( p ) ) {
            const mtype *mt = i->get_mtype();
            if( !( i->is_corpse() && i->can_revive() && i->is_active() && mt->has_flag( MF_REVIVES ) &&
                   mt->in_species( ZOMBIE ) && !mt->has_flag( MF_NO_NECRO ) ) ) {
                continue;
            }

            found_eligible_corpse = true;
            if( raising_level == 0 ) {
                // Since we have a target, start charging to raise it.
                if( sees_necromancer ) {
                    add_msg( m_info, _( "The %s throws its arms wide." ), z->name() );
                }
                while( z->moves >= 0 ) {
                    z->add_effect( effect_raising, 1_minutes );
                    z->moves -= 100;
                }
                return false;
            }
            int raise_score = ( i->damage_level( 4 ) + 1 ) * mt->hp + i->burnt;
            lowest_raise_score = std::min( lowest_raise_score, raise_score );
            if( raise_score <= raising_level ) {
                corpses.emplace_back( p, i );
            }
        }
    }

    if( corpses.empty() ) { // No nearby corpses
        if( found_eligible_corpse ) {
            // There was a corpse, but we haven't charged enough.
            if( sees_necromancer && x_in_y( 1, std::sqrt( lowest_raise_score / 30.0 ) ) ) {
                add_msg( m_info, _( "The %s gesticulates wildly." ), z->name() );
            }
            while( z->moves >= 0 ) {
                z->add_effect( effect_raising, 1_minutes );
                z->moves -= 100;
                return false;
            }
        } else if( raising_level != 0 ) {
            z->remove_effect( effect_raising );
        }
        // Check to see if there are any nearby living zombies to see if we should get angry
        const bool allies = g->get_creature_if( [&]( const Creature & critter ) {
            const monster *const zed = dynamic_cast<const monster *>( &critter );
            return zed && zed != z && zed->type->has_flag( MF_REVIVES ) && zed->type->in_species( ZOMBIE ) &&
                   z->attitude_to( *zed ) == Attitude::A_FRIENDLY  &&
                   within_target_range( z, zed, 10 );
        } );
        if( !allies ) {
            // Nobody around who we could revive, get angry
            z->anger = 100;
        } else {
            // Someone is around who might die and we could revive,
            // calm down.
            z->anger = 5;
        }
        return false;
    } else {
        // We're reviving someone/could revive someone, calm down.
        z->anger = 5;
    }

    if( z->get_speed_base() <= z->type->speed / 2 ) {
        // We can only resurrect so many times in a time period
        // and we're currently out
        return false;
    }

    std::pair<tripoint_bub_ms, item *> raised = random_entry( corpses );
    // To appease static analysis
    assert( raised.second );
    // NOLINTNEXTLINE(clang-analyzer-core.CallAndMessage)
    float corpse_damage = raised.second->damage_level( 4 );
    // Did we successfully raise something?
    if( g->revive_corpse( raised.first, *raised.second ) ) {
        g->m.i_rem( raised.first, raised.second );
        if( sees_necromancer ) {
            add_msg( m_info, _( "The %s gestures at a nearby corpse." ), z->name() );
        }
        z->remove_effect( effect_raising );
        // Takes one turn
        z->moves -= z->type->speed;
        // Penalize speed by between 10% and 50% based on how damaged the corpse is.
        float speed_penalty = 0.1 + ( corpse_damage * 0.1 );
        z->set_speed_base( z->get_speed_base() - speed_penalty * z->type->speed );
        monster *const zed = g->critter_at<monster>( raised.first );
        if( !zed ) {
            debugmsg( "Misplaced or failed to revive a zombie corpse" );
            return true;
        }

        zed->make_ally( *z );
        if( g->u.sees( *zed ) ) {
            add_msg( m_warning, _( "A nearby %s rises from the dead!" ), zed->name() );
        } else if( sees_necromancer ) {
            // We saw the necromancer but not the revival
            add_msg( m_info, _( "But nothing seems to happen." ) );
        }
    }

    return true;
}

void mattack::smash_specific( monster *z, Creature *target )
{
    if( target == nullptr || !is_adjacent( z, target, false ) ) {
        return;
    }
    if( z->has_flag( MF_RIDEABLE_MECH ) ) {
        z->use_mech_power( -5 );
    }
    z->set_goal( target->bub_pos() );
    smash( z );
}

bool mattack::smash( monster *z )
{
    if( !z->can_act() ) {
        return false;
    }

    Creature *target = z->attack_target();
    if( target == nullptr || !is_adjacent( z, target, false ) ) {
        return false;
    }

    //Don't try to smash immobile targets
    if( target->has_flag( MF_IMMOBILE ) ) {
        return false;
    }

    // Costs lots of moves to give you a little bit of a chance to get away.
    z->moves -= 400;

    if( target->uncanny_dodge() ) {
        return true;
    }

    // Can we dodge the attack? Uses player dodge function % chance (melee.cpp)
    if( dodge_check( z, target ) ) {
        target->add_msg_player_or_npc( _( "The %s takes a powerful swing at you, but you dodge it!" ),
                                       _( "The %s takes a powerful swing at <npcname>, who dodges it!" ),
                                       z->name() );
        target->on_dodge( z, z->type->melee_skill * 2 );
        return true;
    }

    target->add_msg_player_or_npc( _( "A blow from %1$s sends %2$s flying!" ),
                                   _( "A blow from %s sends <npcname> flying!" ),
                                   z->disp_name(), target->disp_name() );
    // TODO: Make this parabolic
    g->fling_creature( target, coord_to_angle( z->bub_pos(), target->bub_pos() ),
                       z->type->melee_sides * z->type->melee_dice * 3 );

    return true;
}

//--------------------------------------------------------------------------------------------------
// TODO: move elsewhere
//--------------------------------------------------------------------------------------------------

//--------------------------------------------------------------------------------------------------
/**
 * Find empty spaces around origin within a radius of N.
 *
 * @returns a pair with first  = array<tripoint, area>; area = (2*N + 1)^2.
 *                      second = the number of empty spaces found.
 */
template <size_t N = 1>
std::pair < std::array < tripoint_bub_ms, ( 2 * N + 1 ) * ( 2 * N + 1 ) >, size_t >
find_empty_neighbors( const tripoint_bub_ms &origin )
{
    constexpr auto r = static_cast<int>( N );

    std::pair < std::array < tripoint_bub_ms, ( 2 * N + 1 )*( 2 * N + 1 ) >, size_t > result;

    for( const tripoint_bub_ms &tmp : g->m.points_in_radius( origin, r ) ) {
        if( g->is_empty( tmp ) ) {
            result.first[result.second++] = tmp;
        }
    }

    return result;
}

//--------------------------------------------------------------------------------------------------
/**
 * Find empty spaces around a creature within a radius of N.
 *
 * @see find_empty_neighbors
 */
template <size_t N = 1>
std::pair < std::array < tripoint_bub_ms, ( 2 * N + 1 ) * ( 2 * N + 1 ) >, size_t >
find_empty_neighbors( const Creature &c )
{
    return find_empty_neighbors<N>( c.bub_pos() );
}

//--------------------------------------------------------------------------------------------------
/**
 * Get a size_t value in the closed interval [0, size]; a convenience to avoid messy casting.
  */
static size_t get_random_index( const size_t size )
{
    return static_cast<size_t>( rng( 0, static_cast<int>( size - 1 ) ) );
}

//--------------------------------------------------------------------------------------------------
/**
 * Get a size_t value in the closed interval [0, c.size() - 1]; a convenience to avoid messy casting.
 */
template <typename Container>
size_t get_random_index( const Container &c )
{
    return get_random_index( c.size() );
}

bool mattack::spit_sap( monster *z )
{
    if( !z->can_act() ) {
        return false;
    }

    Creature *target = z->attack_target();
    if( target == nullptr ||
        rl_dist( z->bub_pos(), target->bub_pos() ) > 12 ||
        !z->sees( *target ) ) {
        return false;
    }

    z->moves -= 150;

    projectile proj;
    proj.speed = 10;
    proj.range = 12;
    proj.add_effect( ammo_effect_APPLY_SAP );
    proj.impact.add_damage( DT_ACID, rng( 5, 10 ) );
    projectile_attack( proj, z->bub_pos(), target->bub_pos(), dispersion_sources{ 150 }, z );

    return true;
}

bool mattack::fungus( monster *z )
{
    // TODO: Infect NPCs?
    // It takes a while
    z->moves -= 200;

    //~ the sound of a fungus releasing spores
    sound_event se;
    se.origin = z->bub_pos();
    se.volume = 60;
    se.category = sounds::sound_t::combat;
    se.description = _( "Pouf!" );
    se.from_monster = true;
    se.monfaction = z->faction.id();
    se.id = "misc";
    se.variant = "puff";
    sounds::sound( se );
    if( g->u.sees( *z ) ) {
        add_msg( m_warning, _( "Spores are released from the %s!" ), z->name() );
    }

    bool on_fungus = g->m.has_flag_ter( "FUNGUS", z->bub_pos() );
    int radius = one_in( 4 ) ? 2 : 1;
    double spore_chance = ( on_fungus ? 0.5f : 0.2f ) / ( ( radius + 1 ) * ( radius + 1 ) );
    fungal_effects fe( *g, g->m );
    for( const tripoint_bub_ms &sporep : g->m.points_in_radius( z->bub_pos(), radius ) ) {
        if( sporep == z->bub_pos() ) {
            continue;
        }
        const int dist = rl_dist( z->bub_pos(), sporep );
        if( !one_in( dist ) ||
            g->m.impassable( sporep ) ||
            ( dist > 1 && !g->m.clear_path( z->bub_pos(), sporep, 2, 1, 10 ) ) ) {
            continue;
        }

        fe.fungalize( sporep, z, spore_chance );
    }

    return true;
}

bool mattack::fungus_advanced( monster *z )
{
    // TODO: Infect NPCs?
    // It takes a while
    z->moves -= 200;

    //~ the sound of a fungus releasing spores
    sound_event se;
    se.origin = z->bub_pos();
    se.volume = 60;
    se.category = sounds::sound_t::combat;
    se.description = _( "Pouf!" );
    se.from_monster = true;
    se.monfaction = z->faction.id();
    se.id = "misc";
    se.variant = "puff";
    sounds::sound( se );
    if( g->u.sees( *z ) ) {
        add_msg( m_warning, _( "Spores are released from the %s!" ), z->name() );
    }

    // Calculating spore spawn chance
    int radius = one_in( 4 ) ? 2 : 1;
    double spore_chance = fungal_opt.spore_chance;
    double creatures_threshold = static_cast<float>( fungal_opt.advanced_creatures_threshold );
    int creatures_nearby = static_cast<int>( g->num_creatures() );
    if( creatures_nearby > fungal_opt.advanced_creatures_threshold ) {
        // Number of creatures in the bubble and the resulting average number of spores per "Pouf!"
        // (assuming that spore_chance is 0.25 and creatures_threshold is 25:
        // 0-25: 2
        // 50  : 0.5
        // 75  : 0.22
        // 100 : 0.125
        // Assuming all creatures in the bubble were fungaloids (unlikely), the average number of spores per generation:
        // 25  : 50
        // 50  : 25
        // 75  : 17
        // 100 : 13
        spore_chance *= ( creatures_threshold / creatures_nearby ) *
                        ( creatures_threshold /
                          creatures_nearby );
    }
    if( radius == 2 ) {
        const double old_area = ( ( 2 * radius + 1 ) * ( 2 * radius + 1 ) ) - 1;
        radius++;
        const double new_area = ( ( 2 * radius + 1 ) * ( 2 * radius + 1 ) ) - 1;
        spore_chance *= old_area / new_area;
    }

    // Applying spore launch in certain radius
    fungal_effects fe( *g, g->m );
    for( const tripoint_bub_ms &sporep : g->m.points_in_radius( z->bub_pos(), radius ) ) {
        if( sporep == z->bub_pos() ) {
            continue;
        }
        const int dist = rl_dist( z->bub_pos(), sporep );
        if( !one_in( dist ) ||
            g->m.impassable( sporep ) ||
            ( dist > 1 && !g->m.clear_path( z->bub_pos(), sporep, 2, 1, 10 ) ) ) {
            continue;
        }

        fe.fungalize( sporep, z, spore_chance );
    }

    return true;
}

bool mattack::fungus_corporate( monster *z )
{
    return fungus( z );
}

bool mattack::fungal_trail( monster *z )
{
    fungal_effects fe( *g, g->m );
    fe.spread_fungus( z->bub_pos() );
    return false;
}

bool mattack::plant( monster *z )
{
    fungal_effects fe( *g, g->m );

    // If terrain already infested there is chance for spore to become fungal stalk
    const bool is_fungi = g->m.has_flag_ter( ter_bitflags::TFLAG_FUNGUS, z->bub_pos() );
    if( fungal_opt.young_allowed && is_fungi ) {
        const int base_chance = fungal_opt.young_spawn_base_rate;
        const int divider = fungal_opt.young_spawn_bubble_creatures_divider;
        if( one_in( base_chance + static_cast<int>( g->num_creatures() / divider ) ) ) {
            add_msg( _( "The %s takes seed and becomes a young fungaloid!" ),
                     z->name() );
            z->poly( mon_fungaloid_young );
            z->mod_moves( -to_moves<int>( 10_seconds ) ); // It takes a while
            return false;
        }
    }

    // Spore blows up and infest some terrain
    if( g->u.sees( *z ) ) {
        add_msg( _( "The %s suddenly splits and bursts!" ),
                 z->name() );
    }
    z->set_hp( 0 );
    fe.spread_fungus( z->bub_pos() );
    for( const tripoint_bub_ms &p : closest_points_first( z->bub_pos(), 1 ) ) {
        if( !one_in( 3 ) ) {
            fe.fungalize( p, z );
        }
    }

    return true;
}

bool mattack::disappear( monster *z )
{
    // No death drops or corpse, just in case a vanishing monster is set to have that when killed normally
    z->no_corpse_quiet = true;
    z->no_extra_death_drops = true;
    z->set_hp( 0 );
    return true;
}

bool mattack::dogthing( monster *z )
{
    if( z == nullptr ) {
        // TODO: replace pointers with references
        return false;
    }

    if( !one_in( 3 ) || !g->u.sees( *z ) ) {
        return false;
    }

    add_msg( _( "The %s's head explodes in a mass of roiling tentacles!" ),
             z->name() );

    g->m.add_splash( z->bloodType(), z->bub_pos(), 2, 3 );

    z->friendly = 0;
    z->poly( mon_headless_dog_thing );

    return false;
}

bool mattack::ranged_pull( monster *z )
{
    Creature *target = z->attack_target();
    if( target == nullptr || rl_dist( z->bub_pos(), target->bub_pos() ) > 3 ||
        rl_dist( z->bub_pos(), target->bub_pos() ) <= 1 || !z->sees( *target ) ||
        z->has_effect( effect_grabbing ) ) {
        return false;
    }

    if( map_funcs::physical_floor_between( g->m, z->bub_pos(), target->bub_pos() ) ) {
        return false;
    }

    map &here = get_map();

    player *foe = dynamic_cast< player * >( target );
    std::vector<tripoint_bub_ms> line = here.find_clear_path( z->bub_pos(), target->bub_pos() );
    bool seen = g->u.sees( *z );
    auto prev_point = z->bub_pos();
    for( auto &i : line ) {
        // Player can't be pulled though bars, furniture, cars or creatures
        // TODO: Add bashing? Currently a window is enough to prevent grabbing
        if( ( !g->is_empty( i ) && i != z->bub_pos() && i != target->bub_pos() ) ||
            here.obstructed_by_vehicle_rotation( prev_point, i ) ) {
            return false;
        }
        prev_point = i;
    }

    z->moves -= 150;

    const bool uncanny = target->uncanny_dodge();
    if( uncanny || dodge_check( z, target ) ) {
        z->moves -= 200;
        auto msg_type = foe == &g->u ? m_warning : m_info;
        target->add_msg_player_or_npc( msg_type, _( "The %s's arms fly out at you, but you dodge!" ),
                                       _( "The %s's arms fly out at <npcname>, but they dodge!" ),
                                       z->name() );

        if( !uncanny ) {
            target->on_dodge( z, z->type->melee_skill * 2 );
        }

        return true;
    }

    // Limit the range in case some weird math thing would cause the target to fly past us
    int range = std::min( std::max( ( z->type->melee_sides * z->type->melee_dice ) / 10,
                                    z->get_grab_strength() ),
                          rl_dist( z->bub_pos(), target->bub_pos() ) + 1 );
    auto pt = target->bub_pos();
    while( range > 0 ) {
        // Recalculate the ray each step
        // We can't depend on either the target position being constant (obviously),
        // but neither on z pos staying constant, because we may want to shift the map mid-pull
        const units::angle dir = coord_to_angle( target->bub_pos(), z->bub_pos() );
        tileray tdir( dir );
        tdir.advance();
        pt.x() = target->bub_pos().x() + tdir.dx();
        pt.y() = target->bub_pos().y() + tdir.dy();
        if( !g->is_empty( pt ) ) { //Cancel the grab if the space is occupied by something
            break;
        }

        if( foe != nullptr ) {
            if( foe->in_vehicle ) {
                here.unboard_vehicle( foe->bub_pos() );
            }
        }

        target->setpos( pt );
        range--;
        if( target->is_player() && seen ) {
            g->invalidate_main_ui_adaptor();
            inp_mngr.pump_events();
            ui_manager::redraw_invalidated();
            refresh_display();
        }
    }
    // The monster might drag a target that's not on it's z level
    // So if they leave them on open air, make them fall
    here.creature_on_trap( *target );
    if( seen ) {
        if( z->type->bodytype == "human" || z->type->bodytype == "angel" ) {
            add_msg( _( "%1$s's arms fly out and pull and grab %2$s!" ),
                     z->disp_name( false, true ), target->disp_name() );

            // Stop player from hauling when grabbed and pulled
            if( z->is_player() && z->as_character()->is_hauling() ) {
                z->as_character()->stop_hauling();
            }

        } else {
            add_msg( _( "%1$s reaches out and pulls %2$s!" ),
                     z->disp_name( false, true ), target->disp_name() );
        }
    }

    const int prev_effect = target->get_effect_int( effect_grabbed );
    //Duration needs to be at least 2, or grab will immediately be removed
    target->add_effect( effect_grabbed, 2_turns, body_part_torso, prev_effect + 4 );
    z->add_effect( effect_grabbing, 2_turns );
    return true;
}

bool mattack::grab( monster *z )
{
    if( !z->can_act() ) {
        return false;
    }
    Creature *target = z->attack_target();
    if( target == nullptr || !is_adjacent( z, target, false ) ) {
        return false;
    }

    if( z->has_effect( effect_grabbing ) ) {
        return false;
    }

    const bool uncanny = target->uncanny_dodge();
    const auto msg_type = target == &g->u ? m_warning : m_info;
    if( uncanny || dodge_check( z, target ) ) {
        z->moves -= 40;
        target->add_msg_player_or_npc( msg_type, _( "The %s gropes at you, but you dodge!" ),
                                       _( "The %s gropes at <npcname>, but they dodge!" ),
                                       z->name() );

        if( !uncanny ) {
            target->on_dodge( z, z->type->melee_skill * 2 );
        }

        return true;
    }

    player *pl = dynamic_cast<player *>( target );
    if( pl != nullptr ) {
        item &cur_weapon = pl->primary_weapon();
        ///\EFFECT_DEX increases chance to avoid being grabbed
        if( pl->can_use_grab_break_tec( cur_weapon ) &&
            rng( 0, pl->get_dex() ) > rng( 0, z->type->melee_sides + z->type->melee_dice ) ) {
            if( target->has_effect( effect_grabbed ) ) {
                target->add_msg_if_player( m_info, _( "The %s tries to grab you as well, but you bat it away!" ),
                                           z->name() );
            } else if( pl->is_throw_immune() && ( !pl->is_armed() ||
                                                  pl->martial_arts_data->selected_has_weapon( pl->primary_weapon().typeId() ) ) ) {
                target->add_msg_if_player( m_info, _( "The %s tries to grab you…" ), z->name() );
                thrown_by_judo( z );
            } else if( pl->has_grab_break_tec() ) {
                ma_technique tech = pl->martial_arts_data->get_grab_break_tec( cur_weapon );
                target->add_msg_player_or_npc( m_info, _( tech.avatar_message ), _( tech.npc_message ), z->name() );
            } else {
                target->add_msg_player_or_npc( m_info, _( "The %s tries to grab you, but you break its grab!" ),
                                               _( "The %s tries to grab <npcname>, but they break its grab!" ),
                                               z->name() );
            }
            return true;
        }
    }

    const int prev_effect = target->get_effect_int( effect_grabbed );
    z->add_effect( effect_grabbing, 2_turns );
    target->add_effect( effect_grabbed, 2_turns, body_part_torso,
                        prev_effect + z->get_grab_strength() );
    target->add_msg_player_or_npc( m_bad, _( "The %s grabs you!" ), _( "The %s grabs <npcname>!" ),
                                   z->name() );

    // Stop player from hauling since they have been grabbed
    if( pl != nullptr ) {
        if( pl->is_player() && pl->is_hauling() ) {
            pl->stop_hauling();
        }
    }

    // A hit to use up our moves
    z->melee_attack( *target );
    // Set up a bite on the next turn
    if( z->type->special_attacks.contains( "BITE" ) ) {
        z->set_special( "BITE", 1 );
    }

    return true;
}

bool mattack::grab_drag( monster *z )
{
    if( !z || !z->can_act() ) {
        return false;
    }
    Creature *target = z->attack_target();
    if( target == nullptr || rl_dist( z->bub_pos(), target->bub_pos() ) > 1 ) {
        return false;
    }

    if( target->has_effect( effect_under_op ) ) {
        target->add_msg_player_or_npc( m_good,
                                       _( "The %s tries to drag you, but you're securely fastened in the autodoc." ),
                                       _( "The %s tries to drag <npcname>, but they're securely fastened in the autodoc." ), z->name() );
        return false;
    }

    // First, grab the target
    grab( z );

    if( !target->has_effect( effect_grabbed ) ) { //Can't drag if isn't grabbed, otherwise try and move
        return false;
    }
    const auto target_square = z->bub_pos() - ( target->bub_pos() - z->bub_pos() );
    if( z->can_move_to( target_square ) &&
        target->stability_roll() < dice( z->type->melee_sides, z->type->melee_dice ) ) {
        player *foe = dynamic_cast<player *>( target );
        monster *zz = dynamic_cast<monster *>( target );
        auto zpt = z->bub_pos();
        z->move_to( target_square );
        if( !g->is_empty( zpt ) ) { //Cancel the grab if the space is occupied by something
            return false;
        }
        if( foe != nullptr ) {
            if( foe->in_vehicle ) {
                g->m.unboard_vehicle( foe->bub_pos() );
            }
            foe->setpos( zpt );
        } else {
            zz->setpos( zpt );
        }
        target->add_msg_player_or_npc( m_bad, _( "You are dragged behind the %s!" ),
                                       _( "<npcname> gets dragged behind the %s!" ), z->name() );
    } else {
        target->add_msg_player_or_npc( m_good, _( "You resist the %s as it tries to drag you!" ),
                                       _( "<npcname> resist the %s as it tries to drag them!" ), z->name() );
    }
    int prev_effect = target->get_effect_int( effect_grabbed );
    z->add_effect( effect_grabbing, 2_turns );
    target->add_effect( effect_grabbed, 2_turns, body_part_torso, prev_effect + 3 );

    // cooldown was not reset prior to refactor here
    return true;
}

bool mattack::gene_sting( monster *z )
{
    const float range = 7.0f;
    Creature *target = sting_get_target( z, range );
    if( target == nullptr || !( target->is_player() || target->is_npc() ) ) {
        return false;
    }

    z->moves -= 150;

    damage_instance dam = damage_instance();
    dam.add_damage( DT_STAB, 6, 10, 0.6, 1 );
    bool hit = sting_shoot( z, target, dam, range );
    if( hit ) {
        //Add checks if previous NPC/player conditions are removed
        dynamic_cast<player *>( target )->irradiate( rng( 100, 300 ) );
    }

    return true;
}

bool mattack::para_sting( monster *z )
{
    const float range = 4.0f;
    Creature *target = sting_get_target( z, range );
    if( target == nullptr ) {
        return false;
    }

    z->moves -= 150;

    damage_instance dam = damage_instance();
    dam.add_damage( DT_STAB, 6, 8, 0.8, 1 );
    bool hit = sting_shoot( z, target, dam, range );
    if( hit ) {
        target->add_msg_if_player( m_bad, _( "You feel poison enter your body!" ) );
        target->add_effect( effect_paralyzepoison, 5_minutes );
    }

    return true;
}

bool mattack::nurse_operate( monster *z )
{
    const itype_id ammo_type( "anesthetic" );

    if( z->has_effect( effect_dragging ) || z->has_effect( effect_operating ) ) {
        return false;
    }
    const bool u_see = g->u.sees( *z );

    if( u_see && one_in( 100 ) ) {
        add_msg( m_info, _( "The %s is scanning its surroundings." ), z->name() );
    }

    if( ( ( g->u.is_wearing( itype_badge_doctor ) ||
            z->attitude_to( g->u ) == Attitude::A_FRIENDLY ) && u_see ) && one_in( 100 ) ) {

        add_msg( m_info, _( "The %s doesn't seem to register you as a doctor." ), z->name() );
    }

    if( z->ammo[ammo_type] == 0 && u_see ) {
        if( one_in( 100 ) ) {
            add_msg( m_info, _( "The %s looks at its empty anesthesia kit with a dejected look." ), z->name() );
        }
        return false;
    }

    bool found_target = false;
    player *target = nullptr;
    tripoint_bub_ms tmp_pos( z->bub_pos() + point_rel_ms( 12, 12 ) );
    for( auto critter : g->m.get_creatures_in_radius( z->bub_pos(), 6 ) ) {
        player *tmp_player = dynamic_cast< player *>( critter );
        // No need to scan players we can't reach
        if( tmp_player != nullptr && z->sees( *tmp_player ) &&
            g->m.clear_path( z->bub_pos(), tmp_player->bub_pos(), 10, 0, 100 ) ) {
            if( tmp_player->has_any_bionic() ) {
                if( rl_dist( z->bub_pos(), tmp_player->bub_pos() ) < rl_dist( z->bub_pos(), tmp_pos ) ) {
                    tmp_pos = tmp_player->bub_pos();
                    target = tmp_player;
                    found_target = true;
                }
            }
        }
    }
    if( found_target && z->attitude_to( g->u ) == Attitude::A_FRIENDLY ) {
        // 50% chance to not turn hostile again
        if( one_in( 2 ) ) {
            return false;
        }
    }
    if( found_target && u_see ) {
        add_msg( m_info, _( "The %1$s scans %2$s and seems to detect something." ), z->name(),
                 target->disp_name() );
    }

    if( found_target ) {

        z->friendly = 0;
        z->anger = 100;
        std::list<tripoint_bub_ms> couch_pos = g->m.find_furnitures_or_vparts_with_flag_in_radius(
                z->bub_pos(), 10,
                flag_AUTODOC_COUCH );

        if( couch_pos.empty() ) {
            add_msg( m_info, _( "The %s looks for something but doesn't seem to find it." ), z->name() );
            z->anger = 0;
            return false;
        }
        // Should designate target as the attack_target
        z->set_dest( target->bub_pos() );

        // Check if target is already grabbed by something else
        if( target->has_effect( effect_grabbed ) ) {
            for( auto critter : g->m.get_creatures_in_radius( target->bub_pos(), 1 ) ) {
                monster *mon = dynamic_cast<monster *>( critter );
                if( mon != nullptr && mon != z ) {
                    sound_event se;
                    se.origin = z->bub_pos();
                    se.volume = 60;
                    se.category = sounds::sound_t::electronic_speech;
                    se.from_monster = true;
                    se.monfaction = z->faction.id();
                    if( mon->type->id != mon_defective_robot_nurse ) {
                        se.description = string_format(
                                             _( "a soft robotic voice say, \"Unhand this patient immediately!  If you keep interfering with the procedure I'll be forced to call law enforcement.\"" ) );
                        sounds::sound( se );
                        // Try to push the perpetrator away
                        z->push_to( mon->bub_pos(), 6, 0 );
                    } else {
                        se.description = string_format(
                                             _( "a soft robotic voice say, \"Greetings kinbot.  Please take good care of this patient.\"" ) );
                        sounds::sound( se );
                        z->anger = 0;
                        // Situation is under control no need to intervene;
                        return false;
                    }
                }
            }
        } else {
            grab( z );
            // Check if we successfully grabbed the target
            if( target->has_effect( effect_grabbed ) ) {
                z->dragged_foe_id = target->getID();
                z->add_effect( effect_dragging, 1_turns );
                return true;
            }
        }
        return false;
    }
    z->anger = 0;
    return false;
}
bool mattack::check_money_left( monster *z )
{
    sound_event se;
    se.origin = z->bub_pos();
    se.category = sounds::sound_t::electronic_speech;
    se.from_monster = true;
    se.monfaction = z->faction.id();
    if( !z->has_effect( effect_paid ) ) {
        if( z->friendly == -1 &&
            z->has_effect( effect_pet ) ) { // if the pet effect runs out we're no longer friends
            z->friendly = 0;

            if( !z->get_items().empty() ) {
                z->drop_items();
                z->remove_effect( effect_has_bag );
                add_msg( m_info,
                         _( "The %s dumps the contents of its bag on the ground and drops the bag on top of it." ),
                         z->get_name() );
            }

            const SpeechBubble &speech_no_time = get_speech( "mon_grocerybot_friendship_done" );
            se.volume = speech_no_time.volume;
            se.description = speech_no_time.text.translated();
            sounds::sound( se );
            z->remove_effect( effect_pet );
            return true;
        }
    } else {
        const time_duration time_left = z->get_effect_dur( effect_paid );
        if( time_left < 1_minutes ) {
            if( action_time_scale::once_every_this_tick( 20_seconds ) ) {
                const SpeechBubble &speech_time_low = get_speech( "mon_grocerybot_running_out_of_friendship" );
                se.volume = speech_time_low.volume;
                se.description = speech_time_low.text.translated();
                sounds::sound( se );
            }
        }
    }
    if( z->friendly == -1 && !z->has_effect( effect_paid ) ) {
        if( action_time_scale::once_every_this_tick( 3_hours ) ) {
            const SpeechBubble &speech_override_start = get_speech( "mon_grocerybot_hacked" );
            se.volume = speech_override_start.volume;
            se.description = speech_override_start.text.translated();
            sounds::sound( se );
        }
    }
    return false;
}

bool mattack::searchlight( monster *z )
{

    int max_lamp_count = 3;
    if( z->get_hp() < z->get_hp_max() ) {
        max_lamp_count--;
    }
    if( z->get_hp() < z->get_hp_max() / 3 ) {
        max_lamp_count--;
    }

    const int zposx = z->bub_pos().x();
    const int zposy = z->bub_pos().y();

    //this searchlight is not initialized
    if( z->get_items().empty() ) {

        for( int i = 0; i < max_lamp_count; i++ ) {

            detached_ptr<item> settings = item::spawn( "processor", calendar::start_of_cataclysm );

            settings->set_var( "SL_PREFER_UP", "TRUE" );
            settings->set_var( "SL_PREFER_DOWN", "TRUE" );
            settings->set_var( "SL_PREFER_RIGHT", "TRUE" );
            settings->set_var( "SL_PREFER_LEFT", "TRUE" );

            for( const tripoint_bub_ms &dest : g->m.points_in_radius( z->bub_pos(), 24 ) ) {
                const monster *const mon = g->critter_at<monster>( dest );
                if( mon && mon->type->id == mon_turret_searchlight ) {
                    if( dest.x() < zposx ) {
                        settings->set_var( "SL_PREFER_LEFT", "FALSE" );
                    }
                    if( dest.x() > zposx ) {
                        settings->set_var( "SL_PREFER_RIGHT", "FALSE" );
                    }
                    if( dest.y() < zposy ) {
                        settings->set_var( "SL_PREFER_UP", "FALSE" );
                    }
                    if( dest.y() > zposy ) {
                        settings->set_var( "SL_PREFER_DOWN", "FALSE" );
                    }
                }
            }

            settings->set_var( "SL_SPOT_X", 0 );
            settings->set_var( "SL_SPOT_Y", 0 );

            z->add_item( std::move( settings ) );
        }
    }

    //battery charge from the generator is enough for some time of work
    if( action_time_scale::once_every_this_tick( 10_minutes ) ) {

        bool generator_ok = false;

        for( int x = zposx - 24; x < zposx + 24; x++ ) {
            for( int y = zposy - 24; y < zposy + 24; y++ ) {
                tripoint_bub_ms dest( x, y, z->bub_pos().z() );
                if( g->m.ter( dest ) == ter_str_id( "t_plut_generator" ) ) {
                    generator_ok = true;
                }
            }
        }

        if( !generator_ok ) {
            for( auto &settings : z->get_items() ) {
                settings->set_var( "SL_POWER", "OFF" );
            }

            return true;
        }
    }

    for( int i = 0; i < max_lamp_count; i++ ) {

        item &settings = *z->get_items()[i];

        if( settings.get_var( "SL_POWER" )  == "OFF" ) {
            return true;
        }

        const int rng_dir = rng( 0, 7 );

        if( one_in( 5 ) ) {

            if( !one_in( 5 ) ) {
                settings.set_var( "SL_DIR", rng_dir );
            } else {
                const int rng_pref = rng( 0, 3 ) * 2;
                if( rng_pref == 0 && settings.get_var( "SL_PREFER_UP" ) == "TRUE" ) {
                    settings.set_var( "SL_DIR", rng_pref );
                } else            if( rng_pref == 2 && settings.get_var( "SL_PREFER_RIGHT" ) == "TRUE" ) {
                    settings.set_var( "SL_DIR", rng_pref );
                } else            if( rng_pref == 4 && settings.get_var( "SL_PREFER_DOWN" ) == "TRUE" ) {
                    settings.set_var( "SL_DIR", rng_pref );
                } else            if( rng_pref == 6 && settings.get_var( "SL_PREFER_LEFT" ) == "TRUE" ) {
                    settings.set_var( "SL_DIR", rng_pref );
                }
            }
        }

        int x = zposx + settings.get_var( "SL_SPOT_X", 0 );
        int y = zposy + settings.get_var( "SL_SPOT_Y", 0 );
        int shift = 0;

        for( int i = 0; i < rng( 1, 2 ); i++ ) {

            if( !z->sees( g->u ) ) {
                shift = settings.get_var( "SL_DIR", shift );

                switch( shift ) {
                    case 0:
                        y--;
                        break;
                    case 1:
                        y--;
                        x++;
                        break;
                    case 2:
                        x++;
                        break;
                    case 3:
                        x++;
                        y++;
                        break;
                    case 4:
                        y++;
                        break;
                    case 5:
                        y++;
                        x--;
                        break;
                    case 6:
                        x--;
                        break;
                    case 7:
                        x--;
                        y--;
                        break;

                    default:
                        break;
                }

            } else {
                if( x < g->u.bub_pos().x() ) {
                    x++;
                }
                if( x > g->u.bub_pos().x() ) {
                    x--;
                }
                if( y < g->u.bub_pos().y() ) {
                    y++;
                }
                if( y > g->u.bub_pos().y() ) {
                    y--;
                }
            }

            if( rl_dist( point( x, y ), point( zposx, zposy ) ) > 50 ) {
                if( x > zposx ) {
                    x--;
                }
                if( x < zposx ) {
                    x++;
                }
                if( y > zposy ) {
                    y--;
                }
                if( y < zposy ) {
                    y++;
                }
            }
        }

        settings.set_var( "SL_SPOT_X", x - zposx );
        settings.set_var( "SL_SPOT_Y", y - zposy );

        g->m.add_field( tripoint_bub_ms( x, y, z->bub_pos().z() ), fd_spotlight, 1 );

    }
    return true;
}

bool mattack::flamethrower( monster *z )
{
    if( z->friendly ) {
        // TODO: handle friendly monsters
        return false;
    }
    if( z->type->monster_weapon && z->has_effect( effect_monster_disarmed ) ) {
        return false;
    }
    // TODO: that is always false!
    if( z->friendly != 0 ) {
        // Attacking monsters, not the player!
        // Flamethrower leaves dangerous trail
        auto res = creature_functions::auto_find_hostile_target( *z, { .range = 5, .trail = true, .area = 0 } );
        // Couldn't find any targets!
        if( !res ) {
            // Because that stupid oaf was in the way!
            const int boo_hoo = res.error();
            if( boo_hoo > 0 && g->u.sees( *z ) ) {
                add_msg( m_warning, vgettext( "Pointed in your direction, the %s emits an IFF warning beep.",
                                              "Pointed in your direction, the %s emits %d annoyed sounding beeps.",
                                              boo_hoo ),
                         z->name(), boo_hoo );
            }
            // Did reset before refactor, changed to match other turret behaviors
            return false;
        }
        flame( z, &res.value().get() );
        return true;
    }

    if( !within_visual_range( z, 5 ) ) {
        return false;
    }

    flame( z, &g->u );

    return true;
}

void mattack::flame( monster *z, Creature *target )
{
    int dist = rl_dist( z->bub_pos(), target->bub_pos() );

    map &here = get_map();
    if( target != &g->u ) {
        // friendly
        // It takes a while
        z->moves -= 500;
        if( !here.sees( z->bub_pos(), target->bub_pos(), dist ) ) {
            // shouldn't happen
            debugmsg( "mattack::flame invoked on invisible target" );
        }
        std::vector<tripoint_bub_ms> traj = here.find_clear_path( z->bub_pos(), target->bub_pos() );
        auto prev_point = z->bub_pos();
        for( auto &i : traj ) {
            if( here.obstructed_by_vehicle_rotation( prev_point, i ) ) {
                if( one_in( 2 ) ) {
                    i.x() = prev_point.x();
                } else {
                    i.y() = prev_point.y();
                }
            }

            // break out of attack if flame hits a wall
            // TODO: Z
            if( here.hit_with_fire( tripoint_bub_ms( i.xy(), z->bub_pos().z() ) ) ) {
                if( g->u.sees( i ) ) {
                    add_msg( _( "The tongue of flame hits the %s!" ), here.tername( i ) );
                }
                return;
            }
            here.add_field( i, fd_fire, 1 );
            prev_point = i;
        }
        target->add_effect( effect_onfire, 8_turns, body_part_torso );

        return;
    }

    // It takes a while
    z->moves -= 500;
    if( !here.sees( z->bub_pos(), target->bub_pos(), dist + 1 ) ) {
        // shouldn't happen
        debugmsg( "mattack::flame invoked on invisible target" );
    }
    std::vector<tripoint_bub_ms> traj = here.find_clear_path( z->bub_pos(), target->bub_pos() );
    auto prev_point = z->bub_pos();
    for( auto &i : traj ) {
        if( here.obstructed_by_vehicle_rotation( prev_point, i ) ) {
            auto intervening = i;
            if( one_in( 2 ) ) {
                intervening.x() = prev_point.x();
            } else {
                intervening.y() = prev_point.y();
            }
            if( here.hit_with_fire( intervening ) ) {
                if( g->u.sees( i ) ) {
                    add_msg( _( "The tongue of flame hits the %s!" ), here.tername( intervening ) );
                }
                return;
            }
        }
        // break out of attack if flame hits a wall
        if( here.hit_with_fire( i ) ) {
            if( g->u.sees( i ) ) {
                add_msg( _( "The tongue of flame hits the %s!" ), here.tername( i ) );
            }
            return;
        }
        here.add_field( i, fd_fire, 1 );
        prev_point = i;
    }
    if( !target->uncanny_dodge() ) {
        target->add_effect( effect_onfire, 8_turns, body_part_torso );
    }
}

bool mattack::generator( monster *z )
{
    sound_event se;
    se.origin = z->bub_pos();
    se.volume = 90;
    se.category = sounds::sound_t::activity;
    se.description = "hmmmm";
    se.from_monster = true;
    se.monfaction = z->faction.id();
    se.faction = faction_id( "no_faction" );
    sounds::sound( se );
    if( action_time_scale::once_every_this_tick( 1_minutes ) && z->get_hp() < z->get_hp_max() ) {
        z->heal( 1 );
    }

    return true;
}

bool mattack::stretch_bite( monster *z )
{
    if( !z->can_act() ) {
        return false;
    }

    // Let it be used on non-player creatures
    // can be used at close range too!
    Creature *target = z->attack_target();
    if( target == nullptr || rl_dist( z->bub_pos(), target->bub_pos() ) > 3 || !z->sees( *target ) ) {
        return false;
    }

    z->moves -= 150;

    auto prev_point = z->bub_pos();
    bool obstructed = false;
    for( auto &pnt : g->m.find_clear_path( z->bub_pos(), target->bub_pos() ) ) {

        if( get_map().obstructed_by_vehicle_rotation( prev_point, pnt ) ) {
            if( one_in( 2 ) ) {
                pnt.x() = prev_point.x();
            } else {
                pnt.y() = prev_point.y();
            }
            obstructed = true;
        }

        if( obstructed || g->m.impassable( pnt ) ) {
            z->add_effect( effect_stunned, 6_turns );
            target->add_msg_player_or_npc( _( "The %1$s stretches its head at you, but bounces off the %2$s" ),
                                           _( "The %1$s stretches its head at <npcname>, but bounces off the %2$s" ),
                                           z->name(), g->m.obstacle_name( pnt ) );
            return true;
        }
        prev_point = pnt;
    }
    bool uncanny = target->uncanny_dodge();
    // Can we dodge the attack? Uses player dodge function % chance (melee.cpp)
    if( uncanny || dodge_check( z, target ) ) {
        z->moves -= 150;
        z->add_effect( effect_stunned, 3_turns );
        auto msg_type = target == &g->u ? m_warning : m_info;
        target->add_msg_player_or_npc( msg_type,
                                       _( "The %s's head extends to bite you, but you dodge and the head sails past!" ),
                                       _( "The %s's head extends to bite <npcname>, but they dodge and the head sails past!" ),
                                       z->name() );
        if( !uncanny ) {
            target->on_dodge( z, z->type->melee_skill * 2 );
        }
        return true;
    }

    const bodypart_id hit = target->get_random_body_part();
    const body_part hit_token = hit->token;
    // More damage due to the speed of the moving head
    int dam = rng( 5, 15 );
    dam = target->deal_damage( z, hit, damage_instance( DT_STAB, dam ) ).total_damage();

    if( dam > 0 ) {
        auto msg_type = target == &g->u ? m_bad : m_info;
        target->add_msg_player_or_npc( msg_type,
                                       //~ 1$s is monster name, 2$s bodypart in accusative
                                       _( "The %1$s's teeth sink into your %2$s!" ),
                                       //~ 1$s is monster name, 2$s bodypart in accusative
                                       _( "The %1$s's teeth sink into <npcname>'s %2$s!" ),
                                       z->name(),
                                       body_part_name_accusative( hit_token ) );

        if( one_in( 16 - dam ) ) {
            if( target->has_effect( effect_bite, hit.id() ) ) {
                target->add_effect( effect_bite, 40_minutes, hit.id() );
            } else if( target->has_effect( effect_infected, hit.id() ) ) {
                target->add_effect( effect_infected, 25_minutes, hit.id() );
            } else {
                target->add_effect( effect_bite, 1_turns, hit.id() );
            }
        }
    } else {
        target->add_msg_player_or_npc( _( "The %1$s's head hits your %2$s, but glances off your armor!" ),
                                       _( "The %1$s's head hits <npcname>'s %2$s, but glances off armor!" ),
                                       z->name(),
                                       body_part_name_accusative( hit_token ) );
    }

    target->on_hit( z, hit );

    return true;
}

bool mattack::absorb_meat( monster *z )
{
    //Absorb no more than 1/10th monster's volume, times the volume of a meat chunk
    const int monster_volume = units::to_liter( z->get_volume() );
    const float average_meat_chunk_volume = 0.5;
    // TODO: dynamically get volume of meat
    const int max_meat_absorbed = monster_volume / 10.0 * average_meat_chunk_volume;
    //For every milliliter of meat absorbed, heal this many HP
    const float meat_absorption_factor = 0.01;
    //Search surrounding tiles for meat
    for( const auto &p : g->m.points_in_radius( z->bub_pos(), 1 ) ) {
        auto items = g->m.i_at( p );
        for( auto &current_item : items ) {
            const material_id current_item_material = current_item->get_base_material().ident();
            if( current_item_material == material_id( "flesh" ) ||
                current_item_material == material_id( "hflesh" ) ) {
                //We have something meaty! Calculate how much it will heal the monster
                const auto ml_of_meat = units::to_milliliter( current_item->volume() );
                const auto total_charges = current_item->count();
                const auto ml_per_charge = ml_of_meat / total_charges;
                //We have a max size of meat here to avoid absorbing whole corpses.
                if( ml_per_charge > max_meat_absorbed * 1000 ) {
                    add_msg( m_info, _( "The %1$s quivers hungrily in the direction of the %2$s." ), z->name(),
                             current_item->tname() );
                    return false;
                }
                if( current_item->count_by_charges() ) {
                    //Choose a random amount of meat charges to absorb
                    int meat_absorbed = std::min( max_meat_absorbed, rng( 1, total_charges ) );
                    const int hp_to_heal = meat_absorbed * ml_per_charge * meat_absorption_factor;
                    z->heal( hp_to_heal, true );
                    g->m.use_charges( p, 0, current_item->type->get_id(), meat_absorbed );
                } else {
                    //Only absorb one meaty item
                    int meat_absorbed = 1;
                    const int hp_to_heal = meat_absorbed * ml_per_charge * meat_absorption_factor;
                    z->heal( hp_to_heal, true );
                    g->m.use_amount( p, 0, current_item->type->get_id(), meat_absorbed );
                }
                if( g->u.sees( *z ) ) {
                    add_msg( m_warning, _( "The %1$s absorbs the %2$s, growing larger." ), z->name(),
                             current_item->tname() );
                    add_msg( m_debug, "The %1$s now has %2$s out of %3$s hp", z->name(), z->get_hp(),
                             z->get_hp_max() );
                }
                return true;
            }
        }
    }
    return false;
}

bool mattack::lunge( monster *z )
{
    if( !z->can_act() ) {
        return false;
    }

    Creature *target = z->attack_target();
    if( target == nullptr ) {
        return false;
    }

    int dist = rl_dist( z->bub_pos(), target->bub_pos() );
    if( dist > 20 ||
        !z->sees( *target ) ) {
        return false;
    }

    bool seen = g->u.sees( *z );
    if( dist > 1 ) {
        if( one_in( 5 ) ) {
            // Out of range
            if( dist > 4 || !z->sees( *target ) ) {
                return false;
            }
            z->moves += 200;
            if( seen ) {
                add_msg( _( "%1$s lunges for %2$s!" ), z->disp_name( false, true ), target->disp_name() );
            }
            return true;
        }
        return false;
    }

    if( !is_adjacent( z, target, false ) ) {
        // No attacking up or down - lunging requires contact
        // There could be a lunge down attack, though
        return false;
    }

    z->moves -= 100;

    if( target->uncanny_dodge() ) {
        return true;
    }

    // Can we dodge the attack? Uses player dodge function % chance (melee.cpp)
    if( dodge_check( z, target ) ) {
        target->add_msg_player_or_npc( _( "The %1$s lunges at you, but you sidestep it!" ),
                                       _( "The %1$s lunges at <npcname>, but they sidestep it!" ), z->name() );
        target->on_dodge( z, z->type->melee_skill * 2 );
        return true;
    }
    const bodypart_id hit = target->get_random_body_part();
    int dam = rng( 3, 7 );
    dam = target->deal_damage( z, hit, damage_instance( DT_BASH, dam ) ).total_damage();
    if( dam > 0 ) {
        auto msg_type = target == &g->u ? m_bad : m_warning;
        target->add_msg_player_or_npc( msg_type,
                                       _( "The %1$s lunges at your %2$s, battering it for %3$d damage!" ),
                                       _( "The %1$s lunges at <npcname>'s %2$s, battering it for %3$d damage!" ),
                                       z->name(), body_part_name( hit->token ), dam );
    } else {
        target->add_msg_player_or_npc( _( "The %1$s lunges at your %2$s, but your armor prevents injury!" ),
                                       _( "The %1$s lunges at <npcname>'s %2$s, but their armor prevents injury!" ),
                                       z->name(),
                                       body_part_name_accusative( hit->token ) );
    }
    if( one_in( 6 ) ) {
        target->add_effect( effect_downed, 3_turns );
    }
    target->on_hit( z, hit );
    target->check_dead_state();
    return true;
}

bool mattack::longswipe( monster *z )
{
    if( z->friendly ) {
        // TODO: handle friendly monsters
        return false;
    }
    Creature *target = z->attack_target();
    if( target == nullptr ) {
        return false;
    }
    // Out of range
    if( rl_dist( z->bub_pos(), target->bub_pos() ) > 3 || !z->sees( *target ) ) {
        return false;
    }
    map &here = get_map();
    //Is there something impassable blocking the claw?
    auto prev_point = z->bub_pos();
    bool obstructed = false;
    for( tripoint_bub_ms &pnt : g->m.find_clear_path( z->bub_pos(), target->bub_pos() ) ) {

        if( here.obstructed_by_vehicle_rotation( prev_point, pnt ) ) {
            if( one_in( 2 ) ) {
                pnt.x() = prev_point.x();
            } else {
                pnt.y() = prev_point.y();
            }
            obstructed = true;
        }

        if( obstructed || here.impassable( pnt ) ) {
            //If we're here, it's an nonadjacent attack, which is only attempted 1/5 of the time.
            if( !one_in( 5 ) ) {
                return false;
            }
            target->add_msg_player_or_npc( _( "The %1$s thrusts a claw at you, but it bounces off the %2$s!" ),
                                           _( "The %1$s thrusts a claw at <npcname>, but it bounces off the %2$s!" ),
                                           z->name(), here.obstacle_name( pnt ) );
            z->mod_moves( -150 );
            return true;
        }
        prev_point = pnt;
    }

    if( !is_adjacent( z, target, true ) ) {
        if( one_in( 5 ) ) {

            z->moves -= 150;

            if( target->uncanny_dodge() ) {
                return true;
            }
            // Can we dodge the attack? Uses player dodge function % chance (melee.cpp)
            if( dodge_check( z, target ) ) {
                target->add_msg_player_or_npc( _( "The %s thrusts a claw at you, but you evade it!" ),
                                               _( "The %s thrusts a claw at <npcname>, but they evade it!" ),
                                               z->name() );
                target->on_dodge( z, z->type->melee_skill * 2 );
                return true;
            }
            const bodypart_id hit = target->get_random_body_part();
            int dam = rng( 3, 7 );
            dam = target->deal_damage( z, hit, damage_instance( DT_CUT, dam ) ).total_damage();
            if( dam > 0 ) {
                auto msg_type = target == &g->u ? m_bad : m_warning;
                target->add_msg_player_or_npc( msg_type,
                                               //~ 1$s is bodypart name, 2$d is damage value.
                                               _( "The %1$s thrusts a claw at your %2$s, slashing it for %3$d damage!" ),
                                               //~ 1$s is bodypart name, 2$d is damage value.
                                               _( "The %1$s thrusts a claw at <npcname>'s %2$s, slashing it for %3$d damage!" ),
                                               z->name(), body_part_name( hit->token ), dam );
            } else {
                target->add_msg_player_or_npc(
                    _( "The %1$s thrusts a claw at your %2$s, but glances off your armor!" ),
                    _( "The %1$s thrusts a claw at <npcname>'s %2$s, but glances off armor!" ),
                    z->name(),
                    body_part_name_accusative( hit->token ) );
            }
            target->on_hit( z, hit );
            return true;
        }
        return false;
    }
    z->moves -= 100;

    if( target->uncanny_dodge() ) {
        return true;
    }

    // Can we dodge the attack? Uses player dodge function % chance (melee.cpp)
    if( dodge_check( z, target ) ) {
        target->add_msg_player_or_npc( _( "The %s slashes at your neck!  You duck!" ),
                                       _( "The %s slashes at <npcname>'s neck!  They duck!" ), z->name() );
        target->on_dodge( z, z->type->melee_skill * 2 );
        return true;
    }

    int dam = rng( 6, 10 );
    dam = target->deal_damage( z, bodypart_id( "head" ), damage_instance( DT_CUT,
                               dam ) ).total_damage();
    if( dam > 0 ) {
        auto msg_type = target == &g->u ? m_bad : m_warning;
        target->add_msg_player_or_npc( msg_type,
                                       _( "The %1$s slashes at your neck, cutting your throat for %2$d damage!" ),
                                       _( "The %1$s slashes at <npcname>'s neck, cutting their throat for %2$d damage!" ),
                                       z->name(), dam );
        target->add_effect( effect_bleed, 10_minutes, body_part_head );
    } else {
        target->add_msg_player_or_npc( _( "The %1$s slashes at your %2$s, but glances off your armor!" ),
                                       _( "The %1$s slashes at <npcname>'s %2$s, but glances off armor!" ),
                                       z->name(),
                                       body_part_name_accusative( bp_head ) );
    }
    target->on_hit( z, bodypart_id( "head" ) );
    target->check_dead_state();

    return true;
}

static void parrot_common( monster *parrot )
{
    const SpeechBubble &speech = get_speech( parrot->type->id.str() );
    sound_event se;
    se.origin = parrot->bub_pos();
    se.volume = speech.volume;
    se.category = sounds::sound_t::speech;
    se.description = speech.text.translated();
    se.from_monster = true;
    se.monfaction = parrot->faction.id();
    se.id = "speech";
    se.variant = parrot->type->id.str();
    sounds::sound( se );
}

bool mattack::parrot( monster *z )
{
    if( z->has_effect( effect_shrieking ) ) {
        sound_event se;
        se.origin = z->bub_pos();
        se.volume = 120;
        se.category = sounds::sound_t::alert;
        se.description = _( "a piercing wail!" );
        se.from_monster = true;
        se.monfaction = z->faction.id();
        se.id = "shout";
        se.variant = "wail";
        sounds::sound( se );
        z->moves -= 40;
        return false;
    } else if( one_in( 20 ) ) {
        parrot_common( z );
        return true;
    }

    return false;
}

bool mattack::parrot_at_danger( monster *parrot )
{

    Creature *target = parrot->attack_target();
    if( one_in( 20 ) && target != nullptr && parrot->sees( *target ) ) {
        parrot_common( parrot );
        return true;
    }

    return false;
}

bool mattack::thrown_by_judo( monster *z )
{
    Creature *target = z->attack_target();
    if( target == nullptr ||
        !is_adjacent( z, target, false ) ||
        !z->sees( *target ) ) {
        return false;
    }

    player *foe = dynamic_cast< player * >( target );
    if( foe == nullptr ) {
        // No mons for now
        return false;
    }
    // "Wimpy" Judo is about to pay off... :D
    if( foe->is_throw_immune() ) {
        // DX + Unarmed
        ///\EFFECT_DEX increases chance judo-throwing a monster

        ///\EFFECT_UNARMED increases chance of judo-throwing monster, vs their melee skill
        const auto unarmed_skill = foe->get_skill_level( skill_unarmed );
        const auto size_penalty = static_cast<int>( z->type->size ) * 2;
        if( ( foe->dex_cur + unarmed_skill ) > ( z->type->melee_skill + size_penalty + rng( 0,
                3 ) ) ) {
            target->add_msg_if_player( m_good, _( "but you grab its arm and flip it to the ground!" ) );

            // most of the time, when not isolated
            if( !one_in( 4 ) && !target->is_elec_immune() && z->type->sp_defense == &mdefense::zapback ) {
                // If it all pans out, we're zap the player's arm as he flips the monster.
                target->add_msg_if_player( _( "The flip does shock you…" ) );
                // Discounted electric damage for quick flip
                damage_instance shock;
                shock.add_damage( DT_ELECTRIC, rng( 1, 3 ) );
                foe->deal_damage( z, bodypart_id( "arm_l" ), shock );
                foe->deal_damage( z, bodypart_id( "arm_r" ), shock );
                foe->check_dead_state();
            }
            // Monster is down,
            z->add_effect( effect_downed, 3_turns );
            const auto min_damage = 3 + unarmed_skill / 2;
            const auto max_damage = 8 + unarmed_skill;
            const auto damage = rng( min_damage, max_damage );
            z->apply_damage( foe, bodypart_id( "torso" ), damage );
            z->check_dead_state();
        } else {
            // Still avoids the major hit!
            target->add_msg_if_player( _( "but you deftly spin out of its grasp!" ) );
        }
        return true;
    } else {
        return false;
    }
}

bool mattack::riotbot( monster *z )
{
    Creature *target = z->attack_target();
    if( target == nullptr ) {
        return false;
    }

    map &here = get_map();

    player *foe = dynamic_cast<player *>( target );

    if( action_time_scale::once_every_this_tick( 1_minutes ) ) {
        for( const tripoint_bub_ms &dest : here.points_in_radius( z->bub_pos(), 4 ) ) {
            if( here.passable( dest ) &&
                here.clear_path( z->bub_pos(), dest, 3, 1, 100 ) ) {
                here.add_field( dest, fd_relax_gas, rng( 1, 3 ) );
            }
        }
    }
    sound_event se;
    se.origin = z->bub_pos();
    se.from_monster = true;
    se.monfaction = z->faction.id();
    //already arrested?
    //and yes, if the player has no hands, we are not going to arrest him.
    if( foe != nullptr &&
        ( foe->primary_weapon().typeId() == itype_e_handcuffs || !foe->has_two_arms() ) ) {
        z->anger = 0;

        if( action_time_scale::once_every_this_tick( 25_turns ) ) {
            se.volume = 70;
            se.category = sounds::sound_t::electronic_speech;
            se.description = _( "Halt and submit to arrest, citizen!  The police will be here any moment." );
            se.id = "speech";
            se.variant = z->type->id.str();

            sounds::sound( se );
        }

        return true;
    }

    if( z->anger < z->type->agro ) {
        z->anger += z->type->agro / 20;
        return true;
    }

    const int dist = rl_dist( z->bub_pos(), target->bub_pos() );

    //we need empty hands to arrest
    if( foe == &g->u && !foe->is_armed() ) {

        se.volume = 70;
        se.category = sounds::sound_t::electronic_speech;
        se.description = _( "Please stay in place, citizen, do not make any movements!" );
        se.id = "speech";
        se.variant = z->type->id.str();
        sounds::sound( se );

        //we need to come closer and arrest
        if( !is_adjacent( z, foe, false ) ) {
            return true;
        }

        //Strain the atmosphere, forcing the player to wait. Let him feel the power of law!
        if( !one_in( 10 ) ) {
            foe->add_msg_player_or_npc( _( "The robot carefully scans you." ),
                                        _( "The robot carefully scans <npcname>." ) );
            return true;
        }

        enum {ur_arrest, ur_resist, ur_trick};

        //arrest!
        uilist amenu;
        amenu.allow_cancel = false;
        amenu.text = _( "The riotbot orders you to present your hands and be cuffed." );

        amenu.addentry( ur_arrest, true, 'a', _( "Allow yourself to be arrested." ) );
        amenu.addentry( ur_resist, true, 'r', _( "Resist arrest!" ) );
        ///\EFFECT_INT >10 allows and increases chance whether you can feign death to avoid riot bot arrest
        if( foe->int_cur > 12 || ( foe->int_cur > 10 && !one_in( foe->int_cur - 8 ) ) ) {
            amenu.addentry( ur_trick, true, 't', _( "Feign death." ) );
        }

        amenu.query();
        const int choice = amenu.ret;

        if( choice == ur_arrest ) {
            z->anger = 0;

            detached_ptr<item> handcuffs = item::spawn( "e_handcuffs", calendar::start_of_cataclysm );
            handcuffs->charges = handcuffs->type->maximum_charges();
            handcuffs->activate();
            handcuffs->set_var( "HANDCUFFS_X", foe->bub_pos().x() );
            handcuffs->set_var( "HANDCUFFS_Y", foe->bub_pos().y() );

            const bool is_uncanny = foe->has_active_bionic( bio_uncanny_dodge ) &&
                                    foe->get_power_level() > bio_uncanny_dodge.obj().power_trigger &&
                                    !one_in( 3 );
            ///\EFFECT_DEX >13 allows and increases chance to slip out of riot bot handcuffs
            const bool is_dex = foe->dex_cur > 13 && !one_in( foe->dex_cur - 11 );

            if( is_uncanny || is_dex ) {

                if( is_uncanny ) {
                    foe->mod_power_level( -bio_uncanny_dodge->power_trigger );
                }

                add_msg( m_good,
                         _( "You deftly slip out of the handcuffs just as the robot closes them.  The robot didn't seem to notice!" ) );
                foe->i_add( std::move( handcuffs ) );
            } else {
                handcuffs->set_flag( flag_NO_UNWIELD );
                item &as_obj = *handcuffs;
                foe->i_add( std::move( handcuffs ) );
                foe->wield( as_obj );
                foe->moves -= 300;
                add_msg( _( "The robot puts handcuffs on you." ) );
            }

            se.volume = 60;
            se.category = sounds::sound_t::electronic_speech;
            // Casting out a a whole bunch of sounds in sequence is less desireable than just one sound with a long description.
            se.description =
                _( "You are under arrest, citizen.  You have the right to remain silent.  If you do not remain silent, anything you say may be used against you in a court of law. You have the right to an attorney.  If you cannot afford an attorney, one will be provided at no cost to you.  You may have your attorney present during any questioning. If you do not understand these rights, an officer will explain them in greater detail when taking you into custody. Do not attempt to flee or to remove the handcuffs, citizen.  That can be dangerous to your health." );

            se.id = "speech";
            se.variant = z->type->id.str();
            sounds::sound( se );

            z->moves -= 300;

            return true;
        }

        bool bad_trick = false;

        if( choice == ur_trick ) {

            ///\EFFECT_INT >10 allows and increases chance of successful feign death against riot bot
            if( !one_in( foe->int_cur - 10 ) ) {

                add_msg( m_good,
                         _( "You fall to the ground and feign a sudden convulsive attack.  Though you're obviously still alive, the riotbot cannot tell the difference between your 'attack' and a potentially fatal medical condition.  It backs off, signaling for medical help." ) );

                z->moves -= 300;
                z->anger = -rng( 0, 50 );
                return true;
            } else {
                add_msg( m_bad, _( "Your awkward movements do not fool the riotbot." ) );
                foe->moves -= 100;
                bad_trick = true;
            }
        }

        if( ( choice == ur_resist ) || bad_trick ) {

            add_msg( m_bad, _( "The robot sprays tear gas!" ) );
            z->moves -= 200;

            for( const tripoint_bub_ms &dest : here.points_in_radius( z->bub_pos(), 2 ) ) {
                if( here.passable( dest ) &&
                    here.clear_path( z->bub_pos(), dest, 3, 1, 100 ) ) {
                    here.add_field( dest, fd_tear_gas, rng( 1, 3 ) );
                }
            }

            return true;
        }

        return true;
    }

    if( action_time_scale::once_every_this_tick( 5_turns ) ) {
        se.volume = 80;
        se.category = sounds::sound_t::electronic_speech;
        se.description = _( "Empty your hands and hold your position, citizen!" );
        se.id = "speech";
        se.variant = z->type->id.str();
        sounds::sound( se );
    }

    if( dist > 5 && dist < 18 && one_in( 10 ) ) {

        z->moves -= 50;

        // Precautionary shot
        int delta = dist / 4 + 1;
        // Precision shot
        if( z->get_hp() < z->get_hp_max() ) {
            delta = 1;
        }

        auto dest = tripoint_bub_ms{ target->bub_pos().x() + rng( 0, delta ) - rng( 0, delta ),
                                     target->bub_pos().y() + rng( 0, delta ) - rng( 0, delta ),
                                     target->bub_pos().z() };

        //~ Sound of a riotbot using its blinding flash
        se.volume = 50;
        se.category = sounds::sound_t::combat;
        se.description = _( "fzzzzzt" );
        se.id = "misc";
        se.variant = "flash";
        sounds::sound( se );

        std::vector<tripoint_bub_ms> traj = line_to( z->bub_pos(), dest, 0, 0 );
        auto prev_point = z->bub_pos();
        for( auto &elem : traj ) {
            if( !here.is_transparent( elem ) || here.obscured_by_vehicle_rotation( prev_point, elem ) ) {
                break;
            }
            here.add_field( elem, fd_dazzling, 1 );
            prev_point = elem;
        }
        return true;

    }

    return true;
}

bool mattack::evolve_kill_strike( monster *z )
{
    Creature *target = z->attack_target();
    if( target == nullptr ||
        !is_adjacent( z, target, false ) ||
        !z->sees( *target ) ) {
        return false;
    }
    if( !z->can_act() ) {
        return false;
    }

    z->moves -= 100;
    const bool uncanny = target->uncanny_dodge();
    if( uncanny || dodge_check( z, target ) ) {
        auto msg_type = target == &g->u ? m_warning : m_info;
        target->add_msg_player_or_npc( msg_type, _( "The %s lunges at you, but you dodge!" ),
                                       _( "The %s lunges at <npcname>, but they dodge!" ),
                                       z->name() );
        if( !uncanny ) {
            target->on_dodge( z, z->type->melee_skill * 2 );
            target->add_msg_player_or_npc( msg_type, _( "The %s lunges at you, but you dodge!" ),
                                           _( "The %s lunges at <npcname>, but they dodge!" ),
                                           z->name() );
        }
        return true;
    }
    const auto target_pos = target->bub_pos();
    const std::string target_name = target->disp_name();
    damage_instance damage( z->type->melee_damage );
    damage.mult_damage( 1.33f );
    damage.add( damage_instance( DT_STAB, dice( z->type->melee_dice, z->type->melee_sides ), rng( 5,
                                 15 ), 1.0, 0.5 ) );
    int damage_dealt = target->deal_damage( z, bodypart_id( "torso" ), damage ).total_damage();
    if( damage_dealt > 0 ) {
        auto msg_type = target == &g->u ? m_bad : m_warning;
        target->add_msg_player_or_npc( msg_type,
                                       _( "The %1$s impales yor chest for %2$d damage!" ),
                                       _( "The %1$s impales <npcname>'s chest for %2$d damage!" ),
                                       z->name(), damage_dealt );
    } else {
        target->add_msg_player_or_npc(
            _( "The %1$s attempts to burrow itself into you, but is stopped by your armor!" ),
            _( "The %1$s slashes at <npcname>'s torso, but is stopped by their armor!" ),
            z->name() );
        return true;
    }
    if( target->is_dead_state() && g->is_empty( target_pos ) &&
        target->made_of_any( Creature::cmat_flesh ) ) {
        const std::string old_name = z->name();
        const bool could_see_z = g->u.sees( *z );
        z->allow_upgrade();
        z->try_upgrade( false );
        z->setpos( target_pos );
        const std::string upgrade_name = z->name();
        const bool can_see_z_upgrade = g->u.sees( *z );
        if( could_see_z && can_see_z_upgrade ) {
            add_msg( m_warning, _( "The %1$s burrows within %2$s corpse and a %3$s emerges from the remains!" ),
                     old_name,
                     target_name, upgrade_name );
        } else if( could_see_z ) {
            add_msg( m_warning, _( "The %1$s burrows within %2$s corpse!" ), old_name, target_name );
        } else if( can_see_z_upgrade ) {
            add_msg( m_warning, _( "A %1$s emerges from %2$s corpse!" ), upgrade_name, target_name );
        }
    }
    return true;
}

bool mattack::leech_spawner( monster *z )
{
    Creature *target = z->attack_target();
    const bool u_see = g->u.sees( *z );
    std::list<monster *> allies;
    for( monster &candidate : g->all_monsters() ) {
        if( candidate.in_species( LEECH_PLANT ) && !candidate.has_flag( MF_IMMOBILE ) ) {
            allies.push_back( &candidate );
        }
    }
    // Only propagate if you see a target or are the current queen
    if( !z->has_flag( MF_QUEEN ) && target == nullptr ) {
        return false;
    }
    if( allies.size() > 30 ) {
        return false;
    }
    const int monsters_spawned = rng( 1, 4 );
    const mtype_id monster_type = one_in( 3 ) ? mon_leech_root_runner : mon_leech_root_drone;
    for( int i = 0; i < monsters_spawned; i++ ) {
        if( monster *const new_mon = g->place_critter_around( monster_type, z->bub_pos(), 1 ) ) {
            if( u_see ) {
                add_msg( m_warning,
                         _( "An egg pod ruptures and a %s crawls out from the remains!" ), new_mon->name() );
            }
            if( one_in( 10 ) && z->has_flag( MF_QUEEN ) ) {
                z->poly( mon_leech_stalk );
                if( u_see ) {
                    add_msg( m_warning,
                             _( "Resplendent fronds emerge from the still intact pods!" ) );
                }
                return true;
            }
        }
    }
    // If egg pod or other non-queen source of this attack, die off from doing this
    if( !z->has_flag( MF_QUEEN ) ) {
        z->set_hp( 0 );
    }
    return true;
}

bool mattack::mon_leech_evolution( monster *z )
{
    const bool u_see = g->u.sees( *z );
    const bool is_queen = z->has_flag( MF_QUEEN );
    std::list<monster *> queens;
    for( monster &candidate : g->all_monsters() ) {
        if( candidate.in_species( LEECH_PLANT ) && candidate.has_flag( MF_QUEEN ) &&
            rl_dist( z->bub_pos(), candidate.bub_pos() ) < 45 ) {
            queens.push_back( &candidate );
        }
    }
    if( !is_queen ) {
        if( queens.empty() ) {
            z->poly( mon_leech_blossom );
            z->set_hp( z->get_hp_max() );
            if( u_see ) {
                add_msg( m_warning,
                         _( "The %s blooms into flowers!" ), z->name() );
            }
        }
    }
    return true;
}

bool mattack::tindalos_teleport( monster *z )
{
    Creature *target = z->attack_target();
    if( target == nullptr ) {
        return false;
    }
    if( one_in( 7 ) ) {
        if( monster *const afterimage = g->place_critter_around( mon_hound_tindalos_afterimage,
                                        z->bub_pos(),
                                        1 ) ) {
            z->moves -= 140;
            afterimage->make_ally( *z );
            if( g->u.sees( *z ) ) {
                add_msg( m_warning,
                         _( "The hound's movements chaotically rewind as a living afterimage splits from it!" ) );
            }
        }
    }
    const int distance_to_target = rl_dist( z->bub_pos(), target->bub_pos() );
    const tripoint_bub_ms oldpos = z->bub_pos();
    if( distance_to_target > 5 ) {
        for( const tripoint_bub_ms &dest : g->m.points_in_radius( target->bub_pos(), 4 ) ) {
            if( g->m.is_cornerfloor( dest ) ) {
                if( g->is_empty( dest ) ) {
                    z->setpos( dest );
                    // Not teleporting if it means losing sight of our current target
                    if( z->sees( *target ) ) {
                        g->m.add_field( oldpos, fd_tindalos_rift, 2 );
                        g->m.add_field( dest, fd_tindalos_rift, 2 );
                        if( g->u.sees( *z ) ) {
                            add_msg( m_bad, _( "The %s dissipates and reforms close by." ), z->name() );
                        }
                        return true;
                    }
                }
            }
        }
        // couldn't teleport without losing sight of target
        z->setpos( oldpos );
        return true;
    }
    return true;
}

bool mattack::flesh_tendril( monster *z )
{
    Creature *target = z->attack_target();
    sound_event se;
    se.origin = z->bub_pos();
    se.category = sounds::sound_t::alert;
    se.from_monster = true;
    se.monfaction = z->faction.id();
    se.faction = faction_id( "no_faction" );
    if( target == nullptr || !z->sees( *target ) ) {
        if( one_in( 70 ) ) {
            add_msg( _( "The floor trembles underneath your feet." ) );
            z->moves -= 200;
            se.volume = 120;
            se.description = _( "a deafening roar!" );
            se.id = "shout";
            se.variant = "roar";
            sounds::sound( se );
        }
        return false;
    }

    const int distance_to_target = rl_dist( z->bub_pos(), target->bub_pos() );

    // the monster summons stuff to fight you
    if( distance_to_target > 3 && one_in( 12 ) ) {
        mtype_id spawned = mon_zombie_gasbag_crawler;
        if( one_in( 2 ) ) {
            spawned = mon_zombie_gasbag_impaler;
        }
        if( monster *const summoned = g->place_critter_around( spawned, z->bub_pos(), 1 ) ) {
            z->moves -= 100;
            summoned->make_ally( *z );
            g->m.propagate_field( z->bub_pos(), fd_gibs_flesh, 75, 1 );
            if( g->u.sees( *z ) ) {
                add_msg( m_warning, _( "A %s struggles to pull itself free from the %s!" ), summoned->name(),
                         z->name() );
            }
        }
        return true;
    }

    if( ( distance_to_target == 2 || distance_to_target == 3 ) && one_in( 4 ) ) {
        //it pulls you towards itself and then knocks you away
        bool pulled = ranged_pull( z );
        if( pulled && one_in( 4 ) ) {
            se.volume = 120;
            se.description = _( "a deafening roar!" );
            se.id = "shout";
            se.variant = "roar";
            sounds::sound( se );
        }
        return pulled;
    }

    if( distance_to_target <= 1 ) {
        if( one_in( 8 ) ) {
            g->fling_creature( target, coord_to_angle( z->bub_pos(), target->bub_pos() ),
                               z->type->melee_sides * z->type->melee_dice * 3 );
        } else {
            grab( z );
        }
    }

    return false;
}

bool mattack::bio_op_random_biojutsu( monster *z )
{
    int choice;
    int redo;

    if( !z->can_act() ) {
        return false;
    }

    Creature *target = z->attack_target();
    if( target == nullptr ||
        !is_adjacent( z, target, false ) ||
        !z->sees( *target ) ) {
        return false;
    }

    player *foe = dynamic_cast< player * >( target );

    do {
        choice = rng( 1, 3 );
        redo = false;

        // ignore disarm if the target isn't a "player" or isn't armed
        if( choice == 3 && foe != nullptr && !foe->is_armed() ) {
            redo = true;
        }

    } while( redo );

    switch( choice ) {
        case 1:
            bio_op_takedown( z );
            break;
        case 2:
            bio_op_impale( z );
            break;
        case 3:
            bio_op_disarm( z );
            break;
    }

    return true;
}

bool mattack::bio_op_takedown( monster *z )
{
    if( !z->can_act() ) {
        return false;
    }

    Creature *target = z->attack_target();
    // TODO: Allow drop-takedown form above
    if( target == nullptr ||
        !is_adjacent( z, target, false ) ||
        !z->sees( *target ) ) {
        return false;
    }

    bool seen = g->u.sees( *z );
    player *foe = dynamic_cast< player * >( target );
    if( seen ) {
        add_msg( _( "%1$s mechanically grabs at %2$s!" ),
                 z->disp_name( false, true ), target->disp_name() );
    }
    z->moves -= 100;

    if( target->uncanny_dodge() ) {
        return true;
    }

    // Can we dodge the attack? Uses player dodge function % chance (melee.cpp)
    if( dodge_check( z, target ) ) {
        target->add_msg_player_or_npc( _( "You dodge it!" ),
                                       _( "<npcname> dodges it!" ) );
        target->on_dodge( z, z->type->melee_skill * 2 );
        return true;
    }
    int dam = rng( 3, 9 );
    if( foe == nullptr ) {
        // Handle mons earlier - less to check for
        dam = rng( 6, 18 );
        // Always aim for the torso
        target->deal_damage( z, bodypart_id( "torso" ), damage_instance( DT_BASH, dam ) );
        // Two hits - "leg" and torso
        target->deal_damage( z, bodypart_id( "torso" ), damage_instance( DT_BASH, dam ) );
        target->add_effect( effect_downed, 3_turns );
        if( seen ) {
            add_msg( _( "%1$s slams %2$s to the ground!" ), z->disp_name( false, true ), target->disp_name() );
        }
        target->check_dead_state();
        return true;
    }
    // Yes, it has the CQC bionic.
    bodypart_str_id hit;
    if( one_in( 2 ) ) {
        hit = body_part_leg_l;
    } else {
        hit = body_part_leg_r;
    }
    // Weak kick to start with, knocks you off your footing

    //~ 1$s is the attacker, 2$s is bodypart name in accusative, 3$d is damage value.
    target->add_msg_if_player( m_bad, _( "The %1$s kicks your %2$s for %3$d damage…" ),
                               z->name(), body_part_name_accusative( hit->token ), dam );
    foe->deal_damage( z,  hit, damage_instance( DT_BASH, dam ) );
    // At this point, Judo or Tentacle Bracing can make this much less painful
    if( !foe->is_throw_immune() ) {
        if( !target->is_immune_effect( effect_downed ) ) {
            if( one_in( 4 ) ) {
                hit = body_part_head;
                // 50% damage buff for the headshot.
                dam = rng( 9, 21 );
                target->add_msg_if_player( m_bad, _( "and slams you, face first, to the ground for %d damage!" ),
                                           dam );
                foe->deal_damage( z, body_part_head.id(), damage_instance( DT_BASH, dam ) );
            } else {
                hit = body_part_torso;
                dam = rng( 6, 18 );
                target->add_msg_if_player( m_bad, _( "and slams you to the ground for %d damage!" ), dam );
                foe->deal_damage( z, body_part_torso.id(), damage_instance( DT_BASH, dam ) );
            }
            foe->add_effect( effect_downed, 3_turns );
        }
    } else if( ( !foe->is_armed() ||
                 foe->martial_arts_data->selected_has_weapon( foe->primary_weapon().typeId() ) ) &&
               !thrown_by_judo( z ) ) {
        // Saved by the tentacle-bracing! :)
        hit = body_part_torso;
        dam = rng( 3, 9 );
        target->add_msg_if_player( m_bad, _( "and slams you for %d damage!" ), dam );
        foe->deal_damage( z, bodypart_id( "torso" ), damage_instance( DT_BASH, dam ) );
    }
    target->on_hit( z, hit.id() );
    foe->check_dead_state();

    return true;
}

bool mattack::bio_op_impale( monster *z )
{
    if( !z->can_act() ) {
        return false;
    }

    Creature *target = z->attack_target();
    if( target == nullptr ||
        !is_adjacent( z, target, false ) ||
        !z->sees( *target ) ) {
        return false;
    }

    const bool seen = g->u.sees( *z );
    player *foe = dynamic_cast< player * >( target );
    if( seen ) {
        add_msg( _( "%1$s mechanically lunges at %2$s!" ),
                 z->disp_name( false, true ), target->disp_name() );
    }
    z->moves -= 100;

    if( target->uncanny_dodge() ) {
        return true;
    }

    // Can we dodge the attack? Uses player dodge function % chance (melee.cpp)
    if( dodge_check( z, target ) ) {
        target->add_msg_player_or_npc( _( "You dodge it!" ),
                                       _( "<npcname> dodges it!" ) );
        target->on_dodge( z, z->type->melee_skill * 2 );
        return true;
    }

    // Yes, it has the CQC bionic.
    int dam = rng( 8, 24 );
    bool do_bleed = false;
    int t_dam;

    if( one_in( 4 ) ) {
        dam = rng( 12, 36 ); // 50% damage buff for the crit.
        do_bleed = true;
    }

    if( foe == nullptr ) {
        // Handle mons earlier - less to check for
        target->deal_damage( z, bodypart_id( "torso" ), damage_instance( DT_STAB, dam ) );
        if( do_bleed ) {
            target->add_effect( effect_bleed, rng( 75_turns, 125_turns ), body_part_torso );
        }
        if( seen ) {
            add_msg( _( "%1$s impales %2$s!" ), z->disp_name( false, true ), target->disp_name() );
        }
        target->check_dead_state();
        return true;
    }

    const bodypart_id hit = target->get_random_body_part();

    t_dam = foe->deal_damage( z, hit, damage_instance( DT_STAB, dam ) ).total_damage();

    target->add_msg_player_or_npc( _( "The %1$s tries to impale your %s…" ),
                                   _( "The %1$s tries to impale <npcname>'s %s…" ),
                                   z->name(), body_part_name_accusative( hit->token ) );

    if( t_dam > 0 ) {
        target->add_msg_if_player( m_bad, _( "and deals %d damage!" ), t_dam );

        if( do_bleed ) {
            target->add_effect( effect_bleed, rng( 75_turns, 125_turns ), body_part_torso );
        }
    } else {
        target->add_msg_player_or_npc( _( "but fails to penetrate your armor!" ),
                                       _( "but fails to penetrate <npcname>'s armor!" ) );
    }

    target->on_hit( z, hit );
    foe->check_dead_state();

    return true;
}

bool mattack::bio_op_disarm( monster *z )
{
    if( !z->can_act() ) {
        return false;
    }

    Creature *target = z->attack_target();
    if( target == nullptr ||
        !is_adjacent( z, target, false ) ||
        !z->sees( *target ) ) {
        return false;
    }

    const bool seen = g->u.sees( *z );
    player *foe = dynamic_cast< player * >( target );

    // disarm doesn't work on creatures or unarmed targets
    if( foe == nullptr || ( foe != nullptr && !foe->is_armed() ) ) {
        return false;
    }

    if( seen ) {
        add_msg( _( "%1$s mechanically reaches for %2$s!" ),
                 z->disp_name( false, true ), target->disp_name() );
    }
    z->moves -= 100;

    if( target->uncanny_dodge() ) {
        return true;
    }

    // Can we dodge the attack? Uses player dodge function % chance (melee.cpp)
    if( dodge_check( z, target ) ) {
        target->add_msg_player_or_npc( _( "You dodge it!" ),
                                       _( "<npcname> dodges it!" ) );
        target->on_dodge( z, z->type->melee_skill * 2 );
        return true;
    }

    int mon_stat = z->type->melee_dice * z->type->melee_sides;
    int my_roll = dice( 3, 2 * mon_stat );
    my_roll += dice( 3, z->type->melee_skill );

    /** @EFFECT_STR increases chance to avoid disarm, primary stat */
    /** @EFFECT_DEX increases chance to avoid disarm, secondary stat */
    /** @EFFECT_PER increases chance to avoid disarm, secondary stat */
    /** @EFFECT_MELEE increases chance to avoid disarm */
    int their_roll = dice( 3, 2 * foe->get_str() + foe->get_dex() );
    their_roll += dice( 3, foe->get_per() );
    their_roll += dice( 3, foe->get_skill_level( skill_melee ) );

    item &it = foe->primary_weapon();

    target->add_msg_if_player( m_bad, _( "The zombie grabs your %s…" ), it.tname() );

    if( my_roll >= their_roll && !it.has_flag( flag_NO_UNWIELD ) ) {
        target->add_msg_if_player( m_bad, _( "and throws it to the ground!" ) );
        const tripoint_bub_ms tp = foe->bub_pos() + tripoint_rel_ms( rng( -1, 1 ), rng( -1, 1 ), 0 );
        g->m.add_item_or_charges( tp, it.detach( ) );
    } else {
        target->add_msg_if_player( m_good, _( "but you break its grip!" ) );
    }

    return true;
}

bool mattack::suicide( monster *z )
{
    Creature *target = z->attack_target();
    if( !within_target_range( z, target, 2 ) ) {
        return false;
    }
    z->die( z );

    return false;
}

bool mattack::kamikaze( monster *z )
{
    if( z->ammo.empty() ) {
        // We somehow lost our ammo! Toggle this special off so we stop processing
        add_msg( m_debug, "Missing ammo in kamikaze special for %s.", z->name() );
        z->disable_special( "KAMIKAZE" );
        return true;
    }

    // Get the bomb type and it's data
    const itype *bomb_type = &*z->ammo.begin()->first;
    itype_id act_bomb_type;
    int charges;
    auto usage = bomb_type->get_use( "transform" );
    if( usage == nullptr ) {
        // Invalid item usage, Toggle this special off so we stop processing
        add_msg( m_debug, "Invalid bomb transform use in kamikaze special for %s.", z->name() );
        z->disable_special( "KAMIKAZE" );
        return true;
    }
    const iuse_transform *actor = dynamic_cast<const iuse_transform *>( usage->get_actor_ptr() );
    if( actor == nullptr ) {
        // Invalid bomb item, Toggle this special off so we stop processing
        add_msg( m_debug, "Invalid bomb type in kamikaze special for %s.", z->name() );
        z->disable_special( "KAMIKAZE" );
        return true;
    }
    act_bomb_type = actor->target;
    if( actor->set_timer ) {
        charges = act_bomb_type->maximum_charges();
    } else {
        charges = actor->ammo_qty;
    }

    // HACK: HORRIBLE HACK ALERT! Remove the following code completely once we have working monster inventory processing
    if( z->has_effect( effect_countdown ) ) {
        if( z->get_effect( effect_countdown ).get_duration() == 1_turns ) {
            z->die( nullptr );
            // Timer is out, detonate
            detached_ptr<item> i_explodes = item::spawn( act_bomb_type, calendar::turn, 0 );
            i_explodes->activate();
            item::process( std::move( i_explodes ), nullptr, z->bub_pos(), false, 1 );
            return false;
        }
        return false;
    }
    // END HORRIBLE HACK

    auto use = act_bomb_type->get_use( "explosion" );
    if( use == nullptr ) {
        // Invalid active bomb item usage, Toggle this special off so we stop processing
        add_msg( m_debug, "Invalid active bomb explosion use in kamikaze special for %s.",
                 z->name() );
        z->disable_special( "KAMIKAZE" );
        return true;
    }
    const explosion_iuse *exp_actor = dynamic_cast<const explosion_iuse *>( use->get_actor_ptr() );
    if( exp_actor == nullptr ) {
        // Invalid active bomb item, Toggle this special off so we stop processing
        add_msg( m_debug, "Invalid active bomb type in kamikaze special for %s.", z->name() );
        z->disable_special( "KAMIKAZE" );
        return true;
    }

    // Get our blast radius
    int radius = -1;
    if( exp_actor->fields_radius > radius ) {
        radius = exp_actor->fields_radius;
    }
    if( exp_actor->emp_blast_radius > radius ) {
        radius = exp_actor->emp_blast_radius;
    }
    // Extra check here to avoid sqrt if not needed
    if( exp_actor->explosion ) {
        int tmp = ( exp_actor->explosion.safe_range() / 2 );
        if( tmp > radius ) {
            radius = tmp;
        }
    }
    // Flashbangs have a max range of 8
    if( exp_actor->do_flashbang && radius < 8 ) {
        radius = 8;
    }
    if( radius <= -1 ) {
        // Not a valid explosion size, toggle this special off to stop processing
        z->disable_special( "KAMIKAZE" );
        return true;
    }

    Creature *target = z->attack_target();
    if( target == nullptr ) {
        return false;
    }
    // Range is (radius + distance they expect to gain on you during the countdown)
    // We double target speed because if the player is walking and then start to run their effective speed doubles
    // .65 factor was determined experimentally to be about the factor required for players to be able to *just barely*
    // outrun the explosion if they drop everything and run.
    float factor = static_cast<float>( z->get_speed() ) / static_cast<float>( target->get_speed() * 2 );
    int range = std::max( 1, static_cast<int>( .65 * ( radius + 1 + factor * charges ) ) );

    // Check if we are in range to begin the countdown
    if( !within_target_range( z, target, range ) ) {
        return false;
    }

    // HACK: HORRIBLE HACK ALERT! Currently uses the amount of ammo as a pseudo-timer.
    // Once we have proper monster inventory item processing replace the following
    // line with the code below.
    z->add_effect( effect_countdown, 1_turns * charges + 1_turns );
    /* Replacement code here for once we have working monster inventories

    item i_explodes(act_bomb_type->id, 0);
    i_explodes.charges = charges;
    z->add_item(i_explodes);
    z->disable_special("KAMIKAZE");
    */
    // END HORRIBLE HACK

    if( g->u.sees( z->bub_pos() ) ) {
        add_msg( m_bad, _( "The %s lights up menacingly." ), z->name() );
    }

    return true;
}

struct grenade_helper_struct {
    std::string message;
    int chance = 1;
    float ammo_percentage = 1;
};

// Returns 0 if this should be retired, 1 if it was successful, and -1 if something went horribly wrong
static int grenade_helper( monster *const z, Creature *const target, const int dist,
                           const int moves, std::map<itype_id, grenade_helper_struct> data )
{
    // Can't do anything if we can't act
    if( !z->can_act() ) {
        return 0;
    }
    // Too far or we can't target them
    if( !within_target_range( z, target, dist ) ) {
        return 0;
    }
    // We need an open space for these attacks
    const auto empty_neighbors = find_empty_neighbors( *z );
    const size_t empty_neighbor_count = empty_neighbors.second;
    if( !empty_neighbor_count ) {
        return 0;
    }

    int total_ammo = 0;
    // Sum up the ammo entries to get a ratio.
    for( const auto &ammo_entry : z->type->starting_ammo ) {
        total_ammo += ammo_entry.second;
    }
    if( total_ammo == 0 ) {
        // Should never happen, but protect us from a div/0 if it does.
        return -1;
    }

    // Find how much ammo we currently have to get the total ratio
    int curr_ammo = 0;
    for( const auto &amm : z->ammo ) {
        curr_ammo += amm.second;
    }
    float rat = curr_ammo / static_cast<float>( total_ammo );

    if( curr_ammo == 0 ) {
        // We've run out of ammo, get angry and toggle the special off.
        z->anger = 100;
        return -1;
    }

    // Hey look! another weighted list!
    // Grab all attacks that pass their chance check and we've spent enough ammo for
    weighted_float_list<itype_id> possible_attacks;
    for( const auto &amm : z->ammo ) {
        if( amm.second > 0 && data[amm.first].ammo_percentage >= rat ) {
            possible_attacks.add( amm.first, 1.0 / data[amm.first].chance );
        }
    }
    itype_id att = *possible_attacks.pick();

    z->moves -= moves;
    z->ammo[att]--;

    // if the player can see it
    if( g->u.sees( *z ) ) {
        if( data[att].message.empty() ) {
            add_msg( m_debug, "Invalid ammo message in grenadier special." );
        } else {
            add_msg( m_bad, data[att].message, z->name() );
        }
    }

    // Get our monster type
    const use_function *usage = att->get_use( "place_monster" );
    if( usage == nullptr ) {
        // Invalid bomb item usage, Toggle this special off so we stop processing
        add_msg( m_debug, "Invalid bomb item usage in grenadier special for %s.", z->name() );
        return -1;
    }
    auto *actor = dynamic_cast<const place_monster_iuse *>( usage->get_actor_ptr() );
    if( actor == nullptr ) {
        // Invalid bomb item, Toggle this special off so we stop processing
        add_msg( m_debug, "Invalid bomb type in grenadier special for %s.", z->name() );
        return -1;
    }

    const auto where = empty_neighbors.first[get_random_index( empty_neighbor_count )];

    if( monster *const hack = g->place_critter_at( actor->mtypeid, where ) ) {
        hack->make_ally( *z );
    }
    return 1;
}

bool mattack::grenadier( monster *const z )
{
    // Build our grenade map
    std::map<itype_id, grenade_helper_struct> grenades;
    // Grenades
    grenades[itype_bot_pacification_hack].message =
        _( "The %s deploys a pacification hack!" );
    // Flashbangs
    grenades[itype_bot_flashbang_hack].message =
        _( "The %s deploys a flashbang hack!" );
    // Gasbombs
    grenades[itype_bot_gasbomb_hack].message =
        _( "The %s deploys a tear gas hack!" );
    // C-4
    grenades[itype_bot_c4_hack].message = _( "The %s buzzes and deploys a C-4 hack!" );
    grenades[itype_bot_c4_hack].chance = 8;

    // Only can actively target the player right now. Once we have the ability to grab targets that we aren't
    // actively attacking change this to use that instead.
    Creature *const target = static_cast<Creature *>( &g->u );
    if( z->attitude_to( *target ) == Attitude::A_FRIENDLY ) {
        return false;
    }
    int ret = grenade_helper( z, target, 30, 60, grenades );
    if( ret == -1 ) {
        // Something broke badly, disable our special
        z->disable_special( "GRENADIER" );
    }
    return true;
}

bool mattack::grenadier_elite( monster *const z )
{
    // Build our grenade map
    std::map<itype_id, grenade_helper_struct> grenades;
    // Grenades
    grenades[itype_bot_grenade_hack].message = _( "The %s deploys a grenade hack!" );
    // Flashbangs
    grenades[itype_bot_flashbang_hack].message =
        _( "The %s deploys a flashbang hack!" );
    // Gasbombs
    grenades[itype_bot_gasbomb_hack].message = _( "The %s deploys a tear gas hack!" );
    // C-4
    grenades[itype_bot_c4_hack].message = _( "The %s buzzes and deploys a C-4 hack!" );
    grenades[itype_bot_c4_hack].chance = 8;
    grenades[itype_bot_c4_hack].ammo_percentage = .75;
    // Mininuke
    grenades[itype_bot_mininuke_hack].message =
        _( "A klaxon blares from %s as it deploys a mininuke hack!" );
    grenades[itype_bot_mininuke_hack].chance = 50;
    grenades[itype_bot_mininuke_hack].ammo_percentage = .75;

    // Only can actively target the player right now. Once we have the ability to grab targets that we aren't
    // actively attacking change this to use that instead.
    Creature *const target = static_cast<Creature *>( &g->u );
    if( z->attitude_to( *target ) == Attitude::A_FRIENDLY ) {
        return false;
    }
    int ret = grenade_helper( z, target, 30, 60, grenades );
    if( ret == -1 ) {
        // Something broke badly, disable our special
        z->disable_special( "GRENADIER_ELITE" );
    }

    return true;
}

bool mattack::stretch_attack( monster *z )
{
    if( !z->can_act() ) {
        return false;
    }

    Creature *target = z->attack_target();
    if( target == nullptr ) {
        return false;
    }

    int distance = rl_dist( z->bub_pos(), target->bub_pos() );
    if( distance < 2 || distance > 3 || !z->sees( *target ) ) {
        return false;
    }

    int dam = rng( 5, 10 );
    z->moves -= 100;
    auto prev_point = z->bub_pos();
    bool bounce = false;
    for( auto &pnt : g->m.find_clear_path( z->bub_pos(), target->bub_pos() ) ) {
        if( g->m.obstructed_by_vehicle_rotation( prev_point, pnt ) ) {
            bounce = true;
            //50% chance of bouncing off each intervening tile
            if( one_in( 2 ) ) {
                pnt.x() = prev_point.x();
            } else {
                pnt.y() = prev_point.y();
            }
        }
        if( bounce || g->m.impassable( pnt ) ) {
            target->add_msg_player_or_npc( _( "The %1$s thrusts its arm at you, but bounces off the %2$s." ),
                                           _( "The %1$s thrusts its arm at <npcname>, but bounces off the %2$s." ),
                                           z->name(), g->m.obstacle_name( pnt ) );
            return true;
        }

        prev_point = pnt;

    }

    auto msg_type = target == &g->u ? m_warning : m_info;
    target->add_msg_player_or_npc( msg_type,
                                   _( "The %s thrusts its arm at you, stretching to reach you from afar." ),
                                   _( "The %s thrusts its arm at <npcname>." ),
                                   z->name() );
    if( dodge_check( z, target ) || g->u.uncanny_dodge() ) {
        target->add_msg_player_or_npc( msg_type, _( "You evade the stretched arm and it sails past you!" ),
                                       _( "<npcname> evades the stretched arm!" ) );
        target->on_dodge( z, z->type->melee_skill * 2 );
        //takes some time to retract the arm
        z->moves -= 150;
        return true;
    }

    const bodypart_id hit = target->get_random_body_part();
    dam = target->deal_damage( z, hit, damage_instance( DT_STAB, dam ) ).total_damage();

    if( dam > 0 ) {
        auto msg_type = target == &g->u ? m_bad : m_info;
        target->add_msg_player_or_npc( msg_type,
                                       //~ 1$s is monster name, 2$s bodypart in accusative
                                       _( "The %1$s's arm pierces your %2$s!" ),
                                       //~ 1$s is monster name, 2$s bodypart in accusative
                                       _( "The %1$s arm pierces <npcname>'s %2$s!" ),
                                       z->name(),
                                       body_part_name_accusative( hit->token ) );

        target->check_dead_state();
    } else {
        target->add_msg_player_or_npc( _( "The %1$s arm hits your %2$s, but glances off your armor!" ),
                                       _( "The %1$s hits <npcname>'s %2$s, but glances off armor!" ),
                                       z->name(),
                                       body_part_name_accusative( hit->token ) );
    }

    target->on_hit( z, hit );

    return true;
}

bool mattack::zombie_fuse( monster *z )
{
    // Don't max out fusion while just vibing away from targets.
    Creature *target = z->attack_target();
    if( target == nullptr || !z->sees( *target ) ) {
        return false;
    }
    monster *critter = nullptr;
    for( const tripoint_bub_ms &p : g->m.points_in_radius( z->bub_pos(), 1 ) ) {
        critter = g->critter_at<monster>( p );
        if( critter != nullptr && critter->faction == z->faction
            && critter != z && critter->get_size() <= z->get_size() ) {
            break;
        }
    }

    if( critter == nullptr || ( z->has_effect( effect_grown_of_fuse ) &&
                                ( z->get_hp() + critter->get_hp() > z->get_hp_max() + z->get_effect(
                                      effect_grown_of_fuse ).get_max_intensity() ) ) ) {
        return false;
    }
    if( g->u.sees( *z ) ) {
        add_msg( _( "The %1$s fuses with the %2$s." ),
                 critter->name(),
                 z->name() );
    }
    z->moves -= 200;
    z->add_effect( effect_grown_of_fuse, 10_days, bodypart_str_id::NULL_ID(),
                   critter->get_hp_max() + z->get_effect( effect_grown_of_fuse ).get_intensity() );
    z->heal( critter->get_hp(), true );
    critter->death_drops = false;
    critter->die( z );
    return true;
}

bool mattack::doot( monster *z )
{
    if( z->type->monster_weapon && z->has_effect( effect_monster_disarmed ) ) {
        return false;
    }
    z->moves -= 300;
    if( g->u.sees( *z ) ) {
        add_msg( _( "The %s doots its trumpet!" ), z->name() );
    }
    int spooks = 0;
    for( const tripoint_bub_ms &spookyscary : g->m.points_in_radius( z->bub_pos(), 2 ) ) {
        if( !g->is_empty( spookyscary ) ) {
            continue;
        }
        const int dist = rl_dist( z->bub_pos(), spookyscary );
        if( ( one_in( dist + 3 ) || spooks == 0 ) && spooks < 5 ) {
            if( g->u.sees( *z ) ) {
                add_msg( _( "A spooky skeleton rises from the ground!" ) );
            }
            g->place_critter_at( mon_zombie_skeltal_minion, spookyscary );
            spooks++;
            continue;
        }
    }
    sound_event se;
    se.origin = z->bub_pos();
    se.volume = 140;
    se.category = sounds::sound_t::music;
    se.description = _( "DOOT." );
    se.from_monster = true;
    se.monfaction = z->faction.id();
    se.faction = faction_id( "no_faction" );
    se.id = "music_instrument";
    se.variant = "trumpet";
    sounds::sound( se );
    return true;
}

bool mattack::dodge_check( monster *z, Creature *target )
{
    ///\EFFECT_DODGE increases chance of dodging, vs their melee skill
    float dodge = std::max( target->get_dodge() - rng( 0, z->get_hit() ), 0.0f );
    return rng( 0, 10000 ) < 10000 / ( 1 + 99 * std::exp( -.6 * dodge ) );
}
