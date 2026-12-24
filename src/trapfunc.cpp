#include "avatar.h"
#include "catalua.h"
#include "catalua/catalua_icallback_actor.h"
#include "character.h"
#include "character_functions.h"
#include "creature.h"
#include "debug.h"
#include "enums.h"
#include "game.h"
#include "int_id.h"
#include "item.h"
#include "magic/magic.h"
#include "map/map.h"
#include "map_iterator.h"
#include "mapgen/mapgen.h"
#include "messages.h"
#include "monster.h"
#include "npc.h"
#include "output.h"
#include "player.h"
#include "math/point.h"
#include "rng.h"
#include "translations.h"
#include "trap.h" // IWYU pragma: associated

#include <string>
#include <unordered_map>
#include <vector>

static const bionic_id bio_shock_absorber( "bio_shock_absorber" );

static const trait_id trait_WINGS_BIRD( "WINGS_BIRD" );
static const trait_id trait_WINGS_BUTTERFLY( "WINGS_BUTTERFLY" );
static const trait_id trait_WEB_RAPPEL( "WEB_RAPPEL" );

bool trapfunc::none( const tripoint_bub_ms &, Creature *, item * )
{
    return false;
}

bool trapfunc::ledge( const tripoint_bub_ms &p, Creature *c, item * )
{
    if( c == nullptr ) {
        return false;
    }
    monster *m = dynamic_cast<monster *>( c );
    if( m != nullptr && m->flies() ) {
        return false;
    }

    int height = 0;
    auto where = p;
    auto below = where;
    below.z()--;
    while( g->m.valid_move( where, below, false, true ) ) {
        where.z()--;
        if( g->critter_at( where ) != nullptr ) {
            where.z()++;
            break;
        }

        below.z()--;
        height++;
    }

    if( height == 0 && c->is_player() ) {
        // For now just special case player, NPCs don't "zedwalk"
        Creature *critter = g->critter_at( below, true );
        if( critter == nullptr || !critter->is_monster() ) {
            return false;
        }

        std::vector<tripoint_bub_ms> valid;
        for( const tripoint_bub_ms &pt : g->m.points_in_radius( below, 1 ) ) {
            if( g->is_empty( pt ) ) {
                valid.push_back( pt );
            }
        }

        if( valid.empty() ) {
            critter->setpos( c->bub_pos() );
            add_msg( m_bad, _( "You fall down under %s!" ), critter->disp_name() );
        } else {
            critter->setpos( random_entry( valid ) );
        }

        height++;
        where.z()--;
    } else if( height == 0 ) {
        return false;
    }

    c->add_msg_if_npc( _( "<npcname> falls down a level!" ) );
    player *pl = dynamic_cast<player *>( c );
    if( pl == nullptr ) {

        //Special case: monster falling is a mount
        //Move player down beforehand to avoid player being dismounted midair
        if( g->u.is_mounted() && g->u.mounted_creature.get() == c ) {
            g->u.setpos( where );
        }
        c->setpos( where );
        c->impact( height * 10, where );
        g->m.tr_at( p ).trigger_aftermath( g->m, p );
        return true;
    }

    if( pl->is_player() ) {
        if( character_funcs::can_fly( *pl->as_character() ) ) {
            return false;
        } else {
            add_msg( m_bad, vgettext( "You fall down %d story!", "You fall down %d stories!", height ),
                     height );
            g->vertical_move( -height, true );
        }
    } else {
        pl->setpos( where );
    }
    if( pl->has_trait( trait_WINGS_BIRD ) || ( one_in( 2 ) &&
            pl->has_trait( trait_WINGS_BUTTERFLY ) ) ) {
        pl->add_msg_player_or_npc( _( "You flap your wings and flutter down gracefully." ),
                                   _( "<npcname> flaps their wings and flutters down gracefully." ) );
    } else if( pl->has_trait( trait_WEB_RAPPEL ) ) {
        pl->add_msg_player_or_npc( _( "You quickly spin a line of silk and rappel down." ),
                                   _( "<npcname> quickly spins a line of silk and rappels down." ) );
    } else if( pl->has_active_bionic( bio_shock_absorber ) ) {
        pl->add_msg_if_player( m_info,
                               _( "You hit the ground hard, but your shock absorbers handle the impact admirably!" ) );
    } else {
        pl->impact( height * 30, where );
    }
    g->m.tr_at( p ).trigger_aftermath( g->m, p );
    return true;
}

