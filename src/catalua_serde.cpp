#include "catalua_serde.h"

#include "catalua_bindings_coords_common.h"
#include "catalua/catalua_impl.h"
#include "catalua_sol.h"
#include "debug.h"
#include "json.h"
#include "utils/string_formatter.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include <ranges>
#include <sstream>
#include <string>
#include <string_view>
#include <stdexcept>
#include <unordered_set>
#include <utility>
#include <vector>

// The macro does not work inside of cata, which has a namespace detail of its own.
static auto log_losses( const std::string &list ) -> void
{
    // The options can turn off what scripts log, but not this class.
    DebugLog( DL::Warn, DC::DebugMsg ) << "More values of the same mod were lost:" << list;
}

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

template <typename Coord>
struct coord_parts {
    coords::origin origin;
    coords::scale scale;
    Coord raw;
};

template <typename Coord>
auto read_coord_parts( const JsonObject &data ) -> coord_parts<Coord>
{
    const auto origin = detail::lua_coords::parse_origin( data.get_string( "origin" ) );
    const auto scale = detail::lua_coords::parse_scale( data.get_string( "scale" ) );
    auto raw = Coord{};
    if( !origin || !scale || !data.read( "raw", raw ) ) {
        throw std::runtime_error( "invalid coordinate" );
    }
    return { .origin = *origin, .scale = *scale, .raw = raw };
}

auto deserialize_lua_coord( sol::state_view lua, const JsonObject &jo,
                            const std::string &kind ) -> sol::object
{
    const auto data = jo.get_object( "data" );
    if( kind == point_coord_kind ) {
        const auto parts = read_coord_parts<point>( data );
        return sol::make_object( lua, detail::lua_coords::make_point_coord( parts.origin, parts.scale,
                                 parts.raw ) );
    }
    const auto parts = read_coord_parts<tripoint>( data );
    return sol::make_object( lua, detail::lua_coords::make_tripoint_coord( parts.origin, parts.scale,
                             parts.raw ) );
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

struct lua_table_reader {
    /// The keys that lead to the current value.
    std::string path;
    std::vector<lua_loss> lost;
};

/// A later line of an error shows the file or the stack of the script.
auto first_line( const std::string &text ) -> std::string
{
    const auto line = text.substr( 0, text.find( '\n' ) );
    return line.empty() ? "unknown error" : line;
}

auto check_result( const sol::protected_function_result &result ) -> void
{
    if( !result.valid() ) {
        const sol::error err = result;
        throw std::runtime_error( err.what() );
    }
}

auto write_table( const sol::table &t, lua_table_writer &out ) -> void;

/// Throws at a value that has no form in JSON. What it wrote until then is no JSON.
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
            const auto luna_type = get_luna_type( val );
            if( !luna_type ) {
                throw std::runtime_error( "Tried to serialize usertype that was not registered with luna." );
            }
            if( try_serialize_lua_coord( val, jsout ) ) {
                break;
            }
            const sol::protected_function serialize_func = val.as<sol::table>()["serialize"];
            if( !serialize_func ) {
                throw std::runtime_error( "Tried to serialize usertype that does not allow serialization." );
            }
            jsout.member_as_string( "type", "userdata" );
            jsout.member_as_string( "kind", *luna_type );
            jsout.member( "data" );
            check_result( serialize_func( val, jsout ) );
            break;
        }
        default:
            throw std::runtime_error( "Unsupported type encountered when serializing Lua table." );
    }
    jsout.end_object();
}

auto deserialize_lua_object( sol::state_view lua, const JsonObject &jo,
                             lua_table_reader &in ) -> sol::object;

/// Most values are plain, and need no proof.
auto is_plain( const sol::object &val ) -> bool
{
    switch( val.get_type() ) {
        case sol::type::boolean:
            return true;
        case sol::type::number:
            return std::abs( val.as<double>() ) < 1e15;
        case sol::type::string:
            return std::ranges::all_of( val.as<std::string>(), []( const char c ) {
                return static_cast<unsigned char>( c ) < 0x80;
            } );
        default:
            return false;
    }
}

/// Why no later load could read a value, and its text if the proof already wrote it.
struct written_value {
    std::string reason = {};
    std::string text = {};
};

/// The texts of objects that were read back before. Each save writes mostly the same objects, and to
/// read one takes much longer than to write it.
struct known_texts {
    /// Those that were written since the last save, and those of that save that were not.
    std::unordered_set<std::string> used;
    std::unordered_set<std::string> old;
};

auto known_to_load() -> known_texts &
{
    static auto texts = known_texts{};
    return texts;
}

auto is_known_to_load( const std::string &text ) -> bool
{
    auto &known = known_to_load();
    if( auto node = known.old.extract( text ) ) {
        known.used.insert( std::move( node ) );
        return true;
    }
    return known.used.contains( text );
}

