#include "catalua_serde.h"

#include "catalua_bindings_coords_common.h"
#include "catalua/catalua_impl.h"
#include "catalua_sol.h"
#include "debug.h"
#include "json.h"
#include "utils/string_formatter.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>
#include <ranges>
#include <sstream>
#include <string>
#include <string_view>
#include <stdexcept>
#include <utility>
#include <vector>

namespace cata
{
namespace
{

constexpr auto point_coord_kind = std::string_view { "PointCoord" };
constexpr auto tripoint_coord_kind = std::string_view { "TripointCoord" };

auto serialize_lua_coord_kind( const std::string_view kind, JsonOut &jsout ) -> void
{
    jsout.member_as_string( "type", "userdata" );
    jsout.member_as_string( "kind", std::string( kind ) );
    jsout.member( "data" );
}

auto serialize_lua_point_coord_data( const detail::lua_coords::lua_point_coord &coord,
                                     JsonOut &jsout ) -> void
{
    jsout.start_object();
    jsout.member_as_string( "origin",
                            std::string( detail::lua_coords::origin_lua_name( coord.origin ) ) );
    jsout.member_as_string( "scale", std::string( detail::lua_coords::scale_lua_name( coord.scale ) ) );
    jsout.member( "raw" );
    coord.raw.serialize( jsout );
    jsout.end_object();
}

auto serialize_lua_tripoint_coord_data( const detail::lua_coords::lua_tripoint_coord &coord,
                                        JsonOut &jsout ) -> void
{
    jsout.start_object();
    jsout.member_as_string( "origin",
                            std::string( detail::lua_coords::origin_lua_name( coord.origin ) ) );
    jsout.member_as_string( "scale", std::string( detail::lua_coords::scale_lua_name( coord.scale ) ) );
    jsout.member( "raw" );
    coord.raw.serialize( jsout );
    jsout.end_object();
}

auto try_serialize_lua_coord( const sol::object &val, JsonOut &jsout ) -> bool
{
    if( val.is<detail::lua_coords::lua_point_coord>() ) {
        serialize_lua_coord_kind( point_coord_kind, jsout );
        serialize_lua_point_coord_data( val.as<detail::lua_coords::lua_point_coord>(), jsout );
        return true;
    }
    if( val.is<detail::lua_coords::lua_tripoint_coord>() ) {
        serialize_lua_coord_kind( tripoint_coord_kind, jsout );
        serialize_lua_tripoint_coord_data( val.as<detail::lua_coords::lua_tripoint_coord>(), jsout );
        return true;
    }
    return false;
}

auto deserialize_lua_point_coord_data( const JsonObject &data ) ->
std::optional<detail::lua_coords::lua_point_coord>
{
    const auto origin = detail::lua_coords::parse_origin( data.get_string( "origin" ) );
    const auto scale = detail::lua_coords::parse_scale( data.get_string( "scale" ) );
    if( !origin || !scale ) {
        debugmsg( "Failed to deserialize PointCoord: invalid coordinate kind." );
        return std::nullopt;
    }

    auto raw = point{};
    if( !data.read( "raw", raw ) ) {
        debugmsg( "Failed to deserialize PointCoord: missing raw coordinate." );
        return std::nullopt;
    }

    try {
        return detail::lua_coords::make_point_coord( *origin, *scale, raw );
    } catch( const std::exception &err ) {
        debugmsg( "Failed to deserialize PointCoord: %s", err.what() );
        return std::nullopt;
    }
}

auto deserialize_lua_tripoint_coord_data( const JsonObject &data ) ->
std::optional<detail::lua_coords::lua_tripoint_coord>
{
    const auto origin = detail::lua_coords::parse_origin( data.get_string( "origin" ) );
    const auto scale = detail::lua_coords::parse_scale( data.get_string( "scale" ) );
    if( !origin || !scale ) {
        debugmsg( "Failed to deserialize TripointCoord: invalid coordinate kind." );
        return std::nullopt;
    }

    auto raw = tripoint{};
    if( !data.read( "raw", raw ) ) {
        debugmsg( "Failed to deserialize TripointCoord: missing raw coordinate." );
        return std::nullopt;
    }

    try {
        return detail::lua_coords::make_tripoint_coord( *origin, *scale, raw );
    } catch( const std::exception &err ) {
        debugmsg( "Failed to deserialize TripointCoord: %s", err.what() );
        return std::nullopt;
    }
}

auto deserialize_lua_coord( sol::state_view lua, const JsonObject &jo,
                            const std::string &kind ) -> sol::object
{
    const auto data = jo.get_object( "data" );
    if( kind == point_coord_kind ) {
        const auto coord = deserialize_lua_point_coord_data( data );
        if( coord ) {
            return sol::make_object( lua, *coord );
        }
    } else if( kind == tripoint_coord_kind ) {
        const auto coord = deserialize_lua_tripoint_coord_data( data );
        if( coord ) {
            return sol::make_object( lua, *coord );
        }
    }
    return sol::nil;
}

} // namespace

namespace
{

/// What stands in for infinity and NaN of old saves.
constexpr auto bare_number_type = std::string_view { "bare_number" };

struct lua_table_writer {
    JsonOut &jsout;
    /// The tables around the current one.
    std::vector<sol::table> stack;
    /// The keys that lead to the current table.
    std::string path;
    std::vector<lua_loss> lost;
};

auto name_of_key( const sol::object &key ) -> std::string
{
    switch( key.get_type() ) {
        case sol::type::string:
            return key.as<std::string>();
        case sol::type::number:
            return string_format( "%g", key.as<double>() );
        default:
            return "(" + sol::type_name( key.lua_state(), key.get_type() ) + ")";
    }
}

auto is_lua_coord( const sol::object &val ) -> bool
{
    return val.is<detail::lua_coords::lua_point_coord>() ||
           val.is<detail::lua_coords::lua_tripoint_coord>();
}

/// Scripts can keep any bytes in a string.
auto is_text( const std::string &val ) -> bool
{
    if( std::ranges::all_of( val, []( const char c ) { return static_cast<unsigned char>( c ) < 0x80; } ) ) {
        return true;
    }
    auto trial = std::stringstream{};
    JsonOut( trial ).write( val );
    try {
        return JsonIn( trial ).get_string() == val;
    } catch( const JsonError & ) {
        return false;
    }
}

/// Why no later load could read it, or an empty text.
auto why_not_saved( const sol::object &val, const std::vector<sol::table> &stack ) -> std::string
{
    switch( val.get_type() ) {
        case sol::type::boolean:
            return {};
        case sol::type::string:
            return is_text( val.as<std::string>() ) ? "" : "JSON has only text in UTF-8.";
        case sol::type::number:
            return std::isfinite( val.as<double>() ) ? "" : "JSON has no infinity and no NaN.";
        case sol::type::table:
            return std::ranges::contains( stack, val.as<sol::table>() ) ?
                   "Tried to serialize recursive table structure." : "";
        case sol::type::userdata: {
            const auto luna_type = get_luna_type( val );
            if( !luna_type ) {
                return "Tried to serialize usertype that was not registered with luna.";
            }
            if( is_lua_coord( val ) ) {
                return {};
            }
            const sol::protected_function serialize_func = val.as<sol::table>()["serialize"];
            if( !serialize_func ) {
                return "Tried to serialize usertype that does not allow serialization.";
            }
            // A failure in the middle would leave a file that is no JSON.
            try {
                auto trial = std::stringstream{};
                auto trial_out = JsonOut( trial );
                const sol::protected_function_result res = serialize_func( val, trial_out );
                if( !res.valid() ) {
                    const sol::error err = res;
                    throw std::runtime_error( err.what() );
                }
                JsonIn( trial ).skip_value();
            } catch( const std::exception &err ) {
                return string_format( "Failed to serialize type '%s': %s", *luna_type, err.what() );
            }
            return {};
        }
        default:
            return "Unsupported type encountered when serializing Lua table.";
    }
}

auto write_table( const sol::table &t, lua_table_writer &out ) -> void;

/// Call it only for what why_not_saved() has nothing against.
auto write_object( const sol::object &val, lua_table_writer &out ) -> void
{
    auto &jsout = out.jsout;
    jsout.start_object();
    switch( val.get_type() ) {
        case sol::type::boolean: {
            jsout.member_as_string( "type", "bool" );
            jsout.member( "data" );
            jsout.write( val.as<bool>() );
            break;
        }
        case sol::type::number: {
            // There's no clear difference in JSON between int and float,
            // so we have to be explicit to avoid subtle errors down the line
            if( is_number_integer( val.lua_state(), val ) ) {
                jsout.member_as_string( "type", "int" );
                jsout.member( "data" );
                jsout.write( val.as<int64_t>() );
            } else {
                jsout.member_as_string( "type", "float" );
                jsout.member( "data" );
                jsout.write( val.as<double>() );
            }
            break;
        }
        case sol::type::string: {
            jsout.member_as_string( "type", "string" );
            jsout.member( "data" );
            jsout.write( val.as<std::string>() );
            break;
        }
        case sol::type::table: {
            jsout.member_as_string( "type", "lua_table" );
            jsout.member( "data" );
            write_table( val.as<sol::table>(), out );
            break;
        }
        case sol::type::userdata: {
            if( try_serialize_lua_coord( val, jsout ) ) {
                break;
            }
            jsout.member_as_string( "type", "userdata" );
            jsout.member_as_string( "kind", *get_luna_type( val ) );
            jsout.member( "data" );
            const sol::protected_function serialize_func = val.as<sol::table>()["serialize"];
            serialize_func( val, jsout );
            break;
        }
        default:
            break;
    }
    jsout.end_object();
}

auto write_table( const sol::table &t, lua_table_writer &out ) -> void
{
    const auto path = out.path;
    out.stack.push_back( t );
    out.jsout.start_object();

    if( !t.empty() ) {
        out.jsout.member( "entries" );
        out.jsout.start_array();

        // TODO: persistent key order?
        t.for_each( [&]( const sol::object & key, const sol::object & val ) {
            out.path = path + ( path.empty() ? "" : "." ) + name_of_key( key );
            for( const auto &part : { key, val } ) {
                if( auto reason = why_not_saved( part, out.stack ); !reason.empty() ) {
                    out.lost.push_back( { .path = out.path, .reason = std::move( reason ) } );
                    return;
                }
            }
            write_object( key, out );
            write_object( val, out );
        } );

        out.jsout.end_array();
    }
    out.jsout.end_object();

    out.stack.pop_back();
    out.path = path;
}

} // namespace

auto write_lua_table( const sol::table &t, JsonOut &jsout ) -> std::vector<lua_loss>
{
    auto out = lua_table_writer{ .jsout = jsout, .stack = {}, .path = {}, .lost = {} };
    write_table( t, out );
    return std::move( out.lost );
}

void serialize_lua_table( const sol::table &t, JsonOut &jsout )
{
    for( const auto &loss : write_lua_table( t, jsout ) ) {
        debugmsg( "%s", loss.reason );
    }
}

auto list_of_losses( const std::vector<lua_loss> &lost ) -> std::string
{
    constexpr auto max_shown = size_t{ 10 };
    auto list = std::string{};
    for( const auto &loss : lost | std::views::take( max_shown ) ) {
        list += "\n" + loss.path + ( loss.reason.empty() ? "" : ": " + loss.reason );
    }
    return lost.size() <= max_shown ? list :
           list + string_format( "\nand %d more", lost.size() - max_shown );
}

auto without_bare_numbers( std::string text ) -> std::string
{
    // Quotes inside of a string have a backslash, so this is never a part of one.
    constexpr auto start = std::string_view { R"("type":"float","data":)" };
    for( auto at = text.find( start ); at != std::string::npos; at = text.find( start, at + 1 ) ) {
        const auto value = at + start.size();
        const auto letter = text.find_first_not_of( '-', value );
        const auto end = text.find( '}', value );
        if( end == std::string::npos ) {
            break;
        }
        if( text[letter] == 'i' || text[letter] == 'n' ) {
            text.replace( at, end - at, R"("type":")" + std::string( bare_number_type ) + '"' );
        }
    }
    return text;
}

namespace
{

struct lua_table_reader {
    /// The keys that lead to the current value.
    std::string path;
    std::vector<lua_loss> lost;
};

} // namespace

static auto read_table( sol::table t, const JsonObject &obj, lua_table_reader &in ) -> void;

static sol::object
deserialize_lua_object( sol::state_view lua, const JsonObject &jo, lua_table_reader &in )
{
    std::string entry_type = jo.get_member( "type" );
    if( entry_type == "string" ) {
        std::string data = jo.get_string( "data" );
        return sol::object( lua, sol::in_place, data );
    } else if( entry_type == "bool" ) {
        bool data = jo.get_bool( "data" );
        return sol::object( lua, sol::in_place, data );
    } else if( entry_type == "int" ) {
        const int64_t data = jo.get_member( "data" ).get_int64();
        return sol::object( lua, sol::in_place, data );
    } else if( entry_type == "float" ) {
        double data = jo.get_float( "data" );
        return sol::object( lua, sol::in_place, data );
    } else if( entry_type == "lua_table" ) {
        JsonObject data = jo.get_object( "data" );
        sol::table new_table = lua.create_table();
        read_table( new_table, data, in );
        return new_table;
    } else if( entry_type == bare_number_type ) {
        return sol::nil;
    } else if( entry_type == "userdata" ) {
        std::string kind = jo.get_member( "kind" );
        if( kind == point_coord_kind || kind == tripoint_coord_kind ) {
            return deserialize_lua_coord( lua, jo, kind );
        }
        JsonIn &data_raw = *jo.get_raw( "data" );
        // Horrible hack ahead
        std::string script = string_format( "return %s.new()", kind );
        sol::protected_function_result res = lua.script( script, "deserialize_init", sol::load_mode::any );
        if( res.status() != sol::call_status::ok ) {
            debugmsg( "Failed to init container for deserializable type '%s'", kind );
        } else {
            sol::object obj = res;
            sol::table obj_table = obj.as<sol::table>();
            if( !obj_table ) {
                debugmsg( "Failed to init container for deserializable type '%s'", kind );
            } else {
                sol::protected_function deserialize_func = obj_table["deserialize"];
                if( !deserialize_func ) {
                    debugmsg( "Failed to deserialize type '%s': not deserializable.", kind );
                } else {
                    sol::protected_function_result res = deserialize_func( obj, data_raw );
                    if( res.status() != sol::call_status::ok ) {
                        sol::error err = res;
                        debugmsg( "Failed to deserialize type '%s': %s", kind, err.what() );
                    } else {
                        return obj;
                    }
                }
            }
        }
    } else {
        debugmsg( "Deserialization of record type '%s' is not implemented.", entry_type );
    }
    return sol::nil;
}

static auto read_table( sol::table t, const JsonObject &obj, lua_table_reader &in ) -> void
{
    sol::state_view lua( t.lua_state() );

    if( !obj.has_array( "entries" ) ) {
        return;
    }

    JsonArray arr = obj.get_array( "entries" );
    if( arr.size() % 2 != 0 ) {
        debugmsg( "invalid array size %d", arr.size() );
        in.lost.push_back( { .path = in.path, .reason = {} } );
        return;
    }
    const auto path = in.path;
    for( size_t idx = 0; idx < arr.size(); idx += 2 ) {
        in.path = path + ( path.empty() ? "" : "." ) + string_format( "(entry %d)", idx / 2 + 1 );
        try {
            const auto jo_key = arr.get_object( idx );
            const auto jo_val = arr.get_object( idx + 1 );
            // A broken key leaves the value unread.
            jo_val.allow_omitted_members();
            const auto key = deserialize_lua_object( lua, jo_key, in );
            if( key.valid() ) {
                in.path = path + ( path.empty() ? "" : "." ) + name_of_key( key );
                const auto val = deserialize_lua_object( lua, jo_val, in );
                if( val.valid() ) {
                    t.set( key, val );
                    continue;
                }
            }
            in.lost.push_back( { .path = in.path, .reason = {} } );
        } catch( const JsonError &err ) {
            // Only this pair is lost. The rest of the text shows the file.
            const auto reason = std::string( err.what() );
            in.lost.push_back( { .path = in.path, .reason = reason.substr( 0, reason.find( '\n' ) ) } );
        }
    }
    in.path = path;
}

auto read_lua_table( const sol::table &t, const JsonObject &obj ) -> std::vector<lua_loss>
{
    auto in = lua_table_reader{};
    read_table( t, obj, in );
    return std::move( in.lost );
}

void deserialize_lua_table( sol::table t, JsonObject &obj )
{
    if( const auto lost = read_lua_table( t, obj ); !lost.empty() ) {
        debugmsg( "Failed to read values of a Lua table:%s", list_of_losses( lost ) );
    }
}

} // namespace cata
