#include "world.h"
#include "engine_client/world_profile.h"
#include "map/unread_land.h"
#include "utils/mapsharing.h"
#include "utils/string_id.h"

#include "avatar.h"
#include "cata_utility.h"
#include "catacharset.h"
#include "catalua_serde.h"
#include "debug.h"
#include "dimension_info.h"
#include "engine_client/calculation.h"
#include "event/records_store.h"
#include "utils/file_name_limit.h"
#include "filesystem.h"
#include "game.h"
#include "map/mapbuffer.h"
#include "map/mapbuffer_registry.h"
#include "mod_manager.h"
#include "morale_store.h"
#include "output.h"
#include "overmap/overmap_notes.h"
#include "overmap/overmap_store.h"
#include "overmap/overmapbuffer_registry.h"
#include "utils/path_info.h"
#include "utils/string_utils.h"
#include "utils/unread_files.h"
#include "world_news.h"
#include "worldfactory.h"
#include "utils/memory_stream.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <iterator>
#include <map>
#include <nlohmann/json.hpp>
#include <mutex>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <utility>
#include <vector>

#define dbg(x) DebugLogFL((x),DC::Main)

namespace
{
using nlohmann::json;

/// The world that exp-server has open. It has one at a time, and only tests make more.
auto opened_world = static_cast<const world *>( nullptr );
/// Its number. Every request repeats it, so that a late one cannot reach the next world.
auto opened_number = uint64_t {0};
/// Monotonic across every world::open() in this process, including after fork() + reopen().
auto opened_epoch = std::atomic<std::uint64_t> {0};

/// The server can have another current folder than this program.
auto whole_path( const std::string &path ) -> std::string
{
    const auto text = std::u8string( path.begin(), path.end() );
    const auto whole = std::filesystem::absolute( std::filesystem::path( text ) ).u8string();
    return std::string( whole.begin(), whole.end() );
}

/// JSON has no way to write a path that is not UTF-8, which Linux allows. That one goes as bytes.
auto path_parameter( const std::string &path ) -> json
{
    const auto whole = json( whole_path( path ) );
    try {
        whole.dump();
        return whole;
    } catch( const json::type_error & ) {
        const auto &text = whole.get_ref<const std::string &>();
        return std::vector<uint8_t>( text.begin(), text.end() );
    }
}

/// Ask the server, which alone reads and writes the save folder. Throws what went wrong. The answer
/// can hold something for tell_news().
auto ask_silently( const std::string &method, const json &params,
                   const std::optional<std::string_view> document = std::nullopt ) -> calculation::world_answer
{
    auto answer = calculation::ask_world( method, params, document );
    if( !answer ) {
        throw std::runtime_error( answer.error() );
    }
    return std::move( *answer );
}

/// What the server has to tell the player about a world. It sends each thing once. An older server
/// sends no notices.
/// This can show a popup, which draws the game, so do not hold a lock.
auto tell_news( const json &result ) -> void
{
    if( const auto notices = result.find( "notices" ); notices != result.end() ) {
        std::ranges::for_each( *notices, []( const json & notice ) {
            calculation::tell_player( notice.get<std::string>() );
        } );
    }
    if( const auto path = result.find( "set_aside" ); path != result.end() ) {
        calculation::tell_player( string_format(
                                      _( "Something else changed the world after its last save, so that save was not used.  It is kept in:\n%s" ),
                                      path->get<std::string>() ) );
    }
    if( const auto repaired = result.find( "repaired" ); repaired != result.end() ) {
        std::ranges::for_each( *repaired, []( const json & one ) {
            calculation::tell_player( world_news::repair_text( one ) );
        } );
    }
}

auto ask( const std::string &method, const json &params,
          const std::optional<std::string_view> document = std::nullopt ) -> calculation::world_answer
{
    auto answer = ask_silently( method, params, document );
    tell_news( answer.result );
    return answer;
}

/// Files that a game must not go on without. The others have settings, or a log to read.
auto is_needed( const std::string &file ) -> bool
{
    return file.ends_with( ".gsav" ) || file.ends_with( ".sav" ) || file == "lua_state.json" ||
           file == "mods.json";
}

/// Throws if the text is cut off or damaged.
auto check_json( std::istream &in, const std::string &file ) -> void
{
    if( file == "lua_state.json" ) {
        auto text = memory_istream( cata::without_bare_numbers( std::string(
                                        std::istreambuf_iterator<char>( in ), {} ) ) );
        JsonIn( text, file ).skip_value();
        return;
    }
    if( in.peek() == '#' ) {
        auto version = std::string{};
        std::getline( in, version );
    }
    JsonIn( in, file ).skip_value();
}

/// The file with the data of the dimension that a character is in. Old saves do not name it.
auto dimension_file_of( std::istream &save ) -> std::optional<std::string>
{
    save.clear();
    save.seekg( 0 );
    if( save.peek() == '#' ) {
        auto version = std::string{};
        std::getline( save, version );
    }
    auto json = JsonIn( save );
    const auto data = json.get_object();
    data.allow_omitted_members();
    if( !data.has_string( "current_dimension_id" ) ) {
        return std::nullopt;
    }
    return dimension_data_file( dimension_id( data.get_string( "current_dimension_id" ) ) );
}

auto what_to_do_with_unread() -> std::string
{
    return _( "Close other programs that use the world, and load again.  Put a good copy in the place of a damaged file, or move it away to go on without it." );
}

/// Checks of mods run without the server. They make worlds, but never save a game.
auto has_server() -> bool { return calculation::configured_server().port != 0; }

auto create_database( const WORLDINFO &info ) -> void
{
    if( has_server() && info.world_save_format == save_format::V2_COMPRESSED_SQLITE3 ) {
        // open() holds its lock here, so no message may open.
        ask_silently( "world.create", {{ "folder", path_parameter( info.folder_path() ) }} );
    }
}

} // namespace