/// Writes the value and reads it back, so that a type needs no entry here. The values of a table
/// have their own turn.
auto try_to_write( const sol::object &val, const std::vector<sol::table> &stack ) -> written_value
{
    if( val.get_type() == sol::type::table ) {
        return { .reason = std::ranges::contains( stack, val.as<sol::table>() ) ?
                           "Tried to serialize recursive table structure." : "" };
    }
    if( is_plain( val ) ) {
        return {};
    }
    if( val.get_type() == sol::type::number && !std::isfinite( val.as<double>() ) ) {
        return { .reason = "JSON has no infinity and no NaN." };
    }
    const auto is_userdata = val.get_type() == sol::type::userdata;
    try {
        auto text = std::stringstream{};
        auto jsout = JsonOut( text );
        auto out = lua_table_writer{ .jsout = jsout, .stack = {}, .path = {}, .lost = {} };
        write_object( val, out );
        if( is_userdata && is_known_to_load( text.str() ) ) {
            return { .text = std::move( text ).str() };
        }
        auto jsin = JsonIn( text );
        const auto json = jsin.get_object();
        auto in = lua_table_reader{};
        const auto again = deserialize_lua_object( val.lua_state(), json, in );
        const auto is_same = [&] {
            switch( val.get_type() )
            {
                case sol::type::number: {
                    const auto number = val.as<double>();
                    return std::abs( again.as<double>() - number ) <= std::abs( number ) * 1e-9;
                }
                case sol::type::string:
                    return again.as<std::string>() == val.as<std::string>();
                default:
                    return true;
            }
        }();
        if( !is_same ) {
            return { .reason = "A load would read another value." };
        }
        if( is_userdata ) {
            known_to_load().used.insert( text.str() );
        }
        return { .text = std::move( text ).str() };
    } catch( const std::exception &err ) {
        return { .reason = first_line( err.what() ) };
    }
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
            const auto pair = std::array{ std::pair{ key, try_to_write( key, out.stack ) },
                                          std::pair{ val, try_to_write( val, out.stack ) } };
            for( const auto &[part, written] : pair ) {
                if( !written.reason.empty() ) {
                    out.lost.push_back( { .path = out.path, .reason = written.reason } );
                    return;
                }
            }
            for( const auto &[part, written] : pair ) {
                if( written.text.empty() ) {
                    write_object( part, out );
                    continue;
                }
                out.jsout.write_separator();
                *out.jsout.get_stream() << written.text;
                out.jsout.set_need_separator();
            }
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

auto forget_known_objects() -> void
{
    known_to_load() = {};
}

auto forget_objects_of_older_saves() -> void
{
    auto &known = known_to_load();
    known.old = std::exchange( known.used, {} );
}

auto list_of_losses( const std::vector<lua_loss> &lost ) -> std::string
{
    constexpr auto max_shown = size_t{ 10 };
    auto list = std::string{};
    for( const auto &loss : lost | std::views::take( max_shown ) ) {
        list += "\n" + loss.path + ": " + loss.reason;
    }
    if( lost.size() <= max_shown ) {
        return list;
    }
    auto rest = std::string{};
    for( const auto &loss : lost | std::views::drop( max_shown ) ) {
        rest += "\n" + loss.path + ": " + loss.reason;
    }
    log_losses( rest );
    return list + string_format( "\nand %d more", lost.size() - max_shown );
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

static auto read_table( sol::table t, const JsonObject &obj, lua_table_reader &in ) -> void;

namespace
{

/// Throws at whatever it cannot read. The caller loses only this value.
auto deserialize_lua_object( sol::state_view lua, const JsonObject &jo,
                             lua_table_reader &in ) -> sol::object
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
        throw std::runtime_error( "JSON has no infinity and no NaN." );
    } else if( entry_type == "userdata" ) {
        std::string kind = jo.get_member( "kind" );
        if( kind == point_coord_kind || kind == tripoint_coord_kind ) {
            return deserialize_lua_coord( lua, jo, kind );
        }
        JsonIn &data_raw = *jo.get_raw( "data" );
        // Horrible hack ahead
        const std::string script = string_format( "return %s.new()", kind );
        const auto made = lua.safe_script( script, sol::script_pass_on_error, "deserialize_init" );
        check_result( made );
        const sol::object obj = made;
        const sol::protected_function deserialize_func = obj.as<sol::table>()["deserialize"];
        if( !deserialize_func ) {
            throw std::runtime_error( string_format( "type '%s' has no deserialize()", kind ) );
        }
        check_result( deserialize_func( obj, data_raw ) );
        return obj;
    }
    throw std::runtime_error( string_format( "unknown type '%s'", entry_type ) );
}

} // namespace

static auto read_table( sol::table t, const JsonObject &obj, lua_table_reader &in ) -> void
{
    sol::state_view lua( t.lua_state() );

    // An empty table has none.
    if( !obj.has_member( "entries" ) ) {
        return;
    }

    JsonArray arr = obj.get_array( "entries" );
    if( arr.size() % 2 != 0 ) {
        in.lost.push_back( { .path = in.path, .reason = "a key has no value" } );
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
            in.path = path + ( path.empty() ? "" : "." ) + name_of_key( key );
            t.set( key, deserialize_lua_object( lua, jo_val, in ) );
        } catch( const std::exception &err ) {
            // Only this pair is lost.
            in.lost.push_back( { .path = in.path, .reason = first_line( err.what() ) } );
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
