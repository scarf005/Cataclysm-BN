#pragma once

#include "catalua_sol_fwd.h"

#include <string>
#include <vector>

class JsonObject;
class JsonOut;

namespace cata
{

/// A value that a save cannot hold, or that a load cannot read.
struct lua_loss {
    /// The keys that lead to it.
    std::string path;
    /// Empty if a message told it already.
    std::string reason;
};

/// Leaves out and returns the pairs that no load could read. The rest is always valid JSON.
[[nodiscard]] auto write_lua_table( const sol::table &t, JsonOut &jsout ) -> std::vector<lua_loss>;
/// Leaves out and returns the pairs that it cannot read.
[[nodiscard]] auto read_lua_table( const sol::table &t,
                                   const JsonObject &obj ) -> std::vector<lua_loss>;
auto list_of_losses( const std::vector<lua_loss> &lost ) -> std::string;

/// Older versions wrote infinity and NaN into lua_state.json, which is no JSON. With this text only
/// those values are lost.
auto without_bare_numbers( std::string text ) -> std::string;

// The same two for a caller that has no better name for the table. They tell what is lost.
void serialize_lua_table( const sol::table &t, JsonOut &jsout );
void deserialize_lua_table( sol::table t, JsonObject &obj );

} // namespace cata