auto world_news::repair_text( const json &repaired ) -> std::string
{
    // At most five names of each kind fit on a small screen.
    const auto listed = []( const std::string & title, std::vector<std::string> names ) {
        if( names.empty() ) {
            return std::string{};
        }
        const auto count = names.size();
        names.resize( std::min<size_t>( count, 5 ) );
        return string_format( "\n\n%s: %d\n%s", title, count, join( names, "\n" ) );
    };
    const auto &lost = repaired.at( "lost" );
    const auto unnamed = repaired.at( "lost_unnamed" ).get<bool>() ?
                         _( "\n\nMore parts may be lost whose names could not be read." ) : "";
    // An overmap is "o.X.Y", in another dimension "dimensions/<name>/o.X.Y".
    const auto land = std::ranges::any_of( lost, []( const json & name ) {
        const auto &path = name.get_ref<const std::string &>();
        return path.substr( path.rfind( '/' ) + 1 ).starts_with( "o." );
    } ) ? _( "\n\nThe land of a lost overmap is made anew when you come near it.  Its explored map is kept and shows again then." )
    : "";
    return string_format(
               _( "Damaged save file repaired:\n%1$s\n\nThe damaged file is kept in:\n%2$s" ),
               repaired.at( "file" ).get<std::string>(), repaired.at( "kept" ).get<std::string>() )
           + listed( _( "Lost parts" ), lost ) + unnamed
           + listed( _( "Parts that may be out of date" ), repaired.at( "uncertain" ) )
           + land;
}

auto engine_client::define_worlds() -> void
{
    if( !has_server() || !world_generator || calculation::configured_server().generation == 0 ) {
        return;
    }
    // A popup while answering the greeting would wait for input from the same client.
    try {
        const auto sources = json{
            { "mods", path_parameter( PATH_INFO::moddir() ) },
            { "user_mods", path_parameter( PATH_INFO::user_moddir() ) },
            { "replacements", path_parameter( PATH_INFO::mods_replacements() ) },
            { "default_mods", path_parameter( PATH_INFO::mods_dev_default() ) },
            { "user_default_mods", path_parameter( PATH_INFO::mods_user_default() ) }
        };
        auto mods = json::object();
        for( const auto &mod : world_generator->get_mod_manager().all_mods() ) {
            mods[mod.str()] = { mod->name(), mod->description() };
        }
        const auto facts = json{
            { "saves", path_parameter( PATH_INFO::savedir() ) },
            { "last", path_parameter( PATH_INFO::lastworld() ) },
            { "sources", sources }, { "options", world_options() }, { "mods", std::move( mods ) },
            { "player", MAP_SHARING::isSharing() ? json( MAP_SHARING::getUsername() ) : json( nullptr ) }
        };
        ask_silently( "worlds.define", facts );
    } catch( const std::exception &error ) {
        DebugLog( DL::Error, DC::Main ) << "Could not register worlds: " << error.what();
    }
}

auto recover_worlds( const std::string &saves ) -> void
{
    if( !has_server() || !dir_exist( saves ) ) {
        return;
    }
    try {
        ask( "world.recover", {{ "saves", path_parameter( saves ) }} );
    } catch( const std::exception &err ) {
        // The other worlds are still good.
        calculation::tell_player( string_format(
                                      _( "A world that was being converted could not be repaired in\n%1$s\n\n%2$s" ),
                                      whole_path( saves ), err.what() ) );
    }
}

