#include "action_time_scale.h"
#include "activity_actor_definitions.h"
#include "avatar.h"
#include "avatar_functions.h"
#include "bionics.h"
#include "cached_options.h"
#include "catalua_bindings.h"
#include "catalua/catalua_bindings_examine_tiles.h"
#include "catalua_bindings_game_internal.h"
#include "catalua_bindings_utils.h"
#include "catalua/catalua_coord.h"
#include "catalua/catalua_impl.h"
#include "catalua_item_filters.h"
#include "catalua/catalua_log.h"
#include "catalua/device_bindings.h"
#include "catalua/item_uses_map.h"
#include "catalua/item_uses_clothes.h"
#include "catalua/lua_examine_misc.h"
#include "catalua/lua_options.h"
#include "explosion.h"
#include "explosion_queue.h"
#include "gates.h"
#include "catalua_luna.h"
#include "catalua_luna_doc.h"
#include "character.h"
#include "character_id.h"
#include "creature_tracker.h"
#include "distribution_grid.h"
#include "effect.h"
#include "utils/enum_conversions.h"
#include "event/event.h"
#include "faction.h"
#include "event/event_bus.h"
#include "event/kill_tracker.h"
#include "event/records.h"
#include "game/bodypart.h"
#include "game.h"
#include "game_inventory.h"
#include "game/map_constants.h"
#include "handle_liquid.h"
#include "iexamine.h"
#include "init.h"
#include "inventory.h"
#include "math/line.h"
#include "catalua/lua_action_menu.h"
#include "item.h"
#include "item/material.h"
#include "item_group.h"
#include "itype.h"
#include "map/lightmap.h"
#include "map/map.h"
#include "map/mapbuffer.h"
#include "messages.h"
#include "monster.h"
#include "monster_evolution/monster_evolution.h"
#include "mtype.h"
#include "npc.h"
#include "options.h"
#include "output.h"
#include "overmap/overmapbuffer.h"
#include "pickup_token.h"
#include "player_activity.h"
#include "rng.h"
#include "scenario.h"
#include "sounds.h"
#include "speech.h"
#include "timed_event.h"
#include "utils/string_utils.h"
#include "sol/forward.hpp"
#include "sol/sol.hpp"
#include "units_temperature.h"
#include "units/units_utility.h"
#include "weather/weather.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <functional>
#include <initializer_list>
#include <limits>
#include <optional>
#include <ranges>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

