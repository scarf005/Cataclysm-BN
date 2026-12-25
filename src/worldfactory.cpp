#include "worldfactory.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <ranges>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "cata_utility.h"
#include "catacharset.h"
#include "color.h"
#include "cursesdef.h"
#include "debug.h"
#include "engine_client/engine_client_component.h"
#include "enums.h"
#include "utils/file_name_limit.h"
#include "filesystem.h"
#include "fstream_utils.h"
#include "game.h"
#include "ime.h"
#include "input.h"
#include "json.h"
#include "map/submap_load_manager.h"
#include "mod_manager.h"
#include "output.h"
#include "utils/path_info.h"
#include "math/point.h"
#include "utils/string_formatter.h"
#include "utils/string_id.h"
#include "string_input_popup.h"
#include "utils/string_utils.h"
#include "translations.h"
#include "name.h"

using namespace std::placeholders;

// single instance of world generator
std::unique_ptr<worldfactory> world_generator;

/**
  * Max utf-8 character worldname length.
  * 0 index is inclusive.
  */
static const int max_worldname_len = 32;

namespace
{
namespace ec = engine_client;

/// A world is named by its name, which is its folder.
auto world_row_id( const std::string &name ) -> std::string { return "world:" + name; }
/// A mod is named by its id, in either mod list.
auto mod_row_id( const mod_id &mod ) -> std::string { return "mod:" + mod.str(); }

/// What a mod list shows for a mod: its name and id, and the color that says whether it is
/// obsolete or missing.
struct mod_label {
    std::string text;
    nc_color color = c_white;
};

auto mod_label_of( const mod_id &mod ) -> mod_label
{
    const auto id_text = string_format( _( " [%s]" ), mod.str() );
    if( !mod.is_valid() ) {
        return { .text = _( "Missing" ) + id_text, .color = c_light_red };
    }
    const auto &info = *mod;
    if( info.obsolete ) {
        return { .text = remove_color_tags( info.name() + id_text ) + "*", .color = c_dark_gray };
    }
    return { .text = info.name() + id_text, .color = c_white };
}

/// The category heading a mod list shows over a mod.
auto mod_category_name( const mod_id &mod ) -> std::string
{
    return mod.is_valid() ? _( mod->category.second ) : _( "MISSING MODS" );
}

/// The rows of a mod list under the category headings it draws. A category the load order shows
/// twice gets a counted id the second time.
auto mod_rows( const std::vector<mod_id> &mods ) -> std::vector<ec::row>
{
    auto rows = std::vector<ec::row> {};
    auto seen = std::map<std::string, int> {};
    auto last_category = std::optional<std::string> {};
    auto heading = std::string{};
    for( const auto &mod : mods ) {
        const auto category = mod_category_name( mod );
        if( last_category != category ) {
            const auto key = mod.is_valid() ?
                             get_mod_list_categories()[mod->category.first].first : std::string{ "missing" };
            const auto count = seen[key]++;
            heading = "category:" + key + ( count == 0 ? std::string{} : "#" + std::to_string( count ) );
            rows.push_back( { .id = heading, .label = category, .selectable = false, .header = true } );
            last_category = category;
        }
        const auto label = mod_label_of( mod );
        rows.push_back( { .id = mod_row_id( mod ), .label = label.text, .color = string_from_color( label.color ), .parent_id = heading } );
    }
    return rows;
}

/// The tabs of world generation, which the native tab bar names.
} // namespace

auto worldgen_tabs( const size_t current, ec::component child ) -> ec::component
{
    constexpr auto ids = std::array{ "worldgen:mods", "worldgen:options", "worldgen:confirm" };
    const auto labels = std::array{ _( "World Mods" ), _( "World Options" ), _( "Finalize World" ) };
    auto tabs = std::vector<ec::tab_entry> {};
    for( auto index = size_t{ 0 }; index < ids.size(); ++index ) {
        tabs.push_back( { .id = ids[index], .label = labels[index], .selected = index == current } );
    }
    return ec::tabs( { .id = "worldgen:tabs", .tabs = std::move( tabs ), .child = std::move( child ) } );
}

worldfactory::worldfactory()
    : active_world( nullptr )
    , mman_ui( *mman )
{
    // prepare tab display order
    tabs.emplace_back( std::bind( &worldfactory::show_worldgen_tab_modselection, this, _1, _2 ) );
    tabs.emplace_back( std::bind( &worldfactory::show_worldgen_tab_options, this, _1, _2 ) );
    tabs.emplace_back( std::bind( &worldfactory::show_worldgen_tab_confirm, this, _1, _2 ) );
}

worldfactory::~worldfactory() = default;

WORLDINFO *worldfactory::add_world( std::unique_ptr<WORLDINFO> retworld )
{
    if( !retworld->save() ) {
        return nullptr;
    }
    return ( all_worlds[ retworld->world_name ] = std::move( retworld ) ).get();
}

WORLDINFO *worldfactory::make_new_world( const std::vector<mod_id> &mods )
{
    std::unique_ptr<WORLDINFO> retworld = std::make_unique<WORLDINFO>();
    retworld->active_mod_order = mods;
    return add_world( std::move( retworld ) );
}

WORLDINFO *worldfactory::make_new_world( bool show_prompt, const std::string &world_to_copy )
{
    // World to return after generating
    std::unique_ptr<WORLDINFO> retworld = std::make_unique<WORLDINFO>();

    if( !world_to_copy.empty() ) {
        retworld->COPY_WORLD( world_generator->get_world( world_to_copy ) );
    }

    if( show_prompt ) {
        int curtab = 0;

        const size_t numtabs = tabs.size();
        while( static_cast<size_t>( curtab ) < numtabs ) {
            curtab += tabs[curtab]( retworld.get(), []() -> bool {
                return query_yn( _( "Do you want to abort World Generation?" ) );
            } );
        }
        if( curtab < 0 ) {
            return nullptr;
        }
    }

    return add_world( std::move( retworld ) );
}

WORLDINFO *worldfactory::make_new_world( special_game_type special_type )
{
    std::string worldname;
    switch( special_type ) {
        case special_game_type::TUTORIAL:
            worldname = "TUTORIAL";
            break;
        case special_game_type::DEFENSE:
            worldname = "DEFENSE";
            break;
        default:
            return nullptr;
    }

    // Look through all worlds and see if a world named worldname already exists. If so, then just return it instead of
    // making a new world.
    if( has_world( worldname ) ) {
        return all_worlds[worldname].get();
    }

    std::unique_ptr<WORLDINFO> special_world = std::make_unique<WORLDINFO>();
    special_world->world_name = worldname;

    special_world->WORLD_OPTIONS["WORLD_END"].setValue( "delete" );

    if( !special_world->save() ) {
        return nullptr;
    }

    return ( all_worlds[worldname] = std::move( special_world ) ).get();
}

