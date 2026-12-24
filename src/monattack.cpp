#include "monattack.h"

#include "avatar.h"
#include "game/bodypart.h"
#include "calendar.h"
#include "character.h"
#include "creature.h"
#include "game/damage.h"
#include "debug.h"
#include "flag.h"
#include "game.h"
#include "item.h"
#include "itype.h"
#include "math/line.h"
#include "map/map.h"
#include "map/mapdata.h"
#include "map/utils/map_functions.h"
#include "item/material.h"
#include "messages.h"
#include "mondefense.h"
#include "monster.h"
#include "mtype.h"
#include "npc.h"
#include "output.h"
#include "player.h"
#include "rng.h"
#include "translations.h"
#include "type_id.h"

#include <algorithm>
#include <cmath>

static const activity_id ACT_RELOAD( "ACT_RELOAD" );

static const efftype_id effect_downed( "downed" );
static const efftype_id effect_monster_disarmed( "monster_disarmed" );

static const skill_id skill_melee( "melee" );
static const skill_id skill_unarmed( "unarmed" );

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

bool mattack::none( monster * )
{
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

/// Lets a target that is immune to throws flip an attacking monster to the ground.
auto mattack::thrown_by_judo( monster *z ) -> bool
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
                // The flip shocks the arms of the player.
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

bool mattack::dodge_check( monster *z, Creature *target )
{
    ///\EFFECT_DODGE increases chance of dodging, vs their melee skill
    float dodge = std::max( target->get_dodge() - rng( 0, z->get_hit() ), 0.0f );
    return rng( 0, 10000 ) < 10000 / ( 1 + 99 * std::exp( -.6 * dodge ) );
}