auto convert_world( const std::string &folder, const std::string &backup ) -> std::string
{
    const auto answer = ask( "world.convert", {{ "folder", path_parameter( folder ) },
        { "backup", path_parameter( backup ) }
    } );
    const auto &name = answer.result.at( "backup_name" );
    if( name.is_array() ) {
        const auto bytes = name.get<std::vector<uint8_t>>();
        return std::string( bytes.begin(), bytes.end() );
    }
    return name.get<std::string>();
}

save_t::save_t( const std::string &name ): name( name ) {}

std::string save_t::decoded_name() const
{
    return name;
}

std::string save_t::base_path() const
{
    return base64_encode( name );
}

save_t save_t::from_save_id( const std::string &save_id )
{
    return save_t( save_id );
}

save_t save_t::from_base_path( const std::string &base_path )
{
    return save_t( base64_decode( base_path ) );
}

std::string WORLDINFO::folder_path() const
{
    return PATH_INFO::savedir() + world_name;
}

WORLDINFO::WORLDINFO() : WORLDINFO( world_generator->get_next_valid_worldname() ) {}

WORLDINFO::WORLDINFO( const std::string &name ) : world_name( name )
{
    WORLD_OPTIONS = get_options().get_world_defaults();
    world_save_format = save_format::V2_COMPRESSED_SQLITE3;

    world_saves.clear();
    active_mod_order = world_generator->get_mod_manager().get_default_mods();
}

void WORLDINFO::COPY_WORLD( const WORLDINFO *world_to_copy )
{
    world_name = world_to_copy->world_name + "_copy";
    WORLD_OPTIONS = world_to_copy->WORLD_OPTIONS;
    world_save_format = world_to_copy->world_save_format;
    active_mod_order = world_to_copy->active_mod_order;
}

bool WORLDINFO::save_exists( const save_t &name ) const
{
    return std::ranges::contains( world_saves, name );
}

void WORLDINFO::add_save( const save_t &name )
{
    if( !save_exists( name ) ) {
        world_saves.push_back( name );
    }
}

void WORLDINFO::load_options( JsonIn &jsin )
{
    auto &opts = get_options();

    jsin.start_array();
    while( !jsin.end_array() ) {
        JsonObject jo = jsin.get_object();
        jo.allow_omitted_members();
        const std::string name = opts.migrateOptionName( jo.get_string( "name" ) );
        const std::string value = opts.migrateOptionValue( jo.get_string( "name" ),
                                  jo.get_string( "value" ) );

        if( opts.has_option( name ) && opts.get_option( name ).getPage() == "world_default" ) {
            WORLD_OPTIONS[ name ].setValue( value );
        }
    }
}

bool WORLDINFO::load_options()
{
    WORLD_OPTIONS = get_options().get_world_defaults();

    using namespace std::placeholders;
    const auto path = folder_path() + "/" + PATH_INFO::worldoptions();
    if( read_from_file_json( path, [&]( JsonIn & jsin ) {
    load_options( jsin );
    }, true ) ) {
        return true;
    }
    WORLD_OPTIONS = get_options().get_world_defaults();
    // What the player chose is unknown, so the end of the world asks.
    WORLD_OPTIONS["WORLD_END"].setValue( "query" );
    return false;
}

bool WORLDINFO::save( const bool is_conversion ) const
{
    if( !assure_dir_exist( folder_path() ) ) {
        DebugLog( DL::Error, DC::Main ) << "Unable to create or open world[" << world_name
                                        << "] directory for saving";
        return false;
    }

    if( !is_conversion ) {
        const auto savefile = folder_path() + "/" + PATH_INFO::worldoptions();
        if( has_server() ) {
            // The server merges these options with entries from mods that are no longer installed.
            auto values = json::object();
            for( const auto &[id, option] : WORLD_OPTIONS ) {
                if( !option.getDefaultText().empty() ) {
                    values[id] = option.getValue( true );
                }
            }
            try {
                keep_unread_file( savefile );
                const auto answer = ask( "world.save_options", {
                    { "folder", path_parameter( folder_path() ) }, { "options", std::move( values ) },
                    { "definitions", engine_client::world_options() }
                } );
                if( const auto &kept = answer.result.at( "kept" ); kept.is_string() ) {
                    calculation::tell_player( string_format(
                                                  _( "The damaged world options file is kept in:\n%s" ), kept.get<std::string>() ) );
                }
            } catch( const std::exception &err ) {
                calculation::tell_player( string_format( _( "Could not save world options: %s" ), err.what() ) );
                return false;
            }
        } else {
            // Offline mod checks only create temporary worlds.
            if( file_exist( savefile ) ) {
                DebugLog( DL::Error, DC::Main ) << "Saving existing world options requires exp-server";
                return false;
            }
            auto initial = json::array();
            for( const auto &[id, option] : WORLD_OPTIONS ) {
                if( !option.getDefaultText().empty() ) {
                    initial.push_back( { { "name", id }, { "value", option.getValue( true ) },
                        { "info", option.getTooltip() }, { "default", option.getDefaultText( false ) } } );
                }
            }
            if( !write_to_file( savefile, [&]( std::ostream & out ) {
            out << initial.dump();
            }, _( "world data" ) ) ) {
                return false;
            }
        }
    }

    const auto mods = folder_path() + "/mods.json";
    if( !file_exist( mods ) && !mod_management::save_mod_list( active_mod_order, mods ) ) {
        return false;
    }

    // A blank map.sqlite3 remembers the choice of the format for a new world.
    create_database( *this );
    return true;
}