void worldfactory::set_active_world( WORLDINFO *new_world )
{
    DebugLog( DL::Info, DC::Main ) << "Setting active world to " << ( new_world ?
                                   new_world->folder_path() : "NULL" );

    // A start or a load that failed leaves workers that still read the world that closes here.
    submap_loader.discard_lazy_loads();

    if( new_world ) {
        get_options().set_world_options( &new_world->WORLD_OPTIONS );
        active_world = std::make_unique<world>( new_world );
    } else {
        get_options().set_world_options( nullptr );
        get_options().external_overrides.clear();
        active_world = nullptr;
    }
}

void worldfactory::init()
{
    load_last_world_info();

    std::vector<std::string> qualifiers;
    qualifiers.push_back( PATH_INFO::worldoptions() );
    qualifiers.push_back( SAVE_MASTER );

    all_worlds.clear();
    recover_worlds( PATH_INFO::savedir() );

    // get the master files. These determine the validity of a world
    // worlds exist by having an option file
    // create worlds
    for( const auto &world_dir : get_directories_with( qualifiers, PATH_INFO::savedir(), true ) ) {
        // get the save files
        // Match only the extension. A crash can leave "*.sav.<pid>.temp" files next to the saves.
        auto world_sav_files = get_files_from_path( SAVE_EXTENSION, world_dir, false, true );
        // split the save file names between the directory and the extension
        for( auto &world_sav_file : world_sav_files ) {
            size_t save_index = world_sav_file.find( SAVE_EXTENSION );
            world_sav_file = world_sav_file.substr( world_dir.size() + 1,
                                                    save_index - ( world_dir.size() + 1 ) );
        }
        // the directory name is the name of the world
        std::string worldname;
        size_t name_index = world_dir.find_last_of( "/\\" );
        worldname = world_dir.substr( name_index + 1 );

        all_worlds[worldname] = std::make_unique<WORLDINFO>( worldname );
        // Record the world save format. V2 is identified by the presence of a map.sqlite3 file.
        if( file_exist( world_dir + "/map.sqlite3" ) ) {
            all_worlds[worldname]->world_save_format = save_format::V2_COMPRESSED_SQLITE3;
        } else {
            all_worlds[worldname]->world_save_format = save_format::V1;
        }
        // add sav files
        for( auto &world_sav_file : world_sav_files ) {
            all_worlds[worldname]->world_saves.push_back( save_t::from_base_path( world_sav_file ) );
        }
        mman->load_mods_list( all_worlds[worldname].get() );

        // load options into the world
        if( !all_worlds[worldname]->load_options() ) {
            all_worlds[worldname]->WORLD_OPTIONS = get_options().get_world_defaults();
            // What the player chose is unknown, so the end of the world asks.
            all_worlds[worldname]->WORLD_OPTIONS["WORLD_END"].setValue( "query" );
            // A file that could not be read is kept beside the new one.
            const auto options = world_dir + "/" + PATH_INFO::worldoptions();
            if( !file_exist( options ) || ( !file_exist( options + ".unreadable" ) &&
                                            rename_file( options, options + ".unreadable" ) ) ) {
                all_worlds[worldname]->save();
            }
        }
    }

    // check to see if there exists a worldname "save" which denotes that a world exists in the save
    // directory and not in a sub-world directory
    if( has_world( "save" ) ) {
        const WORLDINFO &old_world = *all_worlds["save"];

        std::unique_ptr<WORLDINFO> newworld = std::make_unique<WORLDINFO>();
        newworld->world_name = get_next_valid_worldname();

        // save world as conversion world
        if( newworld->save( true ) ) {
            const std::string origin_path = old_world.folder_path();
            // move files from origin_path into new world path
            for( auto &origin_file : get_files_from_path( ".", origin_path, false ) ) {
                std::string filename = origin_file.substr( origin_file.find_last_of( "/\\" ) );

                rename( origin_file.c_str(), ( newworld->folder_path() + filename ).c_str() );
            }
            newworld->world_saves = old_world.world_saves;
            newworld->WORLD_OPTIONS = old_world.WORLD_OPTIONS;

            all_worlds.erase( "save" );

            all_worlds[newworld->world_name] = std::move( newworld );
        } else {
            debugmsg( "worldfactory::convert_to_world -- World Conversion Failed!" );
        }
    }
}

bool worldfactory::has_world( const std::string &name ) const
{
    return all_worlds.contains( name );
}

std::vector<std::string> worldfactory::all_worldnames() const
{
    std::vector<std::string> result;
    result.reserve( all_worlds.size() );
    for( auto &elem : all_worlds ) {
        result.push_back( elem.first );
    }
    return result;
}

