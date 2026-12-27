#include "mondeath.h"

#include "catalua.h"

auto mdeath::exists( const std::string &id ) -> bool { return cata::has_lua_death( id ); }

auto mdeath::run( const std::string &id, monster &z ) -> void { cata::run_lua_death( id, z ); }