#include "dimension_info.h"
#include "world.h"
#include "map_iterator.h"
#include "vehicle/vehicle.h"
#include "overmap/overmap.h"
#include "overmap/overmap_place.h"
#include "overmap/overmap_special.h"
#include "overmap/overmapbuffer_registry.h"
#include "math/point.h"
namespace
{

struct overmap_terrain_entry {
    tripoint_rel_omt offset;
    oter_str_id terrain;
};

struct dimension_travel_options {
    dimension_id dim_id;
    tripoint_abs_omt target_omt;
    std::optional<tripoint_abs_ms> target_ms;
    bool has_target = false;
    std::optional<std::string> world_type;
    std::optional<tripoint_abs_omt> bounds_min_omt;
    std::optional<tripoint_abs_omt> bounds_max_omt;
    std::optional<std::string> boundary_terrain;
    std::optional<std::string> boundary_overmap_terrain;
    std::optional<std::vector<overmap_terrain_entry>> overmap_terrain;
    std::optional<std::string> pregen_special_id;
    std::optional<tripoint_abs_omt> pregen_special_omt;
};

auto add_msg_lua( game_message_type t, sol::variadic_args va ) -> void
{
    if( va.size() == 0 ) {
        // Nothing to print
        return;
    }

    std::string msg = cata::detail::fmt_lua_va( va );
    add_msg( t, msg );
}

/// Queues a timed event, from the options table of gapi.add_timed_event.
auto lua_add_timed_event( const sol::table &opts ) -> void
{
    static constexpr auto known = std::to_array<std::string_view>( { "type", "delay", "pos", "once" } );
    cata::reject_unknown_options( "gapi.add_timed_event", opts, known );
    static constexpr auto types = std::to_array<std::pair<std::string_view, timed_event_type>>( {
        { "help", TIMED_EVENT_HELP }, { "wanted", TIMED_EVENT_WANTED },
        { "robot_attack", TIMED_EVENT_ROBOT_ATTACK }, { "spawn_wyrms", TIMED_EVENT_SPAWN_WYRMS },
        { "amigara", TIMED_EVENT_AMIGARA }, { "amigara_whispers", AMIGARA_WHISPERS },
        { "roots_die", TIMED_EVENT_ROOTS_DIE }, { "temple_open", TIMED_EVENT_TEMPLE_OPEN },
        { "temple_flood", TIMED_EVENT_TEMPLE_FLOOD }, { "temple_spawn", TIMED_EVENT_TEMPLE_SPAWN },
        { "dim", TIMED_EVENT_DIM }, { "artifact_light", TIMED_EVENT_ARTIFACT_LIGHT }
    } );
    const auto name = opts.get<std::string>( "type" );
    const auto *const found = std::ranges::find( types, name,
                              &std::pair<std::string_view, timed_event_type>::first );
    if( found == types.end() ) {
        throw std::invalid_argument( string_format( "gapi.add_timed_event: unknown type '%s'", name ) );
    }
    if( opts.get_or( "once", false ) && g->timed_events.queued( found->second ) ) {
        return;
    }
    const auto when = calendar::turn + opts.get<time_duration>( "delay" );
    if( const auto pos = opts.get<sol::optional<tripoint_abs_sm>>( "pos" ) ) {
        g->timed_events.add( found->second, when, 0, *pos );
    } else {
        g->timed_events.add( found->second, when );
    }
}

/// Makes a sound that creatures can hear, from the options table of gapi.sound.
auto lua_sound( const sol::table &opts ) -> void
{
    static constexpr auto known = std::to_array<std::string_view>( {
        "pos", "volume", "category", "text", "id", "variant", "source", "movement", "monster_faction"
    } );
    cata::reject_unknown_options( "gapi.sound", opts, known );
    auto event = sound_event{
        .volume = cata::decibels_from_lua( opts.get<sol::object>( "volume" ) ),
        .origin = opts.get<tripoint_bub_ms>( "pos" ),
        .category = io::string_to_enum<sounds::sound_t>( opts.get<std::string>( "category" ) ),
        .description = opts.get_or<std::string>( "text", "" ),
        .id = opts.get_or<std::string>( "id", "" ),
        .variant = opts.get_or<std::string>( "variant", "default" ),
    };
    event.movement_noise = opts.get_or( "movement", false );
    // An absent key reads as a null pointer, which an optional of a pointer counts as a value.
    const auto *const source = opts.get_or<Creature *>( "source", nullptr );
    if( const monster *const mon = source ? source->as_monster() : nullptr ) {
        event.from_monster = true;
        event.monfaction = mon->faction.id();
    } else if( const Character *const who = source ? source->as_character() : nullptr ) {
        const auto *const group = who->get_faction();
        event.from_player = who->is_avatar();
        event.from_npc = !event.from_player;
        event.faction = group->id;
        if( opts.get_or( "monster_faction", true ) ) {
            event.monfaction = group->mon_faction;
        }
    }
    sounds::sound( event );
}

/// Blows up a tile, from the options table of gapi.explosion.
auto lua_explosion( const sol::table &opts ) -> void
{
    static constexpr auto known = std::to_array<std::string_view>( {
        "pos", "damage", "radius", "fire", "fragment_damage", "fragment_range", "fragment_armor_mult", "source", "at_once"
    } );
    cata::reject_unknown_options( "gapi.explosion", opts, known );
    auto data = explosion_data{ .damage = opts.get<int>( "damage" ), .radius = opts.get<float>( "radius" ),
                                .fire = opts.get_or( "fire", false ) };
    if( const auto damage = opts.get<sol::optional<float>>( "fragment_damage" ) ) {
        auto &fragment = data.fragment.emplace();
        fragment.range = opts.get<int>( "fragment_range" );
        fragment.speed = 1000;
        fragment.impact.add_damage( DT_BULLET, *damage, 0, opts.get_or( "fragment_armor_mult", 1.0f ) );
    }
    explosion_handler::explosion( opts.get<tripoint_bub_ms>( "pos" ), data,
                                  opts.get_or<Creature *>( "source", nullptr ) );
    if( opts.get_or( "at_once", false ) ) {
        explosion_handler::get_explosion_queue().execute();
    }
}

/// Lets the player choose an item, from the options table of gapi.choose_item.
auto lua_choose_item( const sol::table &opts ) -> item * // *NOPAD*
{
    static constexpr auto known = std::to_array<std::string_view>( {
        "title", "filter", "items", "denials", "hint", "none", "radius", "weapon_columns", "user"
    } );
    cata::reject_unknown_options( "gapi.choose_item", opts, known );
    const auto title = opts.get<std::string>( "title" );
    if( const auto items = opts.get<sol::optional<sol::table>>( "items" ) ) {
        const auto denials = opts.get<sol::optional<sol::table>>( "denials" );
        auto menu = game_menus::inv::listed_menu_options{
            .title = title, .hint = opts.get_or( "hint", std::string() ),
            .none_message = opts.get_or( "none", std::string() ), .radius = opts.get_or( "radius", -1 ),
            .weapon_columns = opts.get_or( "weapon_columns", false )
        };
        for( auto index = std::size_t{ 1 }; index <= items->size(); ++index ) {
            menu.denials[items->get<item *>( index )] =
                denials ? denials->get_or( index, std::string() ) : std::string();
        }
        // An absent key reads as a null pointer, never as a missing value.
        auto *const user = opts.get_or<Character *>( "user", nullptr );
        return game_menus::inv::listed_menu( user ? *user->as_player() : get_avatar(), menu );
    }
    if( !opts["filter"].valid() ) {
        return game_menus::inv::titled_menu( get_avatar(), title );
    }
    const auto filter = opts.get<sol::protected_function>( "filter" );
    return game_menus::inv::titled_filter_menu( [&filter]( const item & it ) -> bool {
        auto result = sol::protected_function_result( filter( &it ) );
        check_func_result( result );
        return result.get<bool>();
    }, get_avatar(), title );
}

auto place_lua_monster_around( const mtype_id &id, const tripoint_bub_ms &center,
                               const int radius ) -> monster * // *NOPAD*
{
    const auto placed = g->place_critter_around( id, center, radius );
    if( placed != nullptr ) {
        placed->try_upgrade( true );
    }
    return placed;
}



auto read_optional_string( const sol::table &opts, const char *key ) -> std::optional<std::string>
{
    const auto value = opts.get<sol::optional<std::string>>( key );
    if( !value || value->empty() ) {
        return std::nullopt;
    }
    return *value;
}

template<typename T>
auto read_optional( const sol::table &opts, const char *key ) -> std::optional<T>
{
    const auto value = opts.get<sol::optional<T>>( key );
    return value ? std::optional<T>( *value ) : std::nullopt;
}

/// Reads a list of ids from a Lua value, or raises a Lua error that names `key`.
template<typename Id>
auto read_kill_ids( const sol::object &value, const std::string &key ) -> std::vector<Id>
{
    const auto error = std::runtime_error( string_format( "get_kill_count: `%s` must be a list of ids",
                                           key ) );
    if( value.get_type() != sol::type::table ) {
        throw error;
    }
    auto ids = std::vector<Id> {};
    for( const auto &[_, id] : value.as<sol::table>() ) {
        if( !id.is<Id>() ) {
            throw error;
        }
        ids.push_back( id.as<Id>() );
    }
    return ids;
}

auto is_dense_lua_array( const sol::table &table ) -> bool
{
    const auto length = static_cast<int>( table.size() );
    auto key_count = 0;
    for( const auto &[key, value] : table ) {
        if( !key.is<int>() ) {
            return false;
        }
        const auto index = key.as<int>();
        if( index < 1 || index > length ) {
            return false;
        }
        ++key_count;
    }
    return key_count == length;
}

auto read_optional_overmap_terrain_layout( const sol::table &opts ) ->
std::optional<std::vector<overmap_terrain_entry>>
{
    const auto value = opts.get<sol::object>( "overmap_terrain" );
    if( value == sol::nil ) {
        return std::vector<overmap_terrain_entry> {};
    }
    if( !value.is<sol::table>() ) {
        return std::nullopt;
    }

    const auto layers = value.as<sol::table>();
    if( !is_dense_lua_array( layers ) ) {
        return std::nullopt;
    }
    auto entries = std::vector<overmap_terrain_entry> {};
    const auto layer_count = static_cast<int>( layers.size() );
    for( auto z_idx = 1; z_idx <= layer_count; ++z_idx ) {
        const auto layer_obj = layers.get<sol::object>( z_idx );
        if( !layer_obj.is<sol::table>() ) {
            return std::nullopt;
        }
        const auto rows = layer_obj.as<sol::table>();
        if( !is_dense_lua_array( rows ) ) {
            return std::nullopt;
        }
        const auto row_count = static_cast<int>( rows.size() );
        for( auto y_idx = 1; y_idx <= row_count; ++y_idx ) {
            const auto row_obj = rows.get<sol::object>( y_idx );
            if( !row_obj.is<sol::table>() ) {
                return std::nullopt;
            }
            const auto row = row_obj.as<sol::table>();
            if( !is_dense_lua_array( row ) ) {
                return std::nullopt;
            }
            const auto column_count = static_cast<int>( row.size() );
            for( auto x_idx = 1; x_idx <= column_count; ++x_idx ) {
                const auto terrain_obj = row.get<sol::object>( x_idx );
                if( !terrain_obj.is<std::string>() ) {
                    return std::nullopt;
                }
                const auto terrain = oter_str_id( terrain_obj.as<std::string>() );
                if( !terrain.is_valid() ) {
                    return std::nullopt;
                }
                entries.push_back( overmap_terrain_entry{
                    .offset = tripoint_rel_omt( x_idx - 1, y_idx - 1, z_idx - 1 ),
                    .terrain = terrain,
                } );
            }
        }
    }

    if( entries.empty() && layers.size() > 0 ) {
        return std::nullopt;
    }
    return entries;
}

auto get_dimension_entry_point( const tripoint_abs_omt &target_omt ) -> tripoint_abs_ms
{
    return project_combine( target_omt, point_omt_ms( SEEX, SEEY ) );
}

auto get_dimension_entry_point( const dimension_travel_options &opts ) -> tripoint_abs_ms
{
    return opts.target_ms.value_or( get_dimension_entry_point( opts.target_omt ) );
}

auto is_safe_dimension_save_id( const dimension_id &dim_id ) -> bool
{
    const auto raw_dim_id = dim_id.str();
    return raw_dim_id.empty() ||
           ( raw_dim_id != "." && raw_dim_id != ".." && raw_dim_id.find( '\0' ) == std::string::npos &&
             raw_dim_id.find_first_of( "/\\" ) == std::string::npos );
}

template<typename T>
auto optional_fields_have_type( const sol::table &opts,
                                const std::initializer_list<const char *> keys ) -> bool
{
    namespace ranges = std::ranges;
    return ranges::all_of( keys, [&]( const auto * key ) {
        const auto value = opts.get<sol::object>( key );
        return value == sol::nil || value.template is<T>();
    } );
}

auto parse_dimension_travel_options( const sol::table &opts ) ->
std::optional<dimension_travel_options>
{
    if( !optional_fields_have_type<std::string>( opts, { "dimension_id", "world_type",
            "boundary_terrain", "boundary_overmap_terrain", "pregen_special_id"
                                                       } ) ||
        !optional_fields_have_type<tripoint_abs_omt>( opts, { "target_omt", "bounds_min_omt",
                "bounds_max_omt", "pregen_special_omt"
                                                            } ) ||
        !optional_fields_have_type<tripoint_abs_ms>( opts, { "target_ms" } ) ) {
        return std::nullopt;
    }

    const auto target_ms = read_optional<tripoint_abs_ms>( opts, "target_ms" );
    const auto target_omt = read_optional<tripoint_abs_omt>( opts, "target_omt" );
    return dimension_travel_options{
        .dim_id = dimension_id( opts.get_or( "dimension_id", std::string{} ) ),
        .target_omt = target_omt.value_or(
            target_ms ? project_to<coords::omt>( *target_ms ) : tripoint_abs_omt( tripoint_zero ) ),
        .target_ms = target_ms,
        .has_target = target_ms.has_value() || target_omt.has_value(),
        .world_type = read_optional_string( opts, "world_type" ),
        .bounds_min_omt = read_optional<tripoint_abs_omt>( opts, "bounds_min_omt" ),
        .bounds_max_omt = read_optional<tripoint_abs_omt>( opts, "bounds_max_omt" ),
        .boundary_terrain = read_optional_string( opts, "boundary_terrain" ),
        .boundary_overmap_terrain = read_optional_string( opts, "boundary_overmap_terrain" ),
        .overmap_terrain = read_optional_overmap_terrain_layout( opts ),
        .pregen_special_id = read_optional_string( opts, "pregen_special_id" ),
        .pregen_special_omt = read_optional<tripoint_abs_omt>( opts, "pregen_special_omt" ),
    };
}

auto make_pocket_dimension_data( const dimension_travel_options &opts ) ->
std::optional<pocket_dimension_data>
{
    if( !opts.bounds_min_omt || !opts.bounds_max_omt ) {
        return std::nullopt;
    }

    auto pocket_data = pocket_dimension_data{};
    pocket_data.entry_point = get_dimension_entry_point( opts );
    pocket_data.bounds = dimension_bounds{
        .min_bound = project_to<coords::sm>( *opts.bounds_min_omt ),
        .max_bound = project_to<coords::sm>( *opts.bounds_max_omt ) + point_rel_sm::south_east(),
        .boundary_terrain = ter_str_id( opts.boundary_terrain.value_or( "t_pd_border" ) ),
        .boundary_overmap_terrain = oter_str_id( opts.boundary_overmap_terrain.value_or( "pd_border" ) ),
    };
    return pocket_data;
}

auto point_is_in_bounds( const tripoint_abs_omt &point, const tripoint_abs_omt &min_bound,
                         const tripoint_abs_omt &max_bound ) -> bool
{
    return point.x() >= min_bound.x() && point.x() <= max_bound.x() &&
           point.y() >= min_bound.y() && point.y() <= max_bound.y() &&
           point.z() >= min_bound.z() && point.z() <= max_bound.z();
}

auto target_coordinates_match( const dimension_travel_options &opts ) -> bool
{
    return !opts.target_ms || project_to<coords::omt>( *opts.target_ms ) == opts.target_omt;
}

auto target_fits_bounds( const dimension_travel_options &opts ) -> bool
{
    return !opts.bounds_min_omt || !opts.bounds_max_omt ||
           point_is_in_bounds( opts.target_omt, *opts.bounds_min_omt, *opts.bounds_max_omt );
}

auto has_dimension_generation_config( const dimension_travel_options &opts ) -> bool
{
    return opts.world_type || opts.bounds_min_omt || opts.bounds_max_omt || opts.boundary_terrain ||
           opts.boundary_overmap_terrain || ( opts.overmap_terrain && !opts.overmap_terrain->empty() ) ||
           opts.pregen_special_id || opts.pregen_special_omt;
}

auto boundary_terrain_is_valid( const dimension_travel_options &opts ) -> bool
{
    return ( !opts.boundary_terrain || ter_str_id( *opts.boundary_terrain ).is_valid() ) &&
           ( !opts.boundary_overmap_terrain || oter_str_id( *opts.boundary_overmap_terrain ).is_valid() );
}

auto pregen_special_fits_bounds( const dimension_travel_options &opts ) -> bool
{
    if( !opts.pregen_special_id ) {
        return true;
    }

    const auto special_id = overmap_special_id( *opts.pregen_special_id );
    if( !special_id.is_valid() ) {
        return false;
    }

    const auto &special = special_id.obj();
    if( special.get_subtype() != overmap_special_subtype::fixed || special.has_flag( "BLOB" ) ||
        special.has_connections() || !special.get_nested_specials().empty() ) {
        return false;
    }

    const auto special_omt = opts.pregen_special_omt.value_or( opts.target_omt );
    const auto local = project_remain<coords::om>( special_omt ).remainder_tripoint;
    const auto footprint = special.footprint();
    const auto fits_overmap = [&]( const auto & p ) { return overmap::inbounds( local + p ); };
    if( !overmap::inbounds( local ) || !std::ranges::all_of( footprint, fits_overmap ) ) {
        return false;
    }

    if( !opts.bounds_min_omt || !opts.bounds_max_omt ) {
        return true;
    }

    const auto overmap_terrain_overlaps = [&]( const tripoint_abs_omt & pos ) {
        const auto overmap_terrain_origin = opts.bounds_min_omt.value_or( opts.target_omt );
        return opts.overmap_terrain &&
        std::ranges::any_of( *opts.overmap_terrain, [&]( const overmap_terrain_entry & entry ) {
            return overmap_terrain_origin + entry.offset == pos;
        } );
    };

    if( overmap_terrain_overlaps( special_omt ) ) {
        return false;
    }

    return point_is_in_bounds( special_omt, *opts.bounds_min_omt, *opts.bounds_max_omt ) &&
    std::ranges::all_of( footprint, [&]( const auto & p ) {
        const auto pos = special_omt + p;
        return point_is_in_bounds( pos, *opts.bounds_min_omt, *opts.bounds_max_omt ) &&
               !overmap_terrain_overlaps( pos );
    } );
}

auto overmap_terrain_layout_fits_bounds( const dimension_travel_options &opts ) -> bool
{
    if( !opts.overmap_terrain || opts.overmap_terrain->empty() ) {
        return true;
    }
    if( !opts.bounds_min_omt || !opts.bounds_max_omt ) {
        return false;
    }

    return std::ranges::all_of( *opts.overmap_terrain, [&]( const overmap_terrain_entry & entry ) {
        return point_is_in_bounds( *opts.bounds_min_omt + entry.offset, *opts.bounds_min_omt,
                                   *opts.bounds_max_omt );
    } );
}

auto is_valid_dimension_travel_config( const dimension_travel_options &opts ) -> bool
{
    if( !opts.has_target || !is_safe_dimension_save_id( opts.dim_id ) ||
        !target_coordinates_match( opts ) ) {
        return false;
    }

    const auto &here = get_map();
    if( !here.inbounds_z( opts.target_omt.z() ) ||
        ( opts.bounds_min_omt && !here.inbounds_z( opts.bounds_min_omt->z() ) ) ||
        ( opts.bounds_max_omt && !here.inbounds_z( opts.bounds_max_omt->z() ) ) ) {
        return false;
    }

    if( opts.dim_id.is_empty() && has_dimension_generation_config( opts ) ) {
        return false;
    }

    if( opts.bounds_min_omt.has_value() != opts.bounds_max_omt.has_value() ||
        !target_fits_bounds( opts ) ) {
        return false;
    }

    return boundary_terrain_is_valid( opts ) && opts.overmap_terrain &&
           overmap_terrain_layout_fits_bounds( opts ) && pregen_special_fits_bounds( opts );
}

auto find_safe_spawn( const tripoint_bub_ms &target ) -> std::optional<tripoint_bub_ms>
{
    auto &here = get_map();
    const auto can_land = [&]( const tripoint_bub_ms & point ) {
        const auto *occupant = g->critter_at( point );
        return !here.get_mapbuffer().is_outside_pocket_dimension_bounds(
                   map_local_to_abs( here, point ) ) && here.passable( point ) &&
               ( !occupant || occupant == &get_avatar() );
    };

    if( can_land( target ) ) {
        return target;
    }

    for( auto radius = 1; radius <= 10; radius++ ) {
        for( const auto &point : here.points_in_radius( target, radius ) ) {
            if( can_land( point ) ) {
                return point;
            }
        }
    }

    return std::nullopt;
}

auto get_dimension_load_position( const dimension_travel_options &opts ) -> tripoint_abs_sm
{
    const auto target_sm = project_to<coords::sm>( get_dimension_entry_point( opts ) );
    return target_sm - tripoint_rel_sm( g_half_mapsize, g_half_mapsize, 0 );
}

auto build_dimension_preload_callback( const dimension_travel_options &opts ) ->
std::function < auto() -> void >
{
    const auto has_overmap_terrain = opts.overmap_terrain && !opts.overmap_terrain->empty();
    if( !opts.pregen_special_id && !has_overmap_terrain ) {
        return {};
    }

    const auto special_id = opts.pregen_special_id ? std::optional<overmap_special_id>(
                                *opts.pregen_special_id ) : std::nullopt;
    const auto special_omt = opts.pregen_special_omt.value_or( opts.target_omt );
    const auto dim_id = opts.dim_id;
    const auto overmap_terrain_origin = opts.bounds_min_omt.value_or( opts.target_omt );
    const auto overmap_terrain = opts.overmap_terrain.value_or( std::vector<overmap_terrain_entry> {} );

    return dimension_preload{ .place = [dim_id, special_id, special_omt, overmap_terrain_origin, overmap_terrain]()
    {
        auto &dim_omb = get_overmapbuffer( dim_id );
        if( special_id &&
            !dim_omb.place_special_at( { .special = *special_id, .places = { special_omt } } ) ) {
            return false;
        }
        std::ranges::for_each( overmap_terrain, [&]( const overmap_terrain_entry & entry ) {
            dim_omb.ter_set( overmap_terrain_origin + entry.offset, entry.terrain.id() );
        } );
        return true;
    } };
}

auto place_player_dimension_at( const dimension_travel_options &opts ) -> bool
{
    if( !is_valid_dimension_travel_config( opts ) ) {
        return false;
    }

    if( opts.dim_id == g->get_current_dimension_id() ) {
        return true;
    }

    auto pocket_data = make_pocket_dimension_data( opts );

    auto world_type = world_type_id{};
    if( opts.world_type ) {
        world_type = world_type_id( *opts.world_type );
    }

    const auto preload_callback = build_dimension_preload_callback( opts );
    const auto load_pos = get_dimension_load_position( opts );
    const auto original_dimension = g->get_current_dimension_id();
    const auto original_pos = get_avatar().abs_pos();
    const auto original_origin = player_reality_bubble_origin();
    if( !g->travel_to_dimension( opts.dim_id, world_type, pocket_data, load_pos,
                                 preload_callback ) ) {
        return false;
    }

    auto &avatar = get_avatar();
    const auto target_local = abs_to_bub( get_dimension_entry_point( opts ) );
    const auto landing = find_safe_spawn( target_local );
    if( !landing ) {
        if( !g->travel_to_dimension( original_dimension, world_type_id(), std::nullopt,
                                     original_origin ) ) {
            throw std::runtime_error( "Failed to restore original dimension after blocked landing" );
        }
        avatar.setpos( original_pos );
        g->update_map( avatar );
        return false;
    }
    avatar.setpos( *landing );
    g->update_map( avatar );
    return true;
}

auto event_type_from_string( const std::string &name ) -> event_type
{
    if( !io::enum_is_valid<event_type>( name ) ) {
        throw std::runtime_error( string_format( "unknown event_type '%s'", name ) );
    }
    return io::string_to_enum<event_type>( name );
}

/// Events that only the game itself may send: a second `game_start` breaks the
/// statistics tracker (it asserts that the game starts once), and `game_over`
/// ends the memorial log.
auto is_reserved_event( const event_type type ) -> bool
{
    return type == event_type::game_start || type == event_type::game_over;
}

auto character_id_from_lua( const sol::object &value ) -> std::optional<int>
{
    if( value.is<avatar *>() ) {
        return value.as<avatar *>()->getID().get_value();
    }
    if( value.is<npc *>() ) {
        return value.as<npc *>()->getID().get_value();
    }
    if( value.is<Character *>() ) {
        return value.as<Character *>()->getID().get_value();
    }
    if( value.is<character_id>() ) {
        return value.as<character_id>().get_value();
    }
    if( value.get_type() == sol::type::string ) {
        const auto text = value.as<std::string>();
        auto id = 0;
        const auto *const last = text.data() + text.size();
        const auto [ptr, ec] = std::from_chars( text.data(), last, id );
        if( ec != std::errc() || ptr != last ) {
            return std::nullopt;
        }
        return id;
    }
    return cata::lua_integer( value );
}

auto event_field_to_string( cata_variant_type type, const std::string &field_name,
                            const sol::object &value ) -> std::string
{
    const auto wrong_type = [&]() -> std::runtime_error {
        return std::runtime_error( string_format(
                                       "event field '%s' (type %s): unsupported Lua value type '%s'", field_name,
                                       io::enum_to_string( type ),
                                       sol::type_name( value.lua_state(), value.get_type() ) ) );
    };
    switch( type ) {
        case cata_variant_type::character_id: {
            if( const auto id = character_id_from_lua( value ) ) {
                return std::to_string( *id );
            }
            break;
        }
        case cata_variant_type::bool_:
            if( value.get_type() == sol::type::boolean ) {
                return std::to_string( static_cast<int>( value.as<bool>() ) );
            }
            break;
        case cata_variant_type::int_:
            if( const auto number = cata::lua_integer( value ) ) {
                return std::to_string( *number );
            }
            break;
        default: {
            auto text = std::optional<std::string>();
            if( value.get_type() == sol::type::string ) {
                text = value.as<std::string>();
            } else if( const auto number = cata::lua_integer( value ) ) {
                text = std::to_string( *number );
            }
            if( !text ) {
                break;
            }
            if( !cata_variant::from_string( type, std::string( *text ) ).is_valid() ) {
                throw std::runtime_error( string_format(
                                              "event field '%s' (type %s): invalid value '%s'", field_name,
                                              io::enum_to_string( type ), *text ) );
            }
            return *text;
        }
    }
    throw wrong_type();
}

// Every value is converted and checked before the event is sent, so an error
// leaves no partial statistics behind.
auto send_event_impl( const std::string &name, const sol::object &payload ) -> void
{
    if( !g ) {
        throw std::runtime_error( "gapi.send_event: no active game" );
    }
    const auto type = event_type_from_string( name );
    if( is_reserved_event( type ) ) {
        throw std::runtime_error( string_format(
                                      "event '%s' is sent by the game and cannot be sent from Lua", name ) );
    }
    const auto fields = cata::event::get_fields( type );
    cata::event::data_type data;

    // Dispatch on the raw Lua type: sol's `is<sol::table>()` also matches
    // usertypes, which must stay in the bare-object branch below.
    switch( payload.get_type() ) {
        case sol::type::table: {
            const auto tbl = payload.as<sol::table>();
            auto missing = std::vector<std::string>();
            for( const auto &[field_name, field_type] : fields ) {
                const sol::object value = tbl.get<sol::object>( field_name );
                if( value.get_type() == sol::type::lua_nil ) {
                    missing.push_back( field_name );
                    continue;
                }
                data.emplace( field_name, cata_variant::from_string(
                                  field_type, event_field_to_string( field_type, field_name, value ) ) );
            }
            if( !missing.empty() ) {
                // `fields` is an unordered map, so name every missing field
                // in a fixed order instead of whichever the iteration found.
                std::ranges::sort( missing );
                throw std::runtime_error( string_format(
                                              "event '%s': missing required field%s %s", name,
                                              missing.size() > 1 ? "s" : "", join( missing, ", " ) ) );
            }
            for( const auto &pair : tbl ) {
                if( !pair.first.is<std::string>() ) {
                    throw std::runtime_error( string_format(
                                                  "event '%s': field names must be strings", name ) );
                }
                const auto key = pair.first.as<std::string>();
                if( !fields.contains( key ) ) {
                    throw std::runtime_error( string_format(
                                                  "event '%s': unknown field '%s'", name, key ) );
                }
            }
            break;
        }
        case sol::type::lua_nil:
        case sol::type::none: {
            if( !fields.empty() ) {
                auto names = fields
                             | std::views::keys
                             | std::ranges::to<std::vector<std::string>>();
                std::ranges::sort( names );
                throw std::runtime_error( string_format(
                                              "event '%s': requires the fields %s; pass them as a table", name,
                                              join( names, ", " ) ) );
            }
            break;
        }
        default: {
            // A bare value is shorthand for the single `character` field.
            if( fields.size() != 1 || !fields.contains( "character" ) ) {
                throw std::runtime_error( string_format(
                                              "event '%s': pass the event fields as a table", name ) );
            }
            data.emplace( "character",
                          cata_variant::from_string( cata_variant_type::character_id,
                                  event_field_to_string( cata_variant_type::character_id, "character", payload ) ) );
            break;
        }
    }

    g->events().send( cata::event( type, calendar::turn, std::move( data ) ) );
}

} // namespace