void load_world_option( const JsonObject &jo )
{
    auto arr = jo.get_array( "options" );
    if( arr.empty() ) {
        jo.throw_error( "no options specified", "options" );
    }
    for( const std::string line : arr ) {
        get_options().get_option( line ).setValue( "true" );
    }
}

//load external option from json
void load_external_option( const JsonObject &jo )
{
    auto name = jo.get_string( "name" );
    auto stype = jo.get_string( "stype" );
    options_manager &opts = get_options();
    if( !opts.has_option( name ) ) {
        auto sinfo = jo.get_string( "info" );
        opts.add_external( name, "external_options", stype, sinfo, sinfo );
    }
    auto &opt = opts.external_overrides.try_emplace( name, opts.get_option( name ) ).first->second;
    if( stype == "float" ) {
        opt.setValue( static_cast<float>( jo.get_float( "value" ) ) );
    } else if( stype == "int" ) {
        opt.setValue( jo.get_int( "value" ) );
    } else if( stype == "bool" ) {
        if( jo.get_bool( "value" ) ) {
            opt.setValue( "true" );
        } else {
            opt.setValue( "false" );
        }
    } else if( stype == "string" ) {
        opt.setValue( jo.get_string( "value" ) );
    } else {
        jo.throw_error( "Unknown or unsupported stype for external option", "stype" );
    }
    // Just visit this member if it exists
    if( jo.has_member( "info" ) ) {
        jo.get_string( "info" );
    }
}

namespace
{

/// The name of a document of the save folder. The server knows where the format of the world has it.
auto square_name( const std::string &dim_id, const tripoint_abs_omt &p ) -> json
{
    return {{ "kind", "square" }, { "dimension", dim_id }, { "at", { p.x(), p.y(), p.z() } }};
}

auto overmap_name( const std::string &dim_id, const point_abs_om &p ) -> json
{
    return {{ "kind", "overmap" }, { "dimension", dim_id }, { "at", { p.x(), p.y() } }};
}

auto player_path() -> std::string { return base64_encode( g->u.get_save_id() ); }

auto seen_name( const std::string &dim_id, const point_abs_om &p ) -> json
{
    return {
        { "kind", "seen" }, { "player", player_path() }, { "dimension", dim_id },
        { "at", { p.x(), p.y() } }
    };
}

auto memory_name( const std::string &dim_id, const tripoint_abs_mmr &p ) -> json
{
    return {
        { "kind", "memory" }, { "player", player_path() }, { "dimension", dim_id },
        { "at", { p.x(), p.y(), p.z() } }
    };
}

auto file_name( const std::string &path ) -> json { return {{ "kind", "file" }, { "path", path }}; }

auto json_reader( const json &name,
                  file_read_json_fn reader ) -> std::function < auto( std::istream & ) -> void >
{
    return [ = ]( std::istream & fin ) {
        auto jsin = JsonIn( fin, name.dump() );
        reader( jsin );
    };
}

auto now_in_ms() -> int64_t
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch() ).count();
}

} // namespace

world::world( WORLDINFO *info )
    : info( info )
{
    if( !assure_dir_exist( info->folder_path() ) ) {
        dbg( DL::Error ) << "Unable to create or open world directory structure: " << info->folder_path();
    }
    if( has_server() ) {
        open( true );
    }
}

