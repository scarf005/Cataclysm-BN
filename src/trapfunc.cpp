#include "trap.h"

#include "catalua.h"
#include "catalua/catalua_icallback_actor.h"
#include "debug.h"
#include "map/map.h"

#include <string>

auto trapfunc::none( const tripoint_bub_ms &, Creature *, item * ) -> bool { return false; }

auto trapfunc::lua( const tripoint_bub_ms &p, Creature *target, item * ) -> bool
{
    // Keep a copy for the last callback even when the action removes the trap.
    auto &here = get_map();
    auto trap = here.tr_at( p );
    if( const auto *cb = trap.lua_callbacks ) {
        if( !cb->call_can_trigger( target, trap, p ) ) {
            return false;
        }
        cb->call_on_trigger( target, trap, p );
    }
    trap.trigger_aftermath( here, p );
    if( const auto *cb = trap.lua_callbacks ) {
        cb->call_on_trigger_aftermath( target, trap, p );
    }
    return true;
}

auto trap_function_from_string( const std::string &function_name ) -> trap_function
{
    if( function_name == "none" ) {
        return trapfunc::none;
    }
    if( function_name == "lua" ) {
        return trapfunc::lua;
    }
    if( !cata::has_lua_trap( function_name ) ) {
        debugmsg( "Could not find a trap action '%s'!", function_name );
        return trapfunc::none;
    }
    return [function_name]( const tripoint_bub_ms & p, Creature * c, item * ) {
        return cata::run_lua_trap( { .action = function_name, .who = c, .pos = p } );
    };
}