WORLDINFO *worldfactory::pick_world( bool show_prompt, bool empty_only )
{
    std::vector<std::string> world_names = all_worldnames();

    // Filter out special worlds (TUTORIAL | DEFENSE) from world_names.
    for( std::vector<std::string>::iterator it = world_names.begin(); it != world_names.end(); ) {
        if( *it == "TUTORIAL" || *it == "DEFENSE" ||
            ( empty_only && !get_world( *it )->world_saves.empty() ) ) {
            it = world_names.erase( it );
        } else {
            ++it;
        }
    }
    // If there is only one world to pick from, autoreturn it.
    if( world_names.size() == 1 ) {
        return get_world( world_names[0] );
    }
    // If there are no worlds to pick from, immediately try to make one.
    else if( world_names.empty() ) {
        return make_new_world( show_prompt );
    }
    // If we're skipping prompts, return the world with 0 save if there is one
    else if( !show_prompt ) {
        for( const auto &name : world_names ) {
            if( get_world( name )->world_saves.empty() ) {
                return get_world( name );
            }
        }
        // if there isn't any, adhere to old logic: return the alphabetically first one
        return get_world( world_names[0] );
    }

    // The rows a native page holds, which the tab and cursor keys move within.
    const auto iContentHeight = TERMY - 6;
    const auto num_pages = world_names.size() / iContentHeight + 1; // at least 1 page
    std::map<int, std::vector<std::string> > world_pages;
    size_t sel = 0, selpage = 0;
    for( size_t i = 0, worldnum = 0; i < num_pages; ++i ) {
        for( int j = 0; j < iContentHeight && worldnum < world_names.size(); ++j ) {
            world_pages[i].push_back( world_names[ worldnum++ ] );
        }
    }

    input_context ctxt( "PICK_WORLD_DIALOG" );
    ctxt.register_updown();
    ctxt.register_action( "HELP_KEYBINDINGS" );
    ctxt.register_action( "QUIT" );
    ctxt.register_action( "NEXT_TAB" );
    ctxt.register_action( "PREV_TAB" );
    ctxt.register_action( "CONFIRM" );

    // Every world on every page, named by the world: the native pages only fold the list.
    const auto worlds_view = [&]() -> ec::screen_view {
        const auto page = world_pages.find( selpage );
        const auto has_cursor = page != world_pages.end() && sel < page->second.size();
        auto rows = world_names | std::views::transform( [&]( const std::string & name )
        {
            return ec::row{ .id = world_row_id( name ), .label = string_format( "%s (%d)", name, get_world( name )->world_saves.size() ) };
        } ) | std::ranges::to<std::vector>();
        return {
            .title = trim( _( " WORLD SELECTION " ) ),
            .root = ec::split( {
                .id = "worlds", .active = "worlds:list",
                .children = ec::children_of(
                ec::component{ .id = "worlds:hint", .body = ec::text_body{ .markup = _( "Pick a world to enter game" ) } },
                ec::list( { .id = "worlds:list", .rows = std::move( rows ), .selection = "single", .activate = "worlds:pick" } ) ),
            } ),
            .affordances = {
                ec::invoke_affordance( { .id = "worlds:pick", .label = _( "Select" ), .args = { .row = ec::row_shape{ .component_id = "worlds:list" } }, .role = "select" } ),
            },
            .focus_component = "worlds:list",
            .focus_row = has_cursor ? world_row_id( page->second[sel] ) : std::string{},
        };
    };
    const auto screen = ec::screen_scope( ctxt, "world_selection", { .role = "screen", .view = [&]( const ec::boundary_state & ) { return worlds_view(); } } );

    while( true ) {
        auto action = std::string{ ctxt.handle_input() };

        // A client moves the cursor to a world by its row, which shows the page it is on; Enter on
        // it enters the world, as the native CONFIRM does.
        if( const auto call = ec::invoked( ctxt.get_raw_input() ); call && call->args.row ) {
            action.clear();
            for( const auto &[page, names] : world_pages ) {
                const auto found = std::ranges::find( names, *call->args.row, world_row_id );
                if( call->affordance_id == "worlds:pick" && found != names.end() ) {
                    selpage = page;
                    sel = static_cast<size_t>( std::distance( names.begin(), found ) );
                    action = call->activates ? "CONFIRM" : "";
                }
            }
        }

        if( action == "QUIT" ) {
            break;
        } else if( !world_pages[selpage].empty() && action == "DOWN" ) {
            sel++;
            if( sel >= world_pages[selpage].size() ) {
                sel = 0;
            }
        } else if( !world_pages[selpage].empty() && action == "UP" ) {
            if( sel == 0 ) {
                sel = world_pages[selpage].size() - 1;
            } else {
                sel--;
            }
        } else if( action == "NEXT_TAB" ) {
            sel = 0;

            do {
                //skip empty pages
                selpage++;
                if( selpage >= world_pages.size() ) {
                    selpage = 0;
                }
            } while( world_pages[selpage].empty() );
        } else if( action == "PREV_TAB" ) {
            sel = 0;
            do {
                //skip empty pages
                if( selpage != 0 ) {
                    selpage--;
                } else {
                    selpage = world_pages.size() - 1;
                }
            } while( world_pages[selpage].empty() );
        } else if( action == "CONFIRM" ) {
            WORLDINFO *world = get_world( world_pages[selpage][sel] );
            return world;
        }
    }

    return nullptr;
}

void worldfactory::remove_world( const std::string &worldname )
{
    auto it = all_worlds.find( worldname );
    if( it != all_worlds.end() ) {
        WORLDINFO *wptr = it->second.get();
        if( active_world && active_world->info == wptr ) {
            set_active_world( nullptr );
        }
        all_worlds.erase( it );
    }
}

void worldfactory::load_last_world_info()
{
    cata_ifstream file = std::move( cata_ifstream().mode( cata_ios_mode::binary ).open(
                                        PATH_INFO::lastworld() ) );
    if( !file.is_open() ) {
        return;
    }

    JsonIn jsin( *file, PATH_INFO::lastworld() );
    try {
        JsonObject data = jsin.get_object();
        last_world_name = data.get_string( "world_name" );
        last_character_name = data.get_string( "character_name" );
    } catch( const std::exception &e ) {
        debugmsg( e.what() );
    }
}

void worldfactory::save_last_world_info()
{
    write_to_file( PATH_INFO::lastworld(), [&]( std::ostream & file ) {
        JsonOut jsout( file, true );
        jsout.start_object();
        jsout.member( "world_name", last_world_name );
        jsout.member( "character_name", last_character_name );
        jsout.end_object();
    }, _( "last world info" ) );
}

std::string worldfactory::pick_random_name()
{
    // TODO: add some random worldname parameters to name generator
    return get_next_valid_worldname();
}

std::string worldfactory::get_next_valid_worldname()
{
    std::string worldname = Name::get( nameIsWorldName );

    return worldname;
}

auto worldfactory::show_worldgen_tab_options( WORLDINFO *world,
        const std::function<bool()> &on_quit ) -> int
{
    get_options().set_world_options( &world->WORLD_OPTIONS );
    const std::string action = get_options().show( false, true, on_quit );
    get_options().set_world_options( nullptr );
    if( action == "PREV_TAB" ) {
        return -1;

    } else if( action == "NEXT_TAB" ) {
        return 1;

    } else if( action == "QUIT" ) {
        return -999;
    }

    return 0;
}