world::~world()
{
    // The program ends without exit_handler(). The server closes the world after it.
    if( !calculation::can_ask() ) {
        return;
    }
    if( save_tx_start_ts != 0 ) {
        dbg( DL::Error ) << "Save transaction was not committed before world destruction";
    }
    if( opened_world != this ) {
        return;
    }
    overmap_notes::forget_viewer( *this );
    opened_world = nullptr;
    try {
        ask( "world.close", {{ "world", opened_number }} );
    } catch( const std::exception &err ) {
        // The server closes it at the latest when this program ends.
        dbg( DL::Error ) << "Unable to close world " << info->folder_path() << ": " << err.what();
    }
}

auto world::open( const bool again ) const -> uint64_t
{
    // The threads that load the map ask too, and only one of them may open the world.
    static auto opening = std::mutex{};
    auto lock = std::unique_lock( opening );
    if( !again && opened_world == this ) {
        return opened_number;
    }
    opened_world = nullptr;
    create_database( *info );
    const auto opened = ask_silently( "world.open", {{ "folder", path_parameter( info->folder_path() ) }} );
    const auto number = opened.result.at( "world" ).get<uint64_t>();
    opened_number = number;
    opened_epoch.fetch_add( 1, std::memory_order_acq_rel );
    if( saves_allowed ) {
        ask_silently( "world.loaded", {{ "world", number }} );
    }
    opened_world = this;
    lock.unlock();
    // The server starts again at the last save.
    overmap_notes::forget_changed();
    overmap_store::forget_world();
    tell_news( opened.result );
    return number;
}

auto world::request( const std::string &method, json params,
                     const std::optional<std::string_view> document ) const -> calculation::world_answer
{
    params["world"] = open( false );
    return ask( method, params, document );
}

auto world::reopen() -> void
{
    saves_allowed = false;
    lost_file.clear();
    open( true );
}

auto world::allow_saves() -> void
{
    request( "world.loaded", json::object() );
    saves_allowed = true;
}

void world::release_player_db()
{
    morale_store::discard();
    request( "world.release_player", {{ "player", player_path() }} );
    // The server dropped what this character had not saved, and what it had read.
    overmap_notes::forget_changed();
    records_store::forget();
}

auto world::rename_player( const std::string &from, const std::string &to ) -> bool
{
    if( !file_name_limit::character_accepted( to, info->folder_path() ) ) {
        return false;
    }
    const auto old_name = base64_encode( from );
    const auto new_name = base64_encode( to );
    try {
        request( "world.rename_player", {{ "from", old_name }, { "to", new_name }} );
        overmap_notes::rename_character( old_name, new_name );
        morale_store::rename( old_name, new_name );
        records_store::rename( old_name, new_name );
        return true;
    } catch( const std::exception &err ) {
        popup( _( "The save file could not be renamed: %s" ), err.what() );
        return false;
    }
}

auto overmap_store::session() -> std::optional<std::uint64_t>
{
    if( !opened_world || !g || !world_generator || g->get_active_world() != opened_world ||
        g->has_gametype() || !has_server() || !calculation::can_ask() ) {
        return std::nullopt;
    }
    return opened_epoch.load( std::memory_order_acquire );
}

void world::start_save_tx()
{
    if( is_save_tx_active() ) {
        throw std::runtime_error( "Attempted to start a save transaction while one was already in progress" );
    }
    if( opened_world == this ) {
        records_store::begin_save();
    }
    // Every save starts here: the player's, the one of travel and the one of a death.
    if( unread_land::stands_on() ) {
        throw std::runtime_error( unread_land::why_no_save() );
    }
    if( opened_world == this ) {
        overmap_store::flush_all();
        morale_store::flush();
    }
    save_number = request( "world.begin", json::object() ).result.at( "save" ).get<uint64_t>();
    save_tx_start_ts = now_in_ms();
}

int64_t world::commit_save_tx()
{
    if( !is_save_tx_active() ) {
        throw std::runtime_error( "Attempted to commit a save transaction while none was in progress" );
    }
    // A square can fail while the save is open.
    if( unread_land::stands_on() ) {
        rollback_save_tx();
        throw std::runtime_error( unread_land::why_no_save() );
    }
    auto packed = json{};
    try {
        // The changed overmaps are those of the open world.
        if( opened_world == this ) {
            overmap_notes::complete_save( *this );
        }
        packed = request( "world.commit", {{ "save", save_number }} ).result.value( "packed", json{} );
    } catch( ... ) {
        rollback_save_tx();
        throw;
    }
    if( opened_world == this ) {
        records_store::finish_save( true );
    }
    const auto duration = now_in_ms() - save_tx_start_ts;
    save_tx_start_ts = 0;
    overmap_store::finish_save();
    if( packed.is_string() ) {
        calculation::tell_player( string_format(
                                      _( "The game is saved, but not all of the save is in its place yet.  The next save tries again.  Until then, do not move or change this folder:\n%1$s\n\n%2$s" ),
                                      whole_path( info->folder_path() ), packed.get<std::string>() ) );
    }
    return duration;
}