void cata::detail::reg_game_api( sol::state &lua )
{
    DOC( "Global game methods" );
    luna::userlib lib = luna::begin_lib( lua, "gapi" );

    luna::set_fx( lib, "get_avatar", &get_avatar );
    luna::set_fx( lib, "get_map", &get_map );
    DOC( "Returns the scenario the current game started with, or nil if no game is active." );
    luna::set_fx( lib, "get_scenario", []() -> const scenario * { return get_scenario(); } );
    DOC( "Sends a game event by name so statistics, achievements and the memorial keep working when the triggering logic is implemented in Lua.  " );
    DOC( "Event names and their fields are the `event_type` values and `event_spec` fields listed in `src/event.h`.  " );
    DOC( "The payload is a table keyed by the event's field names (e.g. `{ character = who, itype = \"marloss_berry\" }` for `consumes_marloss_item`), a bare Character-like object for events whose only field is `character`, or nil for events without fields.  " );
    DOC( "`character` fields accept a Character-like object, a character_id, or an integer id; `bool` fields take a Lua boolean; `int` fields take an integer; every other field takes a string (an integer is converted to its string form) that must be a valid value for the field, e.g. an existing item id.  " );
    DOC( "Unknown event names, unknown, missing or invalid fields raise Lua errors and send nothing.  `game_start` and `game_over` are sent only by the game." );
    DOC( "Events can do more than feed statistics, achievements and the memorial: some subscribers have gameplay effects (for example, `player_levels_spell` teaches the follow-up spells that leveling a spell grants), so send an event only when the action it describes actually happened." );
    luna::set_fx( lib, "send_event",
                  sol::overload(
                      []( const std::string & name, sol::this_state lua ) -> void { send_event_impl( name, sol::make_object( lua, sol::lua_nil ) ); },
                      &send_event_impl
                  ) );
    luna::set_fx( lib, "bub_to_abs",
                  sol::overload(
                      []( const tripoint_bub_ms & p ) -> tripoint_abs_ms { return bub_to_abs( p ); },
                      []( const tripoint_bub_sm & p ) -> tripoint_abs_sm { return bub_to_abs( p ); }
                  ) );
    luna::set_fx( lib, "abs_to_bub",
                  sol::overload(
                      []( const tripoint_abs_ms & p ) -> tripoint_bub_ms { return abs_to_bub( p ); },
                      []( const tripoint_abs_sm & p ) -> tripoint_bub_sm { return abs_to_bub( p ); }
                  ) );
    luna::set_fx( lib, "get_distribution_grid_tracker",
                  []() -> distribution_grid_tracker & { return get_distribution_grid_tracker(); } );
    luna::set_fx( lib, "light_ambient_lit", []() -> float { return LIGHT_AMBIENT_LIT; } );
    luna::set_fx( lib, "add_msg", sol::overload(
    add_msg_lua, []( sol::variadic_args va ) { add_msg_lua( game_message_type::m_neutral, va ); }
                  ) );
    DOC( "Teleports player to absolute coordinate in overmap" );
    luna::set_fx( lib, "place_player_overmap_at", []( const tripoint_abs_omt & p ) -> void { g->place_player_overmap( p ); } );
    DOC( "Teleports player to local coordinates within active map" );
    luna::set_fx( lib, "place_player_local_at", []( const tripoint_bub_ms & p ) -> void { g->place_player( p ); } );
    luna::set_fx( lib, "supports_dimensions", []() {
        const auto *world = g->get_active_world();
        return world && world->info->world_save_format != save_format::V1;
    } );
    luna::set_fx( lib, "is_world_type", []( const std::string & name ) {
        return world_type_id( name ).is_valid();
    } );
    DOC( "Returns the current dimension id. Empty string means the overworld." );
    luna::set_fx( lib, "get_current_dimension_id", []() -> std::string { return g->get_current_dimension_id().str(); } );
    DOC( "Moves the player into another dimension and loads the destination around required target_ms or target_omt." );
    DOC( "Moves the player to a position in another dimension, creating the dimension if needed. Does nothing if the player is already in that dimension.  " );
    DOC( "Returns false if the options are invalid or there is no safe landing spot.  " );
    DOC( "@alias OvermapTerrainLayout string[][][]" );
    DOC( "@class DimensionTravelOptions" );
    DOC( "@field dimension_id? string Target dimension id. Empty string means the overworld." );
    DOC( "@field target_ms? TripointAbsMs Absolute map-square destination. Required when target_omt is absent." );
    DOC( "@field target_omt? TripointAbsOmt Absolute overmap-terrain destination. Required when target_ms is absent." );
    DOC( "@field world_type? string World type for creating a new non-overworld dimension." );
    DOC( "@field bounds_min_omt? TripointAbsOmt Inclusive pocket dimension minimum overmap-terrain bound." );
    DOC( "@field bounds_max_omt? TripointAbsOmt Inclusive pocket dimension maximum overmap-terrain bound." );
    DOC( "@field boundary_terrain? string Map terrain used outside pocket bounds." );
    DOC( "@field boundary_overmap_terrain? string Overmap terrain used outside pocket bounds." );
    DOC( "@field overmap_terrain? OvermapTerrainLayout Optional z/y/x table anchored at bounds_min_omt." );
    DOC( "@field pregen_special_id? string Overmap special to force before loading the destination." );
    DOC( "@field pregen_special_omt? TripointAbsOmt Overmap-terrain position for pregen_special_id; defaults to target_omt." );
    DOC_PARAMS( "opts: DimensionTravelOptions" );
    luna::set_fx( lib, "place_player_dimension_at", []( sol::table opts ) -> bool {
        const auto parsed = parse_dimension_travel_options( opts );
        return parsed && place_player_dimension_at( *parsed );
    } );
    DOC( "Fully saves the game, then deletes an inactive, non-primary dimension from memory and save storage." );
    DOC_PARAMS( "dim_id: string" );
    luna::set_fx( lib, "delete_dimension", []( const std::string & dim_id ) -> bool {
        return g->delete_dimension( dimension_id( dim_id ) );
    } );
    DOC( "Fully saves the game, then deletes generated data for an inactive, non-primary dimension while keeping its loaded metadata." );
    DOC_PARAMS( "dim_id: string" );
    luna::set_fx( lib, "reset_dimension", []( const std::string & dim_id ) -> bool {
        return g->reset_dimension( dimension_id( dim_id ) );
    } );
    DOC( "Returns a counter that changes whenever the traits of a character may change: a mutation is gained or lost, or an enchantment grants or removes one." );
    luna::set_fx( lib, "trait_generation", &character_trait_generation );
    DOC( "True with the chance `x` in `y`." );
    luna::set_fx( lib, "x_in_y", []( const double x, const double y ) -> bool { return x_in_y( x, y ); } );
    DOC( "The points of a straight line, without its start. `t` picks one of the lines between two points." );
    luna::set_fx( lib, "line_to", []( const tripoint_bub_ms & from, const tripoint_bub_ms & to,
                                      const int t ) -> std::vector<tripoint_bub_ms> { return line_to( from, to, t ); } );
    DOC( "How good the water at a tile is for fishing, from 0 for none to 5." );
    luna::set_fx( lib, "good_fishing_spot", &iuse::good_fishing_spot );
    DOC( "The vehicle that the avatar controls from afar, or nil." );
    luna::set_fx( lib, "get_remote_vehicle", []() -> sol::optional<wrapped_vehicle> {
        auto *const veh = g->remoteveh();
        return veh ? sol::optional<wrapped_vehicle>( wrapped_vehicle{ .pos = veh->bub_ms_location(), .v = veh } ) : sol::nullopt;
    } );
    DOC( "Whether a multiple of `interval` passed in this turn. Use it in on_turn, since a turn can cover more than a second." );
    luna::set_fx( lib, "once_every", []( const time_duration & interval ) -> bool { return action_time_scale::once_every_this_tick( interval ); } );
    luna::set_fx( lib, "season_length", []() -> time_duration { return calendar::season_length(); } );
    luna::set_fx( lib, "current_turn", []() -> time_point { return calendar::turn; } );
    luna::set_fx( lib, "turn_zero", []() -> time_point { return calendar::turn_zero; } );
    DOC( "When the cataclysm started." );
    luna::set_fx( lib, "start_of_cataclysm", []() -> time_point { return calendar::start_of_cataclysm; } );
    luna::set_fx( lib, "before_time_starts", []() -> time_point { return calendar::before_time_starts; } );
    luna::set_fx( lib, "bodytemp_cold",
                  []() -> int { return units::to_legacy_bodypart_temp( BODYTEMP_COLD ); } );
    luna::set_fx( lib, "bodytemp_norm",
                  []() -> int { return units::to_legacy_bodypart_temp( BODYTEMP_NORM ); } );
    luna::set_fx( lib, "bodytemp_hot",
                  []() -> int { return units::to_legacy_bodypart_temp( BODYTEMP_HOT ); } );
    luna::set_fx( lib, "rng", sol::resolve<int( int, int )>( &rng ) );
    DOC( "Random number from a normal distribution." );
    luna::set_fx( lib, "normal_roll", &normal_roll );
    DOC( "Override weather for all OMTs in a radius around center. Radius is in OMT tiles.  Optionally expires at a given time_point." );
    luna::set_fx( lib, "set_omt_weather_override",
                  []( const tripoint_abs_omt & center, const int radius,
    const std::string & weather, const sol::optional<time_point> &expires_at ) -> void {
        if( radius < 0 )
        {
            throw std::runtime_error( "set_omt_weather_override radius must be non-negative" );
        }
        const auto weather_id = weather_type_id( weather );
        if( !weather_id.is_valid() )
        {
            throw std::runtime_error( string_format( "invalid weather id: %s", weather ) );
        }
        const auto maybe_expires_at = expires_at ?
        std::optional<time_point>( *expires_at ) :
        std::nullopt;
        get_weather().set_omt_weather_override( {
            .center = center,
            .radius = radius,
            .weather = weather_id,
            .expires_at = maybe_expires_at
        } );
        get_weather().set_nextweather( calendar::turn );
    } );
    DOC( "Clear weather overrides for all OMTs in a radius around center. Radius is in OMT tiles." );
    luna::set_fx( lib, "clear_omt_weather_override",
    []( const tripoint_abs_omt & center, const int radius ) -> void {
        if( radius < 0 )
        {
            throw std::runtime_error( "clear_omt_weather_override radius must be non-negative" );
        }
        get_weather().clear_omt_weather_override( center, radius );
        get_weather().set_nextweather( calendar::turn );
    } );
    DOC( "Clear every active OMT weather override." );
    luna::set_fx( lib, "clear_all_omt_weather_overrides", []() -> void {
        get_weather().clear_all_omt_weather_overrides();
        get_weather().set_nextweather( calendar::turn );
    } );
    DOC( "Get the current weather at the player's position, at any time (not only when it changes).  " );
    DOC( "Same object as `params.weather` in the weather hooks." );
    luna::set_fx( lib, "get_weather", []() -> weather_state { return get_weather().get_state(); } );
    DOC( "Get the current OMT weather override at a location, or nil if none is set." );
    DOC( "Amount of rain that fell on a tile during the last while." );
    luna::set_fx( lib, "get_recent_rain", []( const tripoint_bub_ms & pos,
    const time_duration & during ) -> int {
        return sum_conditions( calendar::turn - during, calendar::turn, bub_to_abs( pos ) ).rain_amount;
    } );
    luna::set_fx( lib, "get_omt_weather_override",
    []( const tripoint_abs_omt & location ) -> sol::optional<std::string> {
        if( const weather_type_id *result = get_weather().get_omt_weather_override( location ) )
        {
            return result->str();
        }
        return sol::nullopt;
    } );
    DOC( "Returns true if an OMT weather override exists at the given location." );
    luna::set_fx( lib, "has_omt_weather_override",
    []( const tripoint_abs_omt & location ) -> bool {
        return get_weather().has_omt_weather_override( location );
    } );
    DOC( "Get recent player message log entries. Returns array of { time=string, text=string }." );
    luna::set_fx( lib, "get_messages", []( sol::this_state lua_this, const int count ) {
        sol::state_view lua( lua_this );
        auto out = lua.create_table();
        const auto clamped = std::max( 0, count );
        auto entries = Messages::recent_messages( static_cast<size_t>( clamped ) );
        auto indices = std::views::iota( size_t{ 0 }, entries.size() );
        std::ranges::for_each( indices, [&]( const size_t idx ) {
            const auto &entry = entries[idx];
            auto row = lua.create_table_with(
                           "time", entry.first,
                           "text", entry.second
                       );
            out[idx + 1] = row;
        } );
        return out;
    } );
    DOC( "Get recent Lua console log entries. Returns array of { level=string, text=string, from_user=bool }." );
    luna::set_fx( lib, "get_lua_log", []( sol::this_state lua_this, const int count ) {
        sol::state_view lua( lua_this );
        auto out = lua.create_table();
        const auto clamped = std::max( 0, count );
        const auto &entries = cata::get_lua_log_instance().get_entries();
        const auto take = std::min( static_cast<size_t>( clamped ), entries.size() );
        auto indices = std::views::iota( size_t{ 0 }, take );
        const auto level_name = []( const cata::LuaLogLevel level ) -> std::string {
            switch( level )
            {
                case cata::LuaLogLevel::Input:
                    return "input";
                case cata::LuaLogLevel::Info:
                    return "info";
                case cata::LuaLogLevel::Warn:
                    return "warn";
                case cata::LuaLogLevel::Error:
                    return "error";
                case cata::LuaLogLevel::DebugMsg:
                    return "debug";
            }
            return "unknown";
        };
        std::ranges::for_each( indices, [&]( const size_t idx ) {
            const auto &entry = entries[idx];
            auto row = lua.create_table_with(
                           "level", level_name( entry.level ),
                           "text", entry.text,
                           "from_user", entry.level == cata::LuaLogLevel::Input
                       );
            out[idx + 1] = row;
        } );
        return out;
    } );
    DOC( "Registers `fn` to run once every `interval` of game time.  " );
    DOC( "`fn` receives no arguments. Return `false` from it to unregister it; any other return value keeps it registered." );
    luna::set_fx( lib, "add_on_every_x_hook",
    []( sol::this_state lua_this, time_duration interval, sol::protected_function f ) {
        sol::state_view lua( lua_this );
        std::vector<on_every_x_hooks> &hooks = lua["game"]["cata_internal"]["on_every_x_hooks"];
        const auto added = on_every_x_hooks::entry{ .run = f };
        for( auto &entry : hooks ) {
            if( entry.interval == interval ) {
                entry.functions.push_back( added );
                return;
            }
        }
        hooks.push_back( { .interval = interval, .functions = { added } } );
    } );

    DOC( "Register a Lua-defined action menu entry in the in-game action menu.  " );
    DOC( "Takes a table with keys:  " );
    DOC( "* `id` (string): Unique entry id. Registering the same id again replaces the old entry.  " );
    DOC( "* `fn` (function): Called with no arguments when the entry is selected.  " );
    DOC( "* `name` (string, optional): Displayed text. Defaults to `id`.  " );
    DOC( "* `category` (string, optional): Submenu to show the entry in. Defaults to `misc`. Built-in categories are `look`, `interact`, `inventory`, `combat`, `craft`, `info`, `misc` and `debug`; `back` places it in the top-level menu, and any other id adds a new submenu.  " );
    DOC( "* `hotkey` (string, optional): Key name for the entry's hotkey." );
    luna::set_fx( lib, "register_action_menu_entry", []( sol::table opts ) -> void {
        auto id = opts.get_or( "id", std::string{} );
        auto name = opts.get_or( "name", std::string{} );
        auto category_id = opts.get_or( "category", std::string{ "misc" } );
        auto hotkey = opts.get<sol::optional<std::string>>( "hotkey" );
        auto hotkey_value = std::optional<std::string>{};
        if( hotkey )
        {
            hotkey_value = std::move( *hotkey );
        }
        auto fn = opts.get_or<sol::protected_function>( "fn", sol::lua_nil );
        cata::lua_action_menu::register_entry( {
            .id = std::move( id ),
            .name = std::move( name ),
            .category_id = std::move( category_id ),
            .hotkey = std::move( hotkey_value ),
            .fn = std::move( fn ),
        } );
    } );

    DOC( "Spawns a new item. Same as Item::spawn " );
    DOC( "`count` sets the item's charges, not the number of items: exactly one item is created." );
    DOC( "For stackable (count-by-charges) items such as ammo, `count` is the stack size. For non-stackable items, pass a negative value (e.g. -1), since a positive one is still applied as charges. Tools spawned with a negative value get their default charges." );
    luna::set_fx( lib, "create_item", []( const itype_id & itype, int count ) -> detached_ptr<item> {
        return item::spawn( itype, calendar::turn, count );
    } );

    DOC( "Spawns a new item that was made some time ago. Options: `type`, `age`, a TimeDuration, and `charges`, the default ones if left out." );
    luna::set_fx( lib, "create_old_item", []( const sol::table & opts ) -> detached_ptr<item> {
        static constexpr auto known = std::to_array<std::string_view>( { "type", "age", "charges" } );
        cata::reject_unknown_options( "gapi.create_old_item", opts, known );
        return item::spawn( opts.get<itype_id>( "type" ), calendar::turn - opts.get<time_duration>( "age" ),
                            opts.get_or( "charges", -1 ) );
    } );
    DOC( "Every item type that an item group can give, in the order of their ids." );
    luna::set_fx( lib, "get_item_group_types", []( const std::string & group ) ->
    std::vector<itype_id> {
        auto types = item_group::every_possible_item_from( item_group_id( group ) )
        | std::views::transform( []( const itype * type ) { return type->get_id(); } ) | std::ranges::to<std::vector<itype_id>>();
        std::ranges::sort( types, {}, []( const itype_id & type ) { return type.str(); } );
        return types;
    } );
    DOC( "The materials that a compactor can press into something." );
    luna::set_fx( lib, "get_compactable_materials", []() -> std::vector<material_id> {
        return materials::get_compactable() | std::views::transform( &material_type::id )
        | std::ranges::to<std::vector<material_id>>();
    } );

    DOC_RETURNS( "Creature?" );
    luna::set_fx( lib, "get_creature_at", sol::overload(
    []( const tripoint_bub_ms & p, sol::optional<bool> allow_hallucination ) -> Creature * {
        return g->critter_at<Creature>( p, allow_hallucination.value_or( false ) );
    },
    []( const tripoint & p, sol::optional<bool> allow_hallucination ) -> Creature * {
        return g->critter_at<Creature>( tripoint_bub_ms( p ), allow_hallucination.value_or( false ) );
    } ) );
    DOC( "Asks the player what to do with a liquid, such as drinking it or filling a container. Returns the charges that are left, which the caller has to keep, and whether the player chose something to do." );
    DOC( "`radius` is how far away a container can be. Defaults to 0." );
    luna::set_fx( lib, "handle_liquid", []( detached_ptr<item> &liquid,
    sol::optional<int> radius ) -> std::tuple<int, bool> {
        const auto handled = liquid_handler::handle_liquid( std::move( liquid ), radius.value_or( 0 ) );
        return { liquid ? liquid->charges : 0, handled };
    } );
    DOC( "Asks the player what to do with a liquid that lies on the map or in a container there. What is left stays there." );
    DOC( "Options: `item`, and `radius`, how far away containers can be. Returns whether the player chose something to do." );
    luna::set_fx( lib, "handle_liquid_in_place", []( const sol::table & opts ) -> bool {
        static constexpr auto known = std::to_array<std::string_view>( { "item", "radius" } );
        cata::reject_unknown_options( "gapi.handle_liquid_in_place", opts, known );
        return liquid_handler::handle_liquid( opts.get<item &>( "item" ), opts.get_or( "radius", 0 ) );
    } );
    DOC( "Asks the player what to do with a new liquid until all of it is gone. Containers can be `radius` tiles away." );
    luna::set_fx( lib, "handle_all_liquid", []( detached_ptr<item> &liquid, const int radius ) {
        liquid_handler::handle_all_liquid( std::move( liquid ), radius );
    } );
    DOC( "The avatar starts to pick up an item from the map." );
    luna::set_fx( lib, "pick_up", []( item & it ) {
        auto &you = get_avatar();
        you.assign_activity( std::make_unique<player_activity>( std::make_unique<pickup_activity_actor>(
        std::vector<pickup::pick_drop_selection> { { &it, std::nullopt, {} } }, you.bub_pos() ) ) );
    } );
    DOC_RETURNS( "Monster?" );
    luna::set_fx( lib, "get_monster_at", sol::overload(
    []( const tripoint_bub_ms & p, sol::optional<bool> allow_hallucination ) -> monster * {
        return g->critter_at<monster>( p, allow_hallucination.value_or( false ) );
    },
    []( const tripoint & p, sol::optional<bool> allow_hallucination ) -> monster * {
        return g->critter_at<monster>( tripoint_bub_ms( p ), allow_hallucination.value_or( false ) );
    } ) );
    DOC_RETURNS( "Monster?" );
    luna::set_fx( lib, "place_monster_at", sol::overload(
    []( const mtype_id & id, const tripoint_bub_ms & p ) { return place_lua_monster_around( id, p, 0 ); },
    []( const mtype_id & id, const tripoint & p ) { return place_lua_monster_around( id, tripoint_bub_ms( p ), 0 ); } ) );
    DOC_RETURNS( "Monster?" );
    luna::set_fx( lib, "place_monster_around", sol::overload(
    []( const mtype_id & id, const tripoint_bub_ms & p, const int radius ) {
        return place_lua_monster_around( id, p, radius );
    },
    []( const mtype_id & id, const tripoint & p, const int radius ) {
        return place_lua_monster_around( id, tripoint_bub_ms( p ), radius );
    } ) );
    luna::set_fx( lib, "spawn_hallucination", sol::overload(
                      []( const tripoint_bub_ms & p ) -> bool { return g->spawn_hallucination( p ); },
                      []( const tripoint & p ) -> bool { return g->spawn_hallucination( tripoint_bub_ms( p ) ); } ) );
    DOC_RETURNS( "Character?" );
    luna::set_fx( lib, "get_character_at", sol::overload(
    []( const tripoint_bub_ms & p, sol::optional<bool> allow_hallucination ) -> Character * {
        return g->critter_at<Character>( p, allow_hallucination.value_or( false ) );
    },
    []( const tripoint & p, sol::optional<bool> allow_hallucination ) -> Character * {
        return g->critter_at<Character>( tripoint_bub_ms( p ), allow_hallucination.value_or( false ) );
    } ) );
    DOC_RETURNS( "Npc?" );
    luna::set_fx( lib, "get_npc_at", sol::overload(
    []( const tripoint_bub_ms & p, sol::optional<bool> allow_hallucination ) -> npc * {
        return g->critter_at<npc>( p, allow_hallucination.value_or( false ) );
    },
    []( const tripoint & p, sol::optional<bool> allow_hallucination ) -> npc * {
        return g->critter_at<npc>( tripoint_bub_ms( p ), allow_hallucination.value_or( false ) );
    } ) );

    luna::set_fx( lib, "choose_adjacent",
                  []( const std::string & message,
    sol::optional<bool> allow_vertical ) -> std::optional<tripoint_bub_ms> {
        return choose_adjacent( message, allow_vertical.value_or( false ) );
    } );
    DOC_PARAMS( "message: string", "failure_message: string",
                "allowed: ActionId|fun(pos: TripointBubMs): boolean", "allow_vertical: boolean?" );
    DOC_RETURNS( "TripointBubMs?" );
    luna::set_fx( lib, "choose_adjacent_highlight", sol::overload(
                      []( const std::string & message, const std::string & failure_message, const action_id & actionId,
    sol::optional<bool> allow_vertical ) -> std::optional<tripoint_bub_ms> {
        return choose_adjacent_highlight( message, failure_message, actionId, allow_vertical.value_or( false ) );
    }, [](
        const std::string & message,
        const std::string & failure_message,
        const std::function < auto( const tripoint_bub_ms & ) -> bool > &allowed,
        sol::optional<bool> allow_vertical
    ) -> std::optional<tripoint_bub_ms> {
        return choose_adjacent_highlight( message, failure_message, allowed, allow_vertical.value_or( false ) );
    } ) );
    luna::set_fx( lib, "choose_adjacent_uilist", [](
                      const std::string & message,
                      const std::string & failure_message,
                      const sol::protected_function & allowed,
                      const sol::protected_function & name
    ) -> std::optional<tripoint_bub_ms> {
        return choose_adjacent_uilist( message, failure_message, allowed, name );
    } );
    DOC_RETURNS( "TripointBubMs?, TripointBubMs?" );
    luna::set_fx( lib, "choose_area", [](
                      const std::string & message,
                      const tripoint_bub_ms & start_pos,
                      const bool allow_vertical
    ) -> std::optional<std::pair<tripoint_bub_ms, tripoint_bub_ms>> {
        return choose_area( message, start_pos, allow_vertical );
    } );

    luna::set_fx( lib, "choose_direction", []( const std::string & message,
    sol::optional<bool> allow_vertical ) -> std::optional<tripoint_rel_ms> {
        return choose_direction( message, allow_vertical.value_or( false ) );
    } );
    luna::set_fx( lib, "look_around", []() {
        return g->look_around();
    } );

    DOC( "Lets the player look around from a tile next to the avatar, given as the way to it." );
    luna::set_fx( lib, "peek", []( const tripoint_rel_ms & way ) { g->peek( way ); } );
    DOC( "Rolls whether the avatar slips while climbing, and says so." );
    luna::set_fx( lib, "slip_down", []() -> bool { return g->slip_down(); } );

    luna::set_fx( lib, "play_variant_sound",
                  sol::overload(
                      sol::resolve<void( const std::string &, const std::string &, int, bool )>
                      ( &sfx::play_variant_sound ),
                      sol::resolve<void( const std::string &, const std::string &, int,
                                         units::angle, double, double, bool )>( &sfx::play_variant_sound )
                  ) );
    luna::set_fx( lib, "play_ambient_variant_sound", &sfx::play_ambient_variant_sound );
    DOC( "Plays an audio clip until the activity of the avatar ends. Creatures do not hear it." );
    luna::set_fx( lib, "play_activity_sound", &sfx::play_activity_sound );
    DOC( "Volume in percent at which the avatar hears a sound of `volume`, such as `\"60 dB\"`, from `pos`." );
    DOC_PARAMS( "pos: TripointBubMs", "volume: string|integer" );
    luna::set_fx( lib, "get_heard_volume", []( const tripoint_bub_ms & pos,
    const sol::object & volume ) -> int {
        return sfx::get_heard_volume( pos, cata::decibels_from_lua( volume ) );
    } );
    DOC( "Makes a sound that creatures hear and react to." );
    DOC( "Options: `pos`, `volume` such as `\"60 dB\"`, `category` such as `activity`, `text` to describe it, `id` and `variant` of the audio clip, `source`, the Character or Monster who makes it, `movement` if it comes from moving, and `monster_faction`, false to hide from monsters which side the Character is on." );
    luna::set_fx( lib, "sound", &lua_sound );
    DOC( "Blows up a tile. Options: `pos`, `damage`, `radius`, `fire`, and for fragments `fragment_damage`, `fragment_range` and `fragment_armor_mult`, which multiplies the armor against them, `source`, the Creature that gets the kills, and `at_once` if it cannot wait until the end of the turn." );
    luna::set_fx( lib, "explosion", &lua_explosion );
    DOC( "Blinds and deafens whoever is near a tile, the avatar included." );
    luna::set_fx( lib, "flashbang", []( const tripoint_bub_ms & pos ) { explosion_handler::flashbang( pos, false, "explosion" ); } );
    DOC( "Queues an event for later. Options: `type` such as `spawn_wyrms` or `temple_open`, `delay`, a TimeDuration, `pos`, the TripointAbsSm it happens at instead of the place of the avatar, and `once` to skip it if one of its type waits already." );
    luna::set_fx( lib, "add_timed_event", &lua_add_timed_event );
    DOC( "Works the gate whose control is on a tile, at once. Tells the player what happened." );
    luna::set_fx( lib, "toggle_gate", []( const tripoint_bub_ms & pos ) { gates::toggle_gate( pos ); } );
    DOC( "Lets a character start to hack the lock on a tile, if it has a tool for that. Returns whether it started." );
    luna::set_fx( lib, "start_hacking", []( Character & who, const tripoint_bub_ms & pos ) -> bool { return iexamine::try_start_hacking( *who.as_player(), pos ); } );
    DOC( "Asks a yes or no question. With the option FORCE_CAPITAL_YN, only capital letters answer it." );
    luna::set_fx( lib, "query_yn", []( const std::string & text ) -> bool { return query_yn( text ); } );
    DOC( "Shows a text that the confirm or cancel key closes." );
    luna::set_fx( lib, "popup", []( const std::string & text ) {
        // Shows what changed behind the popup, such as new messages.
        g->invalidate_main_ui_adaptor();
        popup( text );
    } );
    DOC( "Lets the player choose one of the items at hand. Options: `title`, and optionally `filter`, which gets an Item and returns whether to offer it. Returns nil if the player chooses none.  " );
    DOC( "Instead of `filter`, `items` can list the items to offer, such as some of those from `Character:items_in_reach`. With `items`, these work too: `denials`, the reason why the item at the same place in `items` cannot be chosen, or an empty text; `hint`; `none`, shown if there is no item to offer; `radius`, how far away the items may lie; `weapon_columns` to show the damage of each; and `user`, whose items they are, if not the avatar." );
    DOC_RETURNS( "Item?" );
    luna::set_fx( lib, "choose_item", &lua_choose_item );
    DOC( "Takes the ammo or contents out of an item of the avatar. Returns whether it worked." );
    luna::set_fx( lib, "unload_item", []( item & it ) -> bool { return avatar_funcs::unload_item( get_avatar(), it ); } );
    DOC( "Adds a line to the memorial log that no event stands for, by its id in `src/event/record_texts.cpp`." );
    luna::set_fx( lib, "remember", []( const std::string & id ) { records::remember( id ); } );
    DOC( "A volume as a number in the units that the player chose." );
    luna::set_fx( lib, "format_volume", []( const units::volume & volume ) { return format_volume( volume ); } );
    DOC( "The short name of the volume units that the player chose." );
    luna::set_fx( lib, "volume_units_abbr", []() -> std::string { return volume_units_abbr(); } );
    DOC( "The full name of the volume units that the player chose." );
    luna::set_fx( lib, "volume_units_long", []() -> std::string { return volume_units_long(); } );
    DOC( "An amount of cents as text in dollars." );
    luna::set_fx( lib, "format_money", []( const int cents ) -> std::string { return format_money( cents ); } );
    DOC( "How long an activity with this much work lasts at the current time scale." );
    luna::set_fx( lib, "activity_time", []( const time_duration & work ) -> time_duration {
        return time_duration::from_turns( action_time_scale::activity_turns_for_progress( to_moves<int>( work ) ) );
    } );
    DOC( "Chance in percent that an operation on a bionic of this difficulty succeeds, given `Character:bionics_skill`." );
    luna::set_fx( lib, "bionic_success_chance", []( const float skill, const int difficulty ) -> int { return bionic_manip_cos( skill, difficulty ); } );
    DOC( "Asks whether to take the controlling bionic out of a prototype cyborg, and tries it. Options: `item`, the cyborg, `pos`, the couch it lies on, and `installer`." );
    luna::set_fx( lib, "rescue_cyborg", []( const sol::table & opts ) {
        static constexpr auto known = std::to_array<std::string_view>( { "item", "pos", "installer" } );
        cata::reject_unknown_options( "gapi.rescue_cyborg", opts, known );
        g->save_cyborg( &opts.get<item &>( "item" ), opts.get<tripoint_bub_ms>( "pos" ),
                        opts.get<Character &>( "installer" ) );
    } );
    DOC( "A weight as a number in the units that the player chose." );
    luna::set_fx( lib, "convert_weight", []( const units::mass & weight ) -> double { return convert_weight( weight ); } );
    DOC( "The name of the weight units that the player chose." );
    luna::set_fx( lib, "weight_units", []() -> std::string { return weight_units(); } );
    DOC( "Like place_monster_around, but the monster does not start out evolved." );
    DOC_RETURNS( "Monster?" );
    luna::set_fx( lib, "place_critter_around",
    []( const mtype_id & id, const tripoint_bub_ms & center, int radius ) -> monster * { // *NOPAD*
        return g->place_critter_around( id, center, radius );
    } );

    DOC( "Places a monster exactly on a tile, not evolved. Returns nil if there is no room." );
    DOC_RETURNS( "Monster?" );
    luna::set_fx( lib, "place_critter_at", []( const mtype_id & id,
    const tripoint_bub_ms & pos ) -> monster * { // *NOPAD*
        return g->place_critter_at( id, pos );
    } );
    DOC( "Whether a creature could stand on a tile, and none does." );
    luna::set_fx( lib, "is_empty", []( const tripoint_bub_ms & pos ) -> bool { return g->is_empty( pos ); } );
    DOC( "The number of creatures in the active area." );
    luna::set_fx( lib, "count_creatures", []() -> int { return static_cast<int>( g->num_creatures() ); } );
    DOC( "The direction from one tile to another." );
    luna::set_fx( lib, "angle_to", []( const tripoint_bub_ms & from,
                                       const tripoint_bub_ms & to ) -> units::angle { return coord_to_angle( from, to ); } );
    DOC( "One of the things that a speaker, such as a monster type, says: a table with the translated `text` and the `volume`, such as `\"60 dB\"`." );
    DOC_RETURNS( "{ text: string, volume: string }" );
    luna::set_fx( lib, "get_speech", []( const std::string & speaker,
    sol::this_state lua ) -> sol::table {
        const auto &speech = get_speech( speaker );
        return sol::state_view( lua ).create_table_with( "text", speech.text.translated(), "volume",
                std::to_string( speech.volume ) + " dB" );
    } );
    DOC( "Translated name of a body part." );
    luna::set_fx( lib, "body_part_name", []( const bodypart_id & part ) -> std::string { return body_part_name( part ); } );
    DOC( "Translated name of a body part as the object of a sentence. Some languages change it there." );
    luna::set_fx( lib, "body_part_name_accusative", []( const bodypart_id & part ) -> std::string { return body_part_name_accusative( part ); } );

    DOC( "The points up to this far away, nearest first." );
    luna::set_fx( lib, "closest_points_first", []( const tripoint_bub_ms & center, int radius ) {
        return closest_points_first( center, radius );
    } );
    DOC( "The longest duration that an effect of this type can reach." );
    luna::set_fx( lib, "get_effect_max_duration", []( const efftype_id & id ) { return id->get_max_duration(); } );

    luna::set_fx( lib, "add_npc_follower", []( npc & p ) { g->add_npc_follower( p.getID() ); } );
    luna::set_fx( lib, "remove_npc_follower", []( npc & p ) { g->remove_npc_follower( p.getID() ); } );

    luna::set_fx( lib, "fling_creature", []( Creature & c, const units::angle & dir, float force,
    bool controlled ) {
        g->fling_creature( &c, dir, force, controlled );
    } );

    DOC( "Counts monster kills by monster type and by species.  " );
    DOC( "Takes a table with these keys. The game shows a debug message for any other key.  " );
    DOC( "* `who` (Character): Whose kills to count. Required. The game records only the avatar's kills, so every `who` gets the avatar's count.  " );
    DOC( "* `mon_ids` (MonsterTypeId[], optional): Adds the kills of each monster type.  " );
    DOC( "* `species_ids` (SpeciesTypeId[], optional): Adds the kills of each species.  " );
    DOC( "The result is the sum of the counts of all entries. A kill that matches two entries counts twice.  " );
    DOC( "Examples after the avatar kills 2 `mon_zombie` (species `ZOMBIE` and `HUMAN`) and 1 `mon_dog`:" );
    DOC( "```lua" );
    DOC( "local you = gapi.get_avatar()" );
    DOC( "local zombie, dog = MonsterTypeId.new(\"mon_zombie\"), MonsterTypeId.new(\"mon_dog\")" );
    DOC( "local ZOMBIE, HUMAN = SpeciesTypeId.new(\"ZOMBIE\"), SpeciesTypeId.new(\"HUMAN\")" );
    DOC( "gapi.get_kill_count({ who = you, mon_ids = { zombie } }) -- 2" );
    DOC( "gapi.get_kill_count({ who = you, mon_ids = { zombie, dog } }) -- 3" );
    DOC( "gapi.get_kill_count({ who = you, species_ids = { ZOMBIE } }) -- 2" );
    DOC( "gapi.get_kill_count({ who = you, species_ids = { ZOMBIE, HUMAN } }) -- 4, each zombie is in both species" );
    DOC( "gapi.get_kill_count({ who = you, mon_ids = { zombie }, species_ids = { ZOMBIE } }) -- 4" );
    DOC( "gapi.get_kill_count({ who = you, mon_ids = { zombie, zombie } }) -- 4" );
    DOC( "gapi.get_kill_count({ who = you }) -- 0" );
    DOC( "gapi.get_kill_count({ mon_ids = { zombie } }) -- error: `who` must be a Character" );
    DOC( "gapi.get_kill_count({ who = you, mon_ids = zombie }) -- error: `mon_ids` must be a list of ids" );
    DOC( "```" );
    luna::set_fx( lib, "get_kill_count", []( sol::table opts ) -> int {
        // Require `who` so scripts already pass it once each character has its own kill tracker.
        if( !opts.get<sol::object>( "who" ).is<Character>() )
        {
            throw std::runtime_error( "get_kill_count: `who` must be a Character" );
        }
        const auto &kill_tracker = g->get_kill_tracker();
        auto result = 0;
        for( auto &&[key, value] : opts )
        {
            const auto name = key.is<std::string>() ? key.as<std::string>() : std::string( "<non-string>" );
            if( name == "mon_ids" ) {
                for( const auto &id : read_kill_ids<mtype_id>( value, name ) ) {
                    result += kill_tracker.kill_count( id );
                }
            } else if( name == "species_ids" ) {
                for( const auto &id : read_kill_ids<species_id>( value, name ) ) {
                    result += kill_tracker.kill_count( id );
                }
            } else if( name != "who" ) {
                debugmsg( "get_kill_count: unknown key %s", name );
            }
        }
        return result;
    } );

    DOC( "Opens an item selection menu listing the player's inventory and nearby items that pass a filter, and returns the chosen item or nil.  " );
    DOC( "Takes a table with keys:  " );
    DOC( "* `title` (string): Menu title.  " );
    DOC( "* `failure` (string): Message shown when no item passes the filter.  " );
    DOC( "* `check` (function): Filter called with a table { item = Item }. Must return a boolean.  " );
    DOC( "* `radius` (integer, optional): Search radius for nearby items. Defaults to the pickup range." );
    DOC_RETURNS( "Item?" );
    luna::set_fx( lib, "inv_map_splice", []( sol::table opts ) -> item* {
        auto title = opts.get<std::string>( "title" );
        auto failure = opts.get<std::string>( "failure" );
        auto radius = opts.get_or<int>( "radius", PICKUP_RANGE );
        auto fn = opts.get<sol::protected_function>( "check" );
        auto &state = *DynamicDataLoader::get_instance().lua.get();
        return g->inv_map_splice( [&]( const item & e )
        {
            auto params = state.lua.create_table();
            params["item"] = &e;
            sol::protected_function_result res = fn( params );

            check_func_result( res );
            if( res.get_type() != sol::type::boolean ) {
                debugmsg( "Expected boolean result in `inv_map_splice` lua callback. Defaulting to false" );
                return false;
            }
            return res.get<bool>();
        }, title, radius, failure );
    } );

    DOC( "Returns items on the map within a radius of a point, matching every given filter, as an array of Item.  " );
    DOC( "Items inside containers on the ground are included, unless `nested` is false.  " );
    DOC( "Takes a table where each key is a filter; unknown keys show a debug message and are ignored. Available filters:  " );
    DOC( "* `pos` (Tripoint): Center point to search around.  " );
    DOC( "* `radius` (integer, optional): Search radius in tiles. Defaults to the pickup range.  " );
    DOC( "* `nested` (boolean, optional): Whether to look into containers. Defaults to true.  " );
    DOC( "* `category` (string or string[]): Item category id is one of these, e.g. \"food\".  " );
    DOC( "* `type` (ItemTypeId or ItemTypeId[]): Item type is one of these.  " );
    DOC( "* `is_food` (boolean): Whether the item is food.  " );
    DOC( "* `can_revive` (boolean): Whether the item is a corpse that can rise again.  " );
    DOC( "* `flags` (FlagId or FlagId[]): Item has at least one of these flags.  " );
    DOC( "* `need_charges` (boolean): Tool items must have charges left.  " );
    DOC( "* `has_charges` (table): { id = ItemTypeId, amount = integer }: item type is `id` and has at least `amount` charges.  " );
    DOC( "* `addiction_type` (AddictionType, string, or array of those): Comestible's addiction type is one of these, e.g. `AddictionType.ALCOHOL` or `\"alcohol\"`.  " );
    DOC( "* `material` (MaterialTypeId, string, or array of those): Item is made of at least one of these materials, e.g. `\"stone\"`.  " );
    DOC( "The `worn` and `wielded` filters only apply to `Character:get_items_if` and are ignored here." );
    luna::set_fx( lib, "get_items_if", []( sol::this_state s, sol::table filters ) -> sol::table {
        sol::state_view lua( s );
        const auto pos = filters["pos"].get<tripoint_bub_ms>();
        const auto radius = filters.get_or<int>( "radius", PICKUP_RANGE );
        const auto nested = filters.get_or( "nested", true );
        const auto parsed = item_filters_from_lua( filters, { "pos", "radius", "nested" } );
        if( parsed.worn || parsed.wielded )
        {
            debugmsg( "`worn`/`wielded` filters are not applicable to map items and were ignored" );
        }
        auto out = lua.create_table();
        auto idx = 1;
        auto collect = [&]( item * node ) -> void {
            if( matches_item_filters( parsed, *node ) )
            {
                out[idx++] = node;
            }
        };
        for( const auto pt : g->m.points_in_radius( pos, radius ) )
        {
            for( const auto *it : g->m.i_at( pt ) ) {
                // visit_items covers the item itself and everything inside its containers
                const_cast<item *>( it )->visit_items( [&]( item * node, item * ) -> VisitResponse {
                    collect( node );
                    return nested ? VisitResponse::NEXT : VisitResponse::SKIP;
                } );
            }
        }
        return out;
    } );

    DOC( "Opens an item selection menu listing the player's inventory and nearby items that match the given filters, and returns the chosen item or nil.  " );
    DOC( "Takes a table with keys:  " );
    DOC( "* `title` (string): Menu title.  " );
    DOC( "* `failure` (string): Message shown when no item passes the filter.  " );
    DOC( "* `radius` (integer, optional): Search radius for nearby items. Defaults to the pickup range.  " );
    DOC( "* plus any filter key accepted by `gapi.get_items_if` (e.g. `category`, `type`, `is_food`, `flags`, `need_charges`, `has_charges`, `addiction_type`, `material`).  " );
    DOC( "Containers whose contents match a filter are listed as well; the returned item is then the container itself." );
    luna::set_fx( lib, "inv_map_splice_if", []( sol::table opts ) -> item* {
        auto title = opts.get<std::string>( "title" );
        auto failure = opts.get<std::string>( "failure" );
        auto radius = opts.get_or<int>( "radius", PICKUP_RANGE );
        const auto parsed = item_filters_from_lua( opts, { "title", "failure", "radius" } );
        const auto matches = [&parsed]( const item & e ) -> bool {
            auto found = false;
            // visit_items covers the item itself and everything inside its containers
            const_cast<item &>( e ).visit_items( [&]( item * node, item * ) -> VisitResponse {
                if( matches_item_filters( parsed, *node ) )
                {
                    found = true;
                    return VisitResponse::ABORT;
                }
                return VisitResponse::NEXT;
            } );
            return found;
        };
        return g->inv_map_splice( matches, title, radius, failure );
    } );

    DOC( "Runs a function editing the player's inventory and nearby items.  " );
    DOC( "Takes a table with keys:  " );
    DOC( "* `func` (function): Editing function called with a table { item = Item }. Must return a boolean.  " );
    DOC( "* `radius` (integer, optional): Search radius for nearby items. Defaults to the pickup range." );
    luna::set_fx( lib, "map_inv_edit", []( sol::table opts ) -> void {
        auto radius = opts.get_or<int>( "radius", PICKUP_RANGE );
        auto fn = opts.get<sol::protected_function>( "func" );
        auto &state = *DynamicDataLoader::get_instance().lua.get();
        inventory map_inv;
        map_inv.form_from_map( g->u.bub_pos(), radius, &g->u );
        map_inv.add_items( g->u.get_inv(), true );
        map_inv.add_item( g->u.primary_weapon(), true );
        map_inv.add_items( g->u.worn, true );
        map_inv.edit_all_items( [&]( item & e )
        {
            auto params = state.lua.create_table();
            params["item"] = &e;
            sol::protected_function_result res = fn( params );

            check_func_result( res );
        } );
    } );

    luna::set_fx( lib, "get_option", []( std::string name ) -> std::string {
        return get_option<std::string>( name );
    } );

    luna::set_fx( lib, "get_option_bool", []( std::string name ) -> bool {
        return get_option<bool>( name );
    } );

    luna::set_fx( lib, "get_option_int", []( std::string name ) -> int {
        return get_option<int>( name );
    } );

    luna::set_fx( lib, "get_option_float", []( std::string name ) -> float {
        return get_option<float>( name );
    } );

    DOC( "Days by which monster evolution is ahead of the calendar. Saved with the world." );
    luna::set_fx( lib, "get_evolution_day_offset", &monster_evolution::day_offset );
    DOC( "Moves monster evolution ahead (positive) or behind (negative) the calendar. Replaces the previous value and is clamped to 3650 days either way. Changes monster upgrades and the time limits of monster groups, not `age_grow`. A monster that is already loaded reacts when it is next loaded." );
    luna::set_fx( lib, "set_evolution_day_offset", &monster_evolution::set_day_offset );
    DOC( "Current day of the evolution clock: the calendar day plus the offset. Comparable with `Monster:get_upgrade_time`." );
    luna::set_fx( lib, "get_evolution_day", &monster_evolution::today );

    reg_game_api_creature_queries( lib );
    reg_game_api_devices( lib );
    reg_game_api_world_helpers( lib );
    reg_game_api_tile_use( lib );
    device_bindings::reg_game_api( lib );
    item_uses_clothes::reg_game_api( lib );
    reg_game_api_machines( lib );
    reg_game_api_examine_stations( lib );
    item_uses_map::reg_game_api( lib );

    luna::finalize_lib( lib );
}