void worldfactory::show_active_world_mods( const std::vector<mod_id> &world_mods )
{
    int cursor = 0;
    const size_t num_mods = world_mods.size();

    input_context ctxt( "DEFAULT" );
    ctxt.register_updown();
    ctxt.register_action( "QUIT" );
    ctxt.register_action( "CONFIRM" );
    ctxt.register_action( "HELP_KEYBINDINGS" );

    // The mods of the world in their load order, and the info of the one under the cursor.
    const auto screen = ec::screen_scope( ctxt, "world_mods", { .view = [&]( const ec::boundary_state & )
    {
        const auto has_cursor = cursor >= 0 && static_cast<size_t>( cursor ) < num_mods;
        const auto &shown = has_cursor ? world_mods[cursor] : mod_id::NULL_ID();
        return ec::screen_view{
            .title = trim( _( " ACTIVE WORLD MODS " ) ),
            .root = ec::split( {
                .id = "world_mods", .relation = "detail", .active = "world_mods:list",
                .children = ec::children_of(
                ec::list( { .id = "world_mods:list", .rows = mod_rows( world_mods ), .selection = "single", .activate = "world_mods:pick", .empty = _( "--NO ACTIVE MODS--" ) } ),
                ec::component{ .id = "world_mods:info", .body = ec::text_body{ .markup = has_cursor && shown.is_valid() ? mman_ui->get_information( &*shown ) : std::string{} } } ),
            } ),
            .affordances = {
                ec::invoke_affordance( { .id = "world_mods:pick", .label = _( "Select" ), .args = { .row = ec::row_shape{ .component_id = "world_mods:list" } }, .role = "select" } ),
            },
            .focus_component = "world_mods:list",
            .focus_row = has_cursor ? mod_row_id( shown ) : std::string{},
        };
    }
                                                              } );

    while( true ) {
        auto action = std::string{ ctxt.handle_input() };

        // A client moves the cursor to a mod by its row; Enter on it closes the list, as the native
        // CONFIRM does.
        if( const auto call = ec::invoked( ctxt.get_raw_input() ); call && call->args.row ) {
            const auto found = std::ranges::find( world_mods, *call->args.row, mod_row_id );
            action.clear();
            if( call->affordance_id == "world_mods:pick" && found != world_mods.end() ) {
                cursor = static_cast<int>( std::distance( world_mods.begin(), found ) );
                action = call->activates ? "CONFIRM" : "";
            }
        }

        if( action == "UP" ) {
            cursor--;
            // If it went under 0, loop back to the end of the list.
            if( cursor < 0 ) {
                cursor = static_cast<int>( num_mods - 1 );
            }

        } else if( action == "DOWN" ) {
            cursor++;
            // If it went over the end of the list, loop back to the start of the list.
            if( cursor > static_cast<int>( num_mods - 1 ) ) {
                cursor = 0;
            }

        } else if( action == "QUIT" || action == "CONFIRM" ) {
            break;
        }
    }
}

void worldfactory::edit_active_world_mods( WORLDINFO *world )
{
    bool save_changes = false;
    mod_manager::t_mod_list new_mod_order = world->active_mod_order;
    show_modselection_window( new_mod_order, [&save_changes]() {
        save_changes = query_yn( _( "Save changes?" ) );
        return true;
    }, nullptr, true );

    if( save_changes && new_mod_order != world->active_mod_order &&
        mod_management::save_mod_list( new_mod_order, world->folder_path() + "/mods.json" ) ) {
        world->active_mod_order = std::move( new_mod_order );
    }
}

auto worldfactory::show_worldgen_tab_modselection( WORLDINFO *world,
        const std::function<bool()> &on_quit ) -> int
{
    return show_modselection_window( world->active_mod_order, on_quit, on_quit, false );
}