// Don't use trigger_aftermath here because no idea what the map might regen into or if it will remove the trap.
bool trapfunc::map_regen( const tripoint_bub_ms &p, Creature *c, item * )
{
    if( c ) {
        player *n = dynamic_cast<player *>( c );
        if( n ) {
            map &here = get_map();
            n->add_msg_if_player( m_warning, _( "Your surroundings shift!" ) );
            tripoint_abs_omt omt_pos = n->abs_omt_pos();
            const std::string &regen_mapgen = here.tr_at( p ).map_regen_target();
            here.remove_trap( p );
            if( !mapgen::run_update( { .id = regen_mapgen, .pos = omt_pos } ) ) {
                popup( _( "Failed to generate the new map" ) );
                return false;
            }
            here.set_seen_cache_dirty( p );
            here.set_transparency_cache_dirty( p.z() );
            return true;
        }
    }
    return false;
}

bool trapfunc::cast_spell( const tripoint_bub_ms &p, Creature *critter, item * )
{
    if( critter == nullptr ) {
        return false;
    }
    critter->add_msg_player_or_npc( m_bad, _( "You trigger a %s!" ), _( "<npcname> triggers a %s!" ),
                                    g->m.tr_at( p ).name() );
    const spell trap_spell = g->m.tr_at( p ).spell_data.get_spell( 0 );
    npc dummy;
    dummy.spawn_at_sm( project_to<coords::sm>( critter->abs_pos() ) );
    trap_spell.cast_all_effects( dummy, critter->bub_pos() );
    trap_spell.make_sound( p, dummy );
    g->m.tr_at( p ).trigger_aftermath( g->m, p );
    return true;
}

static auto lua_trap_can_trigger_check( const Creature *target, const trap &trap,
                                        const tripoint_bub_ms &loc ) -> bool
{
    // Lua itrap can_trigger prevents triggering when returning false
    if( const auto *itrap_cb = trap.lua_callbacks ) {
        if( !itrap_cb->call_can_trigger( target, trap, loc ) ) {
            return false;
        }
    }
    return true;
}

static auto lua_trap_on_trigger( Creature *target, trap &trap, const tripoint_bub_ms &loc ) -> void
{
    if( const auto *itrap_cb = trap.lua_callbacks ) {
        itrap_cb->call_on_trigger( target, trap, loc );
    }
}

static auto lua_trap_on_trigger_aftermath( Creature *target, trap &trap,
        const tripoint_bub_ms &loc ) -> void
{
    if( const auto *itrap_cb = trap.lua_callbacks ) {
        itrap_cb->call_on_trigger_aftermath( target, trap, loc );
    }
}

bool trapfunc::lua( const tripoint_bub_ms &p, Creature *target, item * )
{
    // The target may be a monster, which is not a Character, or null if an item set the trap off.
    auto trap = g->m.tr_at( p );
    if( !lua_trap_can_trigger_check( target, trap, p ) ) {
        return false;
    }
    lua_trap_on_trigger( target, trap, p );

    // This is to respect other json fields, like remove_on_trigger
    trap.trigger_aftermath( g->m, p );

    lua_trap_on_trigger_aftermath( target, trap, p );
    return true;
}

auto trap_function_from_string( const std::string &function_name ) -> trap_function
{
    static const std::unordered_map<std::string, trap_function> funmap = {{
            { "none", trapfunc::none },
            { "ledge", trapfunc::ledge },
            { "map_regen", trapfunc::map_regen },
            { "spell", trapfunc::cast_spell },
            { "lua", trapfunc::lua }
        }
    };

    const auto iter = funmap.find( function_name );
    if( iter != funmap.end() ) {
        return iter->second;
    }

    if( !cata::has_lua_trap( function_name ) ) {
        debugmsg( "Could not find a trap action '%s'!", function_name );
        return trapfunc::none;
    }
    return [function_name]( const tripoint_bub_ms & p, Creature * c, item * ) {
        return cata::run_lua_trap( { .action = function_name, .who = c, .pos = p } );
    };
}