auto world::rollback_save_tx() -> void
{
    if( !is_save_tx_active() ) {
        return;
    }
    try {
        request( "world.abort", json::object() );
    } catch( const std::exception &err ) {
        // The next save cannot start before the server gave this one up.
        dbg( DL::Error ) << "Unable to abandon a save: " << err.what();
    }
    if( opened_world == this ) {
        records_store::finish_save( false );
    }
    save_tx_start_ts = 0;
    overmap_store::finish_save();
}

auto world::exists( const json &name ) const -> bool
{
    return request( "world.exists", {{ "name", name }} ).result.at( "found" ).get<bool>();
}

auto world::read( const json &name, file_read_fn reader ) const -> bool
{
    const auto is_file = name.at( "kind" ) == "file";
    const auto path = is_file ? name.at( "path" ).get<std::string>() : std::string{};
    auto is_held = true;
    try {
        auto answer = request( "world.read", {{ "name", name }} );
        is_held = false;
        return answer.result.at( "found" ).get<bool>() && parse( name, std::move( answer ), reader );
    } catch( const calculation::world_in_use & ) {
        throw;
    } catch( const std::exception &err ) {
        if( is_file && !saves_allowed && ( is_held || is_needed( path ) ) ) {
            lost_file = whole_path( info->folder_path() + "/" + path ) + "\n" + err.what();
        }
        if( is_file && is_held ) {
            // Another program can have the file. The next save replaces it only beside a copy, or fails.
            keep_unreadable( path );
        }
        throw;
    }
}

auto world::parse( const json &name, calculation::world_answer answer,
                   file_read_fn reader ) const -> bool
{
    auto contents = memory_istream( std::move( answer.document ) );
    try {
        if( answer.result.contains( "damaged" ) ) {
            throw std::runtime_error( answer.result.at( "damaged" ).get<std::string>() );
        }
        reader( contents );
        return true;
    } catch( const std::exception &err ) {
        // The next save may replace it. The server keeps a copy of the damaged one.
        request( "world.unreadable", {{ "name", name }} );
        const auto kind = name.at( "kind" ).get<std::string>();
        if( kind == "memory" ||
            ( kind == "seen" && info->world_save_format != save_format::V1 ) ) {
            // A message here would send the client a map, which reads the same document again.
            throw damaged_document( err.what() );
        }
        // The game can ask for a square in the middle of a turn, so it makes new land.
        if( kind != "square" &&
            ( kind == "file" || info->world_save_format != save_format::V1 ) ) {
            throw;
        }
        calculation::tell_error( "Failed to read " + name.dump() + ": " + err.what() );
        return false;
    }
}

auto world::read_json( const json &name, file_read_json_fn reader ) const -> bool
{
    return read( name, json_reader( name, reader ) );
}

auto world::write( const json &name, file_write_fn writer ) const -> bool
{
    auto contents = std::ostringstream{};
    writer( contents );
    const auto save = is_save_tx_active() ? json( save_number ) : json{};
    request( "world.put", {{ "save", save }, { "name", name }}, contents.view() );
    return true;
}

bool world::read_map_omt( const std::string &dim_id, const tripoint_abs_omt &omt_addr,
                          file_read_json_fn reader ) const
{
    return read_json( square_name( dim_id, omt_addr ), reader );
}

bool world::write_map_omt( const std::string &dim_id, const tripoint_abs_omt &omt_addr,
                           file_write_fn writer ) const
{
    return write( square_name( dim_id, omt_addr ), writer );
}

auto world::borrow_map_omt( const std::string &dim_id, const tripoint_abs_omt &omt_addr,
                            file_read_json_fn reader ) const -> bool
{
    const auto name = square_name( dim_id, omt_addr );
    auto answer = request( "world.lend", {{ "dimension", dim_id }, { "at", name.at( "at" ) }} );
    // Never "missing": the square would be made anew over the saved one.
    if( answer.result.at( "loan" ) == "lent" ) {
        throw std::runtime_error( "the map square " + omt_addr.to_string() + " is lent already" );
    }
    return answer.result.at( "loan" ) == "given" &&
           parse( name, std::move( answer ), json_reader( name, reader ) );
}

auto world::made_map_omts( const std::string &dim_id,
                           const point_abs_om &om_addr ) const -> std::string
{
    const auto answer = request( "world.squares", {
        { "dimension", dim_id }, { "overmap", { om_addr.x(), om_addr.y() } }
    } );
    return answer.result.at( "squares" ).get<std::string>();
}