auto worldfactory::show_modselection_window( std::vector<mod_id> &active_mod_order,
        const std::function<bool()> &on_quit,
        const std::function<bool()> &on_backtab,
        bool standalone ) -> int
{
    // Refresh dependencies for new worlds. Rebuilding an existing order would drop absent mods
    // and installed mods whose dependencies are missing.
    if( !standalone && std::ranges::all_of( active_mod_order, []( const mod_id & id ) {
    return id.is_valid();
    } ) ) {
        std::vector<mod_id> original;
        original.swap( active_mod_order );
        for( const auto &id : original ) {
            mman_ui->try_add( id, active_mod_order );
        }
    }

    input_context ctxt( "MODMANAGER_DIALOG" );
    ctxt.register_updown();
    ctxt.register_action( "LEFT", to_translation( "Switch to other list" ) );
    ctxt.register_action( "RIGHT", to_translation( "Switch to other list" ) );
    ctxt.register_action( "HELP_KEYBINDINGS" );
    ctxt.register_action( "QUIT" );
    ctxt.register_action( "NEXT_CATEGORY_TAB" );
    ctxt.register_action( "PREV_CATEGORY_TAB" );
    if( !standalone ) {
        ctxt.register_action( "NEXT_TAB" );
        ctxt.register_action( "PREV_TAB" );
    }
    ctxt.register_action( "CONFIRM", to_translation( "Activate / deactivate mod" ) );
    ctxt.register_action( "ADD_MOD" );
    ctxt.register_action( "REMOVE_MOD" );
    ctxt.register_action( "SAVE_DEFAULT_MODS" );
    ctxt.register_action( "VIEW_MOD_DESCRIPTION" );
    ctxt.register_action( "FILTER" );
    ctxt.register_action( "TOGGLE_SHOW_OBSOLETE" );

    bool show_obsolete = false;
    std::string current_filter;
    std::unique_ptr<string_input_popup> fpopup;

    std::vector<std::string> headers;
    headers.emplace_back( _( "Mod List" ) );
    headers.emplace_back( _( "Mod Load Order" ) );

    size_t active_header = 0;
    size_t cursel[2] = {0, 0};
    size_t iCurrentTab = 0;

    struct mod_tab {
        std::string id;
        std::vector<mod_id> mods;
        std::vector<mod_id> mods_unfiltered;
    };
    std::vector<mod_tab> all_tabs;

    for( const std::pair<std::string, std::string> &tab : get_mod_list_tabs() ) {
        all_tabs.push_back( {
            tab.first,
            std::vector<mod_id>(),
            std::vector<mod_id>()
        } );
    }

    const std::map<std::string, std::string> &cat_tab_map = get_mod_list_cat_tab();
    for( const mod_id &mod : mman->get_all_sorted() ) {
        int cat_idx = mod->category.first;
        const std::string &cat_id = get_mod_list_categories()[cat_idx].first;

        std::string dest_tab = "tab_default";
        const auto iter = cat_tab_map.find( cat_id );
        if( iter != cat_tab_map.end() ) {
            dest_tab = iter->second;
        }

        for( mod_tab &tab : all_tabs ) {
            if( tab.id == dest_tab ) {
                tab.mods_unfiltered.push_back( mod );
                break;
            }
        }
    }

    // Helper function for determining the currently selected mod
    const auto get_selected_mod = [&]() -> const MOD_INFORMATION* {
        const auto &list = active_header == 0 ? all_tabs[iCurrentTab].mods : active_mod_order;
        const auto index = cursel[active_header];
        return index < list.size() && list[index].is_valid() ? &list[index].obj() : nullptr;
    };

    const auto recalc_visible = [&]( const std::string & filter_str, bool show_obsolete ) {
        const MOD_INFORMATION *selected_mod = nullptr;
        if( active_header == 0 && all_tabs[iCurrentTab].mods.size() > cursel[0] ) {
            selected_mod = &*all_tabs[iCurrentTab].mods[cursel[0]];
        }
        for( mod_tab &tab : all_tabs ) {
            tab.mods.reserve( tab.mods_unfiltered.size() );
            tab.mods.clear();
            for( const mod_id &mod : tab.mods_unfiltered ) {
                if( !show_obsolete && mod->obsolete ) {
                    continue;
                }
                auto it = std::ranges::find( active_mod_order, mod );
                if( it != active_mod_order.end() ) {
                    continue;
                }
                if( !filter_str.empty() ) {
                    std::string name = ( *mod ).name();
                    if( !lcmatch( name, filter_str ) ) {
                        continue;
                    }
                }
                tab.mods.push_back( mod );
            }
        }
        cursel[0] = 0;
        // Try to restore cursor position
        const std::vector<mod_id> &curr_tab = all_tabs[iCurrentTab].mods;
        for( size_t i = 0; i < curr_tab.size(); i++ ) {
            if( &*curr_tab[i] == selected_mod ) {
                cursel[0] = i;
                break;
            }
        }
    };
    recalc_visible( current_filter, show_obsolete );

    // Helper function for applying filter to mod tabs
    const auto apply_filter = [&]( const std::string & filter_str ) {
        if( filter_str == current_filter ) {
            return;
        }
        recalc_visible( filter_str, show_obsolete );
        current_filter = filter_str;
    };

    // Helper function for toggling display of obsolete mods
    const auto set_show_obsolete = [&]( bool value ) {
        if( show_obsolete == value ) {
            return;
        }
        recalc_visible( current_filter, value );
        show_obsolete = value;
    };

    // Helper function for recalculating visible entries after adding mods.
    // Also tries to keep cursor position, though it's rather imprecise
    // when multiple mods are added simultaneously.
    const auto recalc_after_add_remove = [&]() {
        size_t sel = cursel[0];
        recalc_visible( current_filter, show_obsolete );
        if( active_header == 0 ) {
            const std::vector<mod_id> &current_tab_mods = all_tabs[iCurrentTab].mods;
            if( active_header == 0 && !current_tab_mods.empty() ) {
                cursel[0] = std::min( current_tab_mods.size() - 1, sel );
            }
        } else {
            cursel[0] = 0;
        }
    };

    const auto set_filter = [&]() {
        fpopup = std::make_unique<string_input_popup>();
        fpopup->max_length( 256 );
        // current_filter is modified by apply_filter(), we have to copy the value
        // NOLINTNEXTLINE(performance-unnecessary-copy-initialization)
        const std::string old_filter = current_filter;
        fpopup->text( current_filter );

        ime_sentry sentry;

        for( ;; ) {
            fpopup->query_string( /*loop=*/false );

            if( fpopup->canceled() ) {
                apply_filter( old_filter );
                break;
            } else if( fpopup->confirmed() ) {
                break;
            } else {
                apply_filter( fpopup->text() );
            }
        };

        fpopup.reset();
    };

    // The load order, each mod with the ways it can move in it.
    const auto shiftable_rows = [&]( const std::vector<mod_id> &mods ) {
        auto rows = mod_rows( mods );
        auto position = size_t{ 0 };
        for( auto &row : rows ) {
            if( row.header ) {
                continue;
            }
            auto shifts = std::string{ mman_ui->can_shift_up( position, mods ) ? "+" : "" };
            shifts += mman_ui->can_shift_down( position, mods ) ? "-" : "";
            row.columns.push_back( { .key = "shift", .label = "+/-", .value = shifts, .color = {} } );
            ++position;
        }
        return rows;
    };

    // The mods of the shown category tab beside the load order, each under its category heading,
    // and the info of the mod under the cursor of the focused list. In world generation the tabs of
    // world generation hold it.
    const auto mods_view = [&]() -> ec::screen_view {
        const auto &current_tab = all_tabs[iCurrentTab];
        const auto *const selmod = get_selected_mod();
        auto available = ec::list( {
            .id = "mods:available", .rows = mod_rows( current_tab.mods ), .selection = "single", .activate = "mods:pick_available",
            .filterable = true, .filter = current_filter, .search = "mods:filter",
            .empty = current_tab.mods_unfiltered.empty() ? _( "--NO AVAILABLE MODS--" ) : _( "--NO MATCHES--" ),
        } );
        auto active = ec::list( { .id = "mods:active", .rows = shiftable_rows( active_mod_order ), .selection = "single", .activate = "mods:pick_active", .empty = _( "--NO ACTIVE MODS--" ) } );
        active.affordances.push_back( "mods:raise" );
        active.affordances.push_back( "mods:lower" );
        auto category_tabs = std::vector<ec::tab_entry> {};
        for( auto index = size_t{ 0 }; index < get_mod_list_tabs().size(); ++index )
        {
            category_tabs.push_back( { .id = "tab:" + get_mod_list_tabs()[index].first, .label = _( get_mod_list_tabs()[index].second ), .selected = index == iCurrentTab } );
        }
        auto body = ec::tabs( {
            .id = "mods:tabs", .tabs = std::move( category_tabs ), .select = "mods:tab",
            .child = ec::split( {
                .id = "mods:lists", .active = active_header == 0 ? "mods:available" : "mods:active",
                .children = ec::children_of(
                ec::panel( { .id = "mods:list", .title = headers[0], .child = std::move( available ) } ),
                ec::panel( { .id = "mods:order", .title = headers[1], .child = std::move( active ) } ),
                ec::component{ .id = "mods:info", .body = ec::text_body{ .markup = selmod != nullptr ? mman_ui->get_information( selmod ) : std::string{} } } ),
            } ),
        } );
        const auto row = [&]( const char *list )
        {
            return ec::arg_shape{ .row = ec::row_shape{ .component_id = list } };
        };
        const auto shiftable = active_header == 1 && active_mod_order.size() > 1;
        const auto &focused = active_header == 0 ? current_tab.mods : active_mod_order;
        const auto cursor = active_header == 0 ? cursel[0] : cursel[1];
        return {
            .title = _( "Mod List" ),
            .root = ec::panel( {
                .id = "mods",
                .stats = { { .key = "show_obsolete", .label = ctxt.get_action_name( "TOGGLE_SHOW_OBSOLETE" ), .value = show_obsolete ? _( "ON" ) : _( "OFF" ) } },
                .child = standalone ? std::move( body ) : worldgen_tabs( 0, std::move( body ) ),
            } ),
            .affordances = {
                ec::invoke_affordance( { .id = "mods:tab", .label = _( "Show" ), .args = row( "mods:tabs" ) } ),
                ec::invoke_affordance( { .id = "mods:pick_available", .label = _( "Select" ), .args = row( "mods:available" ), .role = "select" } ),
                ec::invoke_affordance( { .id = "mods:pick_active", .label = _( "Select" ), .args = row( "mods:active" ), .role = "select" } ),
                ec::invoke_affordance( { .id = "mods:raise", .label = ctxt.get_action_name( "ADD_MOD" ), .args = row( "mods:active" ), .enabled = active_mod_order.size() > 1 } ),
                ec::invoke_affordance( { .id = "mods:lower", .label = ctxt.get_action_name( "REMOVE_MOD" ), .args = row( "mods:active" ), .enabled = active_mod_order.size() > 1 } ),
                ec::invoke_affordance( { .id = "mods:filter", .label = ctxt.get_action_name( "FILTER" ), .args = { .text = ec::text_shape{ .initial = current_filter } } } ),
            },
            // The native keys shift a mod of the load order only while that list has the cursor.
.denials = shiftable ? std::vector<ec::denial> {} :
            std::vector<ec::denial> {
                { .id = "ADD_MOD", .reason = _( "Select a mod of the load order to move it." ) },
                { .id = "REMOVE_MOD", .reason = _( "Select a mod of the load order to move it." ) },
            },
            .focus_component = active_header == 0 ? "mods:available" : "mods:active",
            .focus_row = cursor < focused.size() ? mod_row_id( focused[cursor] ) : std::string{},
        };
    };
    const auto screen = ec::screen_scope( ctxt, "mod_manager", { .role = "screen", .view = [&]( const ec::boundary_state & ) { return mods_view(); } } );

    int tab_output = 0;
    while( tab_output == 0 ) {
        const int next_header = ( active_header == 1 ) ? 0 : 1;
        const int prev_header = ( active_header == 0 ) ? 1 : 0;

        size_t selection = ( active_header == 0 ) ? cursel[0] : cursel[1];
        size_t last_selection = selection;
        size_t next_selection = selection + 1;
        size_t prev_selection = selection - 1;
        if( active_header == 0 ) {
            size_t num_mods = all_tabs[iCurrentTab].mods.size();
            next_selection = ( next_selection >= num_mods ) ? 0 : next_selection;
            prev_selection = ( prev_selection > num_mods ) ? num_mods - 1 : prev_selection;
        } else {
            next_selection = ( next_selection >= active_mod_order.size() ) ? 0 : next_selection;
            prev_selection = ( prev_selection > active_mod_order.size() ) ? active_mod_order.size() - 1 :
                             prev_selection;
        }

        auto action = std::string{ ctxt.handle_input() };

        // A client picks a mod of either list by its row, which moves the cursor there as the native
        // keys do; Enter on it adds or removes the mod as CONFIRM does, and the shifts move a mod of
        // the load order as their keys do.
        if( const auto call = ec::invoked( ctxt.get_raw_input() ) ) {
            const auto &id = call->affordance_id;
            action.clear();
            if( id == "mods:filter" && call->args.text ) {
                apply_filter( *call->args.text );
            } else if( id == "mods:tab" && call->args.row ) {
                const auto &mod_tabs = get_mod_list_tabs();
                const auto found = std::ranges::find_if( mod_tabs, [&]( const auto & tab ) {
                    return "tab:" + tab.first == *call->args.row;
                } );
                if( found != mod_tabs.end() ) {
                    iCurrentTab = static_cast<size_t>( std::distance( mod_tabs.begin(), found ) );
                    active_header = 0;
                    cursel[0] = 0;
                }
            } else if( call->args.row ) {
                const auto in_order = id != "mods:pick_available";
                const auto &list = in_order ? active_mod_order : all_tabs[iCurrentTab].mods;
                const auto found = std::ranges::find( list, *call->args.row, mod_row_id );
                if( found != list.end() ) {
                    active_header = in_order ? 1 : 0;
                    cursel[active_header] = static_cast<size_t>( std::distance( list.begin(), found ) );
                    if( id == "mods:raise" ) {
                        action = "ADD_MOD";
                    } else if( id == "mods:lower" ) {
                        action = "REMOVE_MOD";
                    } else if( call->activates ) {
                        action = "CONFIRM";
                    }
                }
            }
        }

        if( action == "DOWN" ) {
            selection = next_selection;
        } else if( action == "UP" ) {
            selection = prev_selection;
        } else if( action == "RIGHT" ) {
            active_header = next_header;
        } else if( action == "LEFT" ) {
            active_header = prev_header;
        } else if( action == "CONFIRM" ) {
            const std::vector<mod_id> &current_tab_mods = all_tabs[iCurrentTab].mods;
            if( active_header == 0 && !current_tab_mods.empty() ) {
                // try-add
                const mod_id &to_add = current_tab_mods[cursel[0]];
                ret_val<bool> ret = mman_ui->try_add( to_add, active_mod_order );
                if( !ret.success() ) {
                    std::string msg = string_format( _( "Cannot add mod %s [%s].\n\n%s" ),
                                                     to_add->name(), to_add, ret.str() );
                    popup( msg );
                }
            } else if( active_header == 1 && !active_mod_order.empty() ) {
                // try-rem
                mman_ui->try_rem( cursel[1], active_mod_order );
                if( active_mod_order.empty() ) {
                    // switch back to other list, we can't change
                    // anything in the empty active mods list.
                    active_header = 0;
                }
            }
            recalc_after_add_remove();
        } else if( action == "ADD_MOD" ) {
            if( active_header == 1 && active_mod_order.size() > 1 ) {
                mman_ui->try_shift( '+', cursel[1], active_mod_order );
            }
        } else if( action == "REMOVE_MOD" ) {
            if( active_header == 1 && active_mod_order.size() > 1 ) {
                mman_ui->try_shift( '-', cursel[1], active_mod_order );
            }
        } else if( action == "TOGGLE_SHOW_OBSOLETE" ) {
            set_show_obsolete( !show_obsolete );
        } else if( action == "NEXT_CATEGORY_TAB" ) {
            if( active_header == 0 ) {
                if( ++iCurrentTab >= get_mod_list_tabs().size() ) {
                    iCurrentTab = 0;
                }

                cursel[0] = 0;
            }

        } else if( action == "PREV_CATEGORY_TAB" ) {
            if( active_header == 0 ) {
                if( --iCurrentTab > get_mod_list_tabs().size() ) {
                    iCurrentTab = get_mod_list_tabs().size() - 1;
                }

                cursel[0] = 0;
            }
        } else if( action == "NEXT_TAB" ) {
            tab_output = 1;
        } else if( action == "PREV_TAB" && ( !on_backtab || on_backtab() ) ) {
            tab_output = -1;
        } else if( action == "SAVE_DEFAULT_MODS" ) {
            if( query_yn( _( "Save list of active mods as default mod list?" ) ) ) {
                if( mman->set_default_mods( active_mod_order ) ) {
                    popup( _( "Saved successfully!" ) );
                } else {
                    popup( _( "Failed to save!  Debug log might contain more details." ) );
                }
            }
        } else if( action == "VIEW_MOD_DESCRIPTION" ) {
            if( const MOD_INFORMATION *selmod = get_selected_mod() ) {
                popup( "%s", mman_ui->get_information( selmod ) );
            }
        } else if( action == "QUIT" && ( !on_quit || on_quit() ) ) {
            tab_output = -999;
        } else if( action == "FILTER" ) {
            set_filter();
        }
        // RESOLVE INPUTS
        if( last_selection != selection ) {
            if( active_header == 0 ) {
                cursel[0] = selection;
            } else {
                cursel[1] = selection;
            }
        }
        if( active_mod_order.empty() ) {
            cursel[1] = 0;
        }

        if( active_header == 1 ) {
            if( active_mod_order.empty() ) {
                cursel[1] = 0;
            } else {
                // If it goes below 0, it'll loop back to max (or at least, greater than AMO size*10.
                if( cursel[1] > active_mod_order.size() * 10 ) {
                    cursel[1] = 0;
                }
                // If it goes above AMO.size(), cap to size.
                else if( cursel[1] >= active_mod_order.size() ) {
                    cursel[1] = active_mod_order.size() - 1;
                }
            }
        }
        // end RESOLVE INPUTS
    }
    return tab_output;
}

auto worldfactory::show_worldgen_tab_confirm( WORLDINFO *world,
        const std::function<bool()> &on_quit ) -> int
{
    string_input_popup spopup;
    spopup.max_length( max_worldname_len );

    input_context ctxt( "WORLDGEN_CONFIRM_DIALOG" );
    // dialog actions
    ctxt.register_action( "QUIT" );
    ctxt.register_action( "NEXT_TAB" );
    ctxt.register_action( "PREV_TAB" );
    ctxt.register_action( "PICK_RANDOM_WORLDNAME" );
    ctxt.register_action( "TOGGLE_V2_SAVE_FORMAT" );
    // string input popup actions
    ctxt.register_action( "TEXT.LEFT" );
    ctxt.register_action( "TEXT.RIGHT" );
    ctxt.register_action( "TEXT.CLEAR" );
    ctxt.register_action( "TEXT.BACKSPACE" );
    ctxt.register_action( "TEXT.HOME" );
    ctxt.register_action( "TEXT.END" );
    ctxt.register_action( "TEXT.DELETE" );
    ctxt.register_action( "TEXT.INPUT_FROM_FILE" );
    ctxt.register_action( "HELP_KEYBINDINGS" );
    ctxt.register_action( "ANY_INPUT" );

    // The popup reads the name from a window of its own, so it draws no box; +1 for the end cursor.
    const auto w_name = catacurses::newwin( 1, max_worldname_len + 2, point_zero );
    spopup.window( w_name, point_zero, max_worldname_len + 1 ).context( ctxt );

    std::string worldname = world->world_name;

    // do not switch IME mode now, but restore previous mode on return
    ime_sentry sentry( ime_sentry::keep );

    // The name and save format the world gets. The name field is the input prompt above this
    // screen, which takes the typed name; the tab and format keys act on this screen through it.
    const auto screen = ec::screen_scope( ctxt, "worldgen_confirm", { .role = "screen", .view = [&]( const ec::boundary_state & )
    {
        const auto v2 = world->world_save_format == save_format::V2_COMPRESSED_SQLITE3;
        return ec::screen_view{
            .title = _( "Finalize World" ),
            .root = worldgen_tabs( 2, ec::panel( {
                .id = "worldgen_confirm",
                .stats = {
                    { .key = "name", .label = trim( _( "World Name:" ) ), .value = worldname },
                    { .key = "save_format", .label = ctxt.get_action_name( "TOGGLE_V2_SAVE_FORMAT" ), .value = v2 ? _( "Save Format: V2 (Current)" ) : _( "Save Format: V1 (Legacy)" ) },
                },
                .child = ec::component{
                    .id = "worldgen_confirm:text", .body = ec::text_body{
                        .markup = string_format(
                            _( "Press [<color_yellow>%s</color>] to toggle save format.\n"
                               "<color_light_blue>V2 format shrinks save files and reduces save corruption. "
                               "V1 is the legacy format. You can convert existing V1 worlds to V2 from the main menu. "
                               "V2 worlds cannot currently be converted back to V1.</color>" ),
                            ctxt.get_desc( "TOGGLE_V2_SAVE_FORMAT" ) ) + "\n\n" + string_format(
                                _( "Press [<color_yellow>%s</color>] when you are satisfied with the world as it is and are ready "
                                   "to continue, or [<color_yellow>%s</color>] to go back and review your world." ),
                                ctxt.get_desc( "NEXT_TAB" ), ctxt.get_desc( "PREV_TAB" ) ) } },
            } ) ),
        };
    }
                                                                    } );

    do {
        const auto previous_name = worldname;
        spopup.text( worldname );
        worldname = spopup.query_string( false, false, true );
        auto action = ctxt.input_to_action( ctxt.get_raw_input() );
        if( spopup.canceled() ) {
            // A canceled popup returns no text. Keep the name in case the player stays.
            worldname = previous_name;
            action = "QUIT";
        }
        if( action == "NEXT_TAB" ) {
            if( worldname.empty() ) {
                if( !query_yn( _( "Are you SURE you're finished?  World name will be randomly generated." ) ) ) {
                    continue;
                } else {
                    world->world_name = pick_random_name();
                    if( !valid_worldname( world->world_name ) ) {
                        continue;
                    }
                    return 1;
                }
            } else if( valid_worldname( worldname ) && query_yn( _( "Are you SURE you're finished?" ) ) ) {
                world->world_name = worldname;
                return 1;
            } else {
                continue;
            }
        } else if( action == "PREV_TAB" ) {
            world->world_name = worldname;
            return -1;
        } else if( action == "PICK_RANDOM_WORLDNAME" ) {
            world->world_name = worldname = pick_random_name();
        } else if( action == "TOGGLE_V2_SAVE_FORMAT" ) {
            if( world->world_save_format == save_format::V2_COMPRESSED_SQLITE3 ) {
                world->world_save_format = save_format::V1;
            } else {
                world->world_save_format = save_format::V2_COMPRESSED_SQLITE3;
            }
        } else if( action == "QUIT" && ( !on_quit || on_quit() ) ) {
            world->world_name = worldname;
            return -999;
        }
    } while( true );

    return 0;
}