auto world::give_back_map_omt( const std::string &dim_id, const tripoint_abs_omt &omt_addr,
                               file_write_fn writer ) const -> void
{
    auto contents = std::ostringstream{};
    if( writer ) {
        writer( contents );
    }
    request( "world.give_back", {
        { "dimension", dim_id }, { "at", { omt_addr.x(), omt_addr.y(), omt_addr.z() } },
        { "changed", static_cast<bool>( writer ) }
    }, writer ? std::optional( contents.view() ) : std::nullopt );
}

auto world::forget_map_omts( const std::string &dim_id ) const -> void
{
    // The main menu clears the map also after the world was closed.
    if( opened_world == this ) {
        request( "world.forget", {{ "dimension", dim_id }} );
    }
}

bool world::overmap_exists( const std::string &dim_id, const point_abs_om &p ) const
{
    return exists( overmap_name( dim_id, p ) );
}

bool world::read_overmap( const std::string &dim_id, const point_abs_om &p,
                          file_read_fn reader ) const
{
    return read( overmap_name( dim_id, p ), reader );
}

bool world::read_overmap_player_visibility( const std::string &dim_id, const point_abs_om &p,
        file_read_fn reader )
{
    return read( seen_name( dim_id, p ), reader );
}

bool world::write_overmap( const std::string &dim_id, const point_abs_om &p,
                           file_write_fn writer ) const
{
    return write( overmap_name( dim_id, p ), writer );
}

bool world::write_overmap_player_visibility( const std::string &dim_id, const point_abs_om &p,
        file_write_fn writer )
{
    return write( seen_name( dim_id, p ), writer );
}

bool world::read_player_mm_omt( const std::string &dim_id, const tripoint_abs_mmr &p,
                                file_read_json_fn reader )
{
    return read_json( memory_name( dim_id, p ), reader );
}

auto world::write_player_mm_omt( const std::string &dim_id, const tripoint_abs_mmr &p,
                                 file_write_fn writer ) -> bool
{
    return write( memory_name( dim_id, p ), writer );
}

// The overloads without a dimension use the active one. Do not call them from background threads.

bool world::overmap_exists( const point_abs_om &p ) const
{
    return overmap_exists( g_active_dimension_id.str(), p );
}

bool world::read_player_mm_omt( const tripoint_abs_mmr &p, file_read_json_fn reader )
{
    return read_player_mm_omt( g_active_dimension_id.str(), p, reader );
}

bool world::write_player_mm_omt( const tripoint_abs_mmr &p, file_write_fn writer )
{
    return write_player_mm_omt( g_active_dimension_id.str(), p, writer );
}
bool world::player_file_exist( const std::string &path )
{
    return file_exist( player_path() + path );
}

bool world::write_to_player_file( const std::string &path, file_write_fn writer,
                                  const char *fail_message )
{
    return write_to_file( player_path() + path, writer, fail_message );
}

bool world::read_from_player_file( const std::string &path, file_read_fn reader,
                                   bool optional )
{
    return read_from_file( player_path() + path, reader, optional );
}

bool world::read_from_player_file_json( const std::string &path, file_read_json_fn reader,
                                        bool optional )
{
    return read_from_file_json( player_path() + path, reader, optional );
}

auto world::file_exist( const std::string &path ) const -> bool
{
    try {
        return exists( file_name( path ) );
    } catch( const calculation::world_in_use & ) {
        throw;
    } catch( const std::exception &err ) {
        // The server reads the file to find it, and only one that is there can refuse that.
        dbg( DL::Warn ) << "Unable to read " << path << ": " << err.what();
        return true;
    }
}

auto world::ready_to_load( const std::string &save_id ) const -> bool
{
    lost_file.clear();
    const auto folder = info->folder_path();
    const auto own = base64_encode( save_id ) + ".";
    const auto own_diary = base64_encode( save_id + "_diary" ) + ".json";
    auto problems = std::string{};
    // A new character starts in the main dimension.
    auto own_dimension = save_id.empty() ?
                         std::optional( dimension_data_file( dimension_id() ) ) : std::nullopt;
    auto damaged_dimensions = std::map<std::string, std::string> {};
    auto files = std::vector<std::string> {};
    for( const auto &path : get_files_from_path( "", folder, false ) ) {
        const auto file = path.substr( path.rfind( '/' ) + 1 );
        const auto endings = { ".gsav", ".json", ".jsonl", ".sav", ".log", ".shortcuts" };
        // The files of other characters start with # as well.
        if( ( file.starts_with( '#' ) && !file.starts_with( own ) && file != own_diary ) ||
        std::ranges::none_of( endings, [&]( const char *ending ) { return file.ends_with( ending ); } ) ||
        !::file_exist( path ) ) {
            continue;
        }
        auto was_read = false;
        try {
            read( file_name( file ), [&]( std::istream & in ) {
                was_read = true;
                if( is_needed( file ) ) {
                    check_json( in, file );
                }
                if( file == own + "sav" ) {
                    own_dimension = dimension_file_of( in );
                }
            } );
        } catch( const calculation::world_in_use & ) {
            throw;
        } catch( const std::exception &err ) {
            const auto problem = "\n\n" + whole_path( path ) + "\n" + err.what();
            if( was_read && file.starts_with( "dimension_data" ) ) {
                damaged_dimensions.emplace( file, problem );
            } else {
                problems += problem;
                files.push_back( whole_path( path ) );
            }
        }
    }
    for( const auto &[file, problem] : damaged_dimensions ) {
        // A journey to another dimension tells about its file, and goes on beside a copy.
        if( !own_dimension || file == *own_dimension ) {
            problems += problem;
            files.push_back( whole_path( folder + "/" + file ) );
        }
    }
    // What was read here says nothing about the load itself.
    lost_file.clear();
    if( problems.empty() ) {
        // The menu reads these two when it lists the worlds, and they can be readable only now.
        const auto mods = folder + "/mods.json";
        if( is_unread_file( mods ) ) {
            world_generator->get_mod_manager().load_mods_list( info );
        }
        if( is_unread_file( folder + "/" + PATH_INFO::worldoptions() ) ) {
            info->load_options();
        }
        if( !is_unread_file( mods ) ) {
            return true;
        }
        problems = "\n\n" + whole_path( mods );
        files.push_back( whole_path( mods ) );
    }
    tell_why_not_loaded( string_format(
                             _( "The game is not loaded, because it would go on without what these files have:%s\n\n%s  The mods of a world can also be chosen again in the menu of the world." ),
                             problems, what_to_do_with_unread() ), files );
    return false;
}

auto world::loaded_whole() const -> bool
{
    if( lost_file.empty() ) {
        return true;
    }
    tell_why_not_loaded( string_format(
                             _( "The game is not loaded, because it would go on without what this file has:\n\n%s\n\nNothing was saved.  %s" ),
                             lost_file, what_to_do_with_unread() ), { lost_file.substr( 0, lost_file.find( '\n' ) ) } );
    return false;
}

bool world::write_to_file( const std::string &path, file_write_fn writer,
                           const char *fail_message ) const
{
    try {
        return write( file_name( path ), writer );
    } catch( const std::exception &err ) {
        const auto whole = info->folder_path() + "/" + path;
        if( fail_message == nullptr ) {
            std::throw_with_nested( std::runtime_error( "file write failed: " + whole ) );
        }
        if( fail_message[0] != '\0' ) {
            popup( _( "Failed to write %1$s to \"%2$s\": %3$s" ), fail_message, whole, err.what() );
        }
        return false;
    }
}

bool world::read_from_file( const std::string &path, file_read_fn reader,
                            bool optional ) const
{
    try {
        const auto found = read( file_name( path ), reader );
        if( !found && !optional ) {
            throw std::runtime_error( "opening file failed" );
        }
        return found;
    } catch( const std::exception &err ) {
        debugmsg( _( "Failed to read from \"%1$s\": %2$s" ), info->folder_path() + "/" + path, err.what() );
        return false;
    }
}

auto world::keep_unreadable( const std::string &path ) const -> void
{
    request( "world.unreadable", {{ "name", file_name( path ) }} );
}

bool world::read_from_file_json( const std::string &path, file_read_json_fn reader,
                                 bool optional ) const
{
    return read_from_file( path, [&]( std::istream & fin ) {
        JsonIn jsin( fin, path );
        reader( jsin );
        check_read_to_end( fin, path );
    }, optional );
}

auto world::has_dimension_data( const std::string &dim_id ) -> bool
{
    return request( "world.has_dimension", {{ "dimension", dim_id }} ).result.at( "found" ).get<bool>();
}

auto world::delete_dimension_data( const std::string &dim_id ) -> bool
{
    try {
        request( "world.delete_dimension", {{ "dimension", dim_id }} );
        overmap_notes::forget_changed( dimension_id( dim_id ) );
        return true;
    } catch( const std::exception &err ) {
        dbg( DL::Warn ) << "Unable to delete the dimension " << dim_id << ": " << err.what();
        return false;
    }
}