bool worldfactory::valid_worldname( const std::string &name, bool automated )
{
    std::string msg;

    if( name.empty() ) {
        msg = _( "World name cannot be empty!" );
    } else if( name == "save" || name == "TUTORIAL" || name == "DEFENSE" ) {
        msg = string_format( _( "%s is a reserved name!" ), name );
    } else if( has_world( name ) ) {
        msg = string_format( _( "A world named %s already exists!" ), name );
    } else if( name.front() == ' ' || name.back() == ' ' ) {
        msg = string_format( _( "A world name cannot start or end with spaces!" ) );
    } else if( const auto start = file_name_limit::fitting_world( name,
                                  file_name_limit::on_disk( PATH_INFO::savedir() ) ); start != name ) {
        return !automated && file_name_limit::accepted( name, start );
    } else {
        return true;
    }
    if( !automated ) {
        popup( msg, PF_GET_KEY );
    }
    return false;
}


mod_manager &worldfactory::get_mod_manager()
{
    return *mman;
}

WORLDINFO *worldfactory::get_world( const std::string &name )
{
    const auto iter = all_worlds.find( name );
    if( iter == all_worlds.end() ) {
        debugmsg( "Requested non-existing world %s, prepare for crash", name );
        return nullptr;
    }
    return iter->second.get();
}

size_t worldfactory::get_world_index( const std::string &name )
{
    std::vector<std::string> worlds = all_worldnames();
    size_t world_pos = std::ranges::find( worlds,
                                          name ) - worlds.begin();
    if( world_pos >= worlds.size() ) {
        world_pos = 0;
    }
    return world_pos;
}

// Helper predicate to exclude files from deletion when resetting a world directory.
static bool isForbidden( const std::string &candidate )
{
    return candidate.find( PATH_INFO::worldoptions() ) != std::string::npos ||
           candidate.find( "mods.json" ) != std::string::npos;
}

void worldfactory::delete_world( const std::string &worldname, const bool delete_folder )
{
    // Disconnect to the database if we're somehow trying to delete the currently active world
    if( active_world && active_world->info->world_name == worldname ) {
        set_active_world( nullptr );
    }

    std::string worldpath = get_world( worldname )->folder_path();
    std::set<std::string> directory_paths;

    auto file_paths = get_files_from_path( "", worldpath, true, true );
    if( !delete_folder ) {
        std::vector<std::string>::iterator forbidden = std::ranges::find_if( file_paths,
                isForbidden );
        while( forbidden != file_paths.end() ) {
            file_paths.erase( forbidden );
            forbidden = std::ranges::find_if( file_paths, isForbidden );
        }
    }
    for( auto &file_path : file_paths ) {
        // strip to path and remove worldpath from it
        std::string part = file_path.substr( worldpath.size(),
                                             file_path.find_last_of( "/\\" ) - worldpath.size() );
        size_t last_separator = part.find_last_of( "/\\" );
        while( last_separator != std::string::npos && part.size() > 1 ) {
            directory_paths.insert( part );
            part = part.substr( 0, last_separator );
            last_separator = part.find_last_of( "/\\" );
        }
    }

    for( auto &file : file_paths ) {
        remove_file( file );
    }
    // Trying to remove a non-empty parent directory before a child
    // directory will fail.  Removing directories in reverse order
    // will prevent this situation from arising.
    for( auto it = directory_paths.rbegin(); it != directory_paths.rend(); ++it ) {
        remove_directory( worldpath + *it );
    }
    if( delete_folder ) {
        remove_directory( worldpath );
        remove_world( worldname );
    } else {
        auto *world = get_world( worldname );
        world->world_saves.clear();
        // Recreate the empty database that identifies V2 worlds after removing old data.
        if( !world->save() ) {
            debugmsg( "Failed to save world metadata after resetting %s", worldname );
        }
    }
}

void worldfactory::convert_to_v2( const std::string &worldname )
{
    // Ensure we're ready to convert
    WORLDINFO *worldinfo = get_world( worldname );
    if( worldinfo == nullptr ) {
        popup( _( "Tried to convert non-existing world %s to v2" ), worldname );
        return;
    }

    if( worldinfo->world_save_format != save_format::V1 ) {
        popup( _( "World %s is already at savefile version 2" ), worldname );
        return;
    }

    // Backup the world by renaming it to a new name
    if( worldname.find( " (V2 Conversion Backup)" ) != std::string::npos ) {
        popup( _( "World '%s' is already a backup. Rename the world before trying again." ), worldname );
        return;
    }

    std::string backup_name = worldname + " (V2 Conversion Backup)";
    if( has_world( backup_name ) ) {
        popup( _( "Backup world '%s' already exists, aborting conversion" ), backup_name );
        return;
    }

    std::unique_ptr<WORLDINFO> old_world = std::make_unique<WORLDINFO>();
    old_world->COPY_WORLD( world_generator->get_world( worldname ) );
    old_world->world_name = backup_name;

    // Deep copy the world saves
    std::vector<save_t> world_saves_copy( worldinfo->world_saves );
    old_world->world_saves = worldinfo->world_saves;

    try {
        old_world->world_name = convert_world( worldinfo->folder_path(), old_world->folder_path() );
    } catch( const std::exception &err ) {
        popup( _( "World '%1$s' could not be converted: %2$s" ), worldname, err.what() );
        return;
    }
    worldinfo->world_save_format = save_format::V2_COMPRESSED_SQLITE3;
    add_world( std::move( old_world ) );

    // Save the world
    worldinfo->save();

    popup( _( "Conversion Complete!" ) );
}
