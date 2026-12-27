#include "main_menu.h"

#include "auto_pickup.h"
#include "avatar.h"
#include "cata_utility.h"
#include "catacharset.h"
#include "character_id.h"
#include "color.h"
#include "debug.h"
#include "distraction_manager.h"
#include "engine_client/calculation.h"
#include "engine_client/engine_client_component.h"
#include "enums.h"
#include "event/records_store.h"
#include "filesystem.h"
#include "fstream_utils.h"
#include "game.h"
#include "game_info.h"
#include "game/gamemode.h"
#include "get_version.h"
#include "help.h"
#include "loading_ui.h"
#include "map/mapbuffer.h"
#include "utils/mapsharing.h"
#include "messages.h"
#include "morale_store.h"
#include "newcharacter.h"
#include "options.h"
#include "output.h"
#include "overmap/overmapbuffer.h"
#include "utils/path_info.h"
#include "pldata.h"
#include "popup.h"
#include "safemode_ui.h"
#include "scenario.h"
#include "sdlsound.h"
#include "sounds.h"
#include "utils/string_formatter.h"
#include "utils/string_utils.h"
#include "text_snippets.h"
#include "translations.h"
#include "ui.h"
#include "ui_manager.h"
#include "utils/wcwidth.h"
#include "worldfactory.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <exception>
#include <functional>
#include <istream>
#include <memory>
#include <optional>
#include <ranges>
#include <string>
#include <vector>
enum class main_menu_opts : int {
    MOTD = 0,
    NEWCHAR = 1,
    LOADCHAR = 2,
    WORLD = 3,
    SETTINGS = 4,
    HELP = 5,
    CREDITS = 6,
    QUIT = 7
};
static constexpr int max_menu_opts = 7;

static int getopt( main_menu_opts o )
{
    return static_cast<int>( o );
}

namespace
{
namespace ec = engine_client;

/// The tabs of the main menu in the order of `main_menu_opts`, named the same in every language.
constexpr auto menu_tab_ids = std::array { "motd", "new_game", "load", "world", "settings", "help", "credits", "quit" };
/// The entries of the New Game tab in the order `init_strings` lists them.
constexpr auto new_game_ids = std::array { "custom", "preset", "random", "play_now_default", "play_now", "tutorial", "defense" };
/// The entries of the Settings tab in the order `init_strings` lists them.
constexpr auto settings_ids = std::array { "options", "keybindings", "autopickup", "safemode", "distractions", "colors" };

/// The id of the entry at `index` of a sub menu whose entries `ids` names in order.
template<size_t N>
auto entry_id( const char *kind, const std::array<const char *, N> &ids,
               const size_t index ) -> std::string
{
    return std::string{ kind } + ":" + ( index < N ? ids[index] : std::to_string( index ) );
}

/// A menu text with its hotkey markup, such as `<M|m>OTD`, as plain text.
auto plain_label( const std::string &text ) -> std::string { return remove_color_tags( shortcut_text( c_white, text ) ); }

/// The first hotkey of a menu text; empty for none.
auto first_hotkey( const std::vector<std::string> &hotkeys ) -> std::string { return hotkeys.empty() ? std::string{} : hotkeys.front(); }

} // namespace

void main_menu::on_move() const
{
    sfx::play_variant_sound( "menu_move", "default", 100 );
}

void main_menu::on_error()
{
    sfx::play_variant_sound( "menu_error", "default", 100 );
}

class sound_on_move_uilist_callback : public uilist_callback
{
    private:
        main_menu *mmenu;
        bool first = true;

    public:
        sound_on_move_uilist_callback( main_menu *mmenu ) : mmenu( mmenu ) { }

        void select( uilist * ) override {
            if( first ) {
                // Don't emit sound when menu is opened
                first = false;
                return;
            }
            mmenu->on_move();
        }
};

std::vector<std::string> main_menu::load_file( const std::string &path,
        const std::string &alt_text ) const
{
    std::vector<std::string> result;
    read_from_file( path, [&result]( std::istream & fin ) {
        std::string line;
        while( std::getline( fin, line ) ) {
            if( !line.empty() && line[0] == '#' ) {
                continue;
            }
            result.push_back( line );
        }
    }, true );
    if( result.empty() ) {
        result.push_back( alt_text );
    }
    return result;
}

holiday main_menu::get_holiday_from_time()
{
    return ::get_holiday_from_time( 0, true );
}

void main_menu::init_strings()
{
    // ASCII Art
    mmenu_title = load_file( PATH_INFO::title( current_holiday ), _( "Cataclysm: Bright Nights" ) );
    // MOTD
    auto motd = load_file( PATH_INFO::motd(), _( "No message today." ) );

    mmenu_motd.clear();
    for( const std::string &line : motd ) {
        mmenu_motd += ( line.empty() ? " " : line ) + "\n";
    }
    mmenu_motd = colorize( mmenu_motd, c_light_red );

    // Credits
    mmenu_credits.clear();
    read_from_file( PATH_INFO::credits(), [&]( std::istream & stream ) {
        std::string line;
        while( std::getline( stream, line ) ) {
            if( line[0] != '#' ) {
                mmenu_credits += ( line.empty() ? " " : line ) + "\n";
            }
        }
    }, true );

    if( mmenu_credits.empty() ) {
        mmenu_credits = _( "No credits information found." );
    }

    // fill menu with translated menu items
    vMenuItems.clear();
    vMenuItems.emplace_back( pgettext( "Main Menu", "<M|m>OTD" ) );
    vMenuItems.emplace_back( pgettext( "Main Menu", "<N|n>ew Game" ) );
    vMenuItems.emplace_back( pgettext( "Main Menu", "Lo<a|A>d" ) );
    vMenuItems.emplace_back( pgettext( "Main Menu", "<W|w>orld" ) );
    vMenuItems.emplace_back( pgettext( "Main Menu", "Se<t|T>tings" ) );
    vMenuItems.emplace_back( pgettext( "Main Menu", "H<e|E|?>lp" ) );
    vMenuItems.emplace_back( pgettext( "Main Menu", "<C|c>redits" ) );
    vMenuItems.emplace_back( pgettext( "Main Menu", "<Q|q>uit" ) );

    // new game menu items
    vNewGameSubItems.clear();
    vNewGameSubItems.emplace_back( pgettext( "Main Menu|New Game", "C<u|U>stom Character" ) );
    vNewGameSubItems.emplace_back( pgettext( "Main Menu|New Game", "<P|p>reset Character" ) );
    vNewGameSubItems.emplace_back( pgettext( "Main Menu|New Game", "<R|r>andom Character" ) );
    if( !MAP_SHARING::isSharing() ) {
        // "Play Now" function doesn't play well together with shared maps
        vNewGameSubItems.emplace_back( pgettext( "Main Menu|New Game",
                                       "Play Now!  (<D|d>efault Scenario)" ) );
        vNewGameSubItems.emplace_back( pgettext( "Main Menu|New Game", "Play N<o|O>w!" ) );
    }
    vNewGameHints.clear();
    vNewGameHints.emplace_back(
        _( "Allows you to fully customize points pool, scenario, and character's profession, stats, traits, skills and other parameters." ) );
    vNewGameHints.emplace_back( _( "Select from one of previously created character templates." ) );
    vNewGameHints.emplace_back(
        _( "Creates random character, but lets you preview the generated character and the scenario and change character and/or scenario if needed." ) );
    vNewGameHints.emplace_back(
        _( "Puts you right in the game, randomly choosing character's traits, profession, skills and other parameters.  Scenario is fixed to Evacuee." ) );
    vNewGameHints.emplace_back(
        _( "Puts you right in the game, randomly choosing scenario and character's traits, profession, skills and other parameters." ) );
    vNewGameHotkeys.clear();
    vNewGameHotkeys.reserve( vNewGameSubItems.size() );
    for( const std::string &item : vNewGameSubItems ) {
        vNewGameHotkeys.push_back( get_hotkeys( item ) );
    }

    // determine hotkeys from translated menu item text
    vMenuHotkeys.clear();
    for( const std::string &item : vMenuItems ) {
        vMenuHotkeys.push_back( get_hotkeys( item ) );
    }

    vWorldSubItems.clear();
    vWorldSubItems.emplace_back( pgettext( "Main Menu|World", "Show World Mods" ) );
    vWorldSubItems.emplace_back( pgettext( "Main Menu|World", "Edit World Mods" ) );
    vWorldSubItems.emplace_back( pgettext( "Main Menu|World", "Copy World Settings" ) );
    vWorldSubItems.emplace_back( pgettext( "Main Menu|World", "Character to Template" ) );
    vWorldSubItems.emplace_back( pgettext( "Main Menu|World", "Reset World" ) );
    vWorldSubItems.emplace_back( pgettext( "Main Menu|World", "Delete World" ) );
    vWorldSubItems.emplace_back( pgettext( "Main Menu|World", "Convert to V2 Save Format" ) );
    vWorldSubItems.emplace_back( pgettext( "Main Menu|World", "<= Return" ) );

    vWorldHotkeys = { 'm', 'e', 's', 't', 'r', 'd', 'f', 'q' };

    vSettingsSubItems.clear();
    vSettingsSubItems.emplace_back( pgettext( "Main Menu|Settings", "<O|o>ptions" ) );
    vSettingsSubItems.emplace_back( pgettext( "Main Menu|Settings", "Ke<y|Y>bindings" ) );
    vSettingsSubItems.emplace_back( pgettext( "Main Menu|Settings", "A<u|U>topickup" ) );
    vSettingsSubItems.emplace_back( pgettext( "Main Menu|Settings", "Sa<f|F>emode" ) );
    vSettingsSubItems.emplace_back( pgettext( "Main Menu|Settings", "<D|d>istractions" ) );
    vSettingsSubItems.emplace_back( pgettext( "Main Menu|Settings", "Colo<r|R>s" ) );

    vSettingsHotkeys.clear();
    for( const std::string &item : vSettingsSubItems ) {
        vSettingsHotkeys.push_back( get_hotkeys( item ) );
    }

    vdaytip = get_random_tip_of_the_day();
}

void main_menu::load_char_templates()
{
    templates.clear();

    for( std::string path : get_files_from_path( ".template", PATH_INFO::templatedir(), false,
            true ) ) {
        path.erase( path.find( ".template" ), std::string::npos );
        path.erase( 0, path.find_last_of( "\\/" ) + 1 );
        templates.push_back( path );
    }
    std::sort( templates.begin(), templates.end(), localized_compare );
    std::reverse( templates.begin(), templates.end() );
}

bool main_menu::opening_screen()
{
    // set holiday based on local system time
    current_holiday = get_holiday_from_time();

    // Play title music, whoo!
    play_music( "title" );

    world_generator->set_active_world( nullptr );
    world_generator->init();

    get_help().load();
    init_strings();

    if( !assure_dir_exist( PATH_INFO::config_dir() ) ) {
        popup( _( "Unable to make config directory.  Check permissions." ) );
        return false;
    }

    if( !assure_dir_exist( PATH_INFO::user_moddir() ) ) {
        popup( _( "Unable to make user mods directory.  Check permissions." ) );
        return false;
    }

    if( !assure_dir_exist( PATH_INFO::savedir() ) ) {
        popup( _( "Unable to make save directory.  Check permissions." ) );
        return false;
    }

    if( !assure_dir_exist( PATH_INFO::templatedir() ) ) {
        popup( _( "Unable to make templates directory.  Check permissions." ) );
        return false;
    }

    if( !assure_dir_exist( PATH_INFO::user_fontdir() ) ) {
        popup( _( "Unable to make fonts directory.  Check permissions." ) );
        return false;
    }

    if( !assure_dir_exist( PATH_INFO::user_sound() ) ) {
        popup( _( "Unable to make sound directory.  Check permissions." ) );
        return false;
    }

    if( !assure_dir_exist( PATH_INFO::user_gfx() ) ) {
        popup( _( "Unable to make graphics directory.  Check permissions." ) );
        return false;
    }

    std::optional<int> os_bitness = get_os_bitness();
    std::optional<int> game_bitness = game_info::bitness();
    if( os_bitness && *os_bitness == 64 && game_bitness && *game_bitness == 32 ) {
        popup( _(
                   "You are running x32 build of the game on a x64 operating system.  "
                   "This means the game will NOT be able to access all memory, "
                   "and you may experience random out-of-memory crashes.  "
                   "Consider obtaining a x64 build of the game to avoid that, "
                   "but if you *really* want to be running x32 build of the game "
                   "for some reason (or don't have a choice), you may want to lower "
                   "your memory usage by disabling tileset, soundpack and mods "
                   "and increasing autosave frequency."
               ) );
    }

    load_char_templates();

    ctxt.register_cardinal();
    ctxt.register_action( "NEXT_TAB" );
    ctxt.register_action( "PREV_TAB" );
    ctxt.register_action( "PAGE_UP" );
    ctxt.register_action( "PAGE_DOWN" );
    ctxt.register_action( "CONFIRM" );
    ctxt.register_action( "QUIT" );

    // for the menu shortcuts
    ctxt.register_action( "ANY_INPUT" );
    bool start = false;

    avatar &player_character = get_avatar();
    player_character = avatar();

    // Make [Load Game] the default cursor position if there's game save available
    if( !world_generator->all_worldnames().empty() ) {
        sel1 = getopt( main_menu_opts::LOADCHAR );
        sel2 = world_generator->get_world_index( world_generator->last_world_name );
    }

    background_pane background;

    // The entries of the sub menu under the selected tab, in the order of `sel2`.
    const auto entry_rows = [&]() -> std::vector<ec::row> {
        auto rows = std::vector<ec::row> {};
        const auto world_rows = [&]()
        {
            for( const auto &name : world_generator->all_worldnames() ) {
                const auto built_in = name == "TUTORIAL" || name == "DEFENSE";
                rows.push_back( { .id = "world:" + name, .label = string_format( "%s (%d)", name, world_generator->get_world( name )->world_saves.size() ), .color = built_in ? string_from_color( c_light_cyan ) : std::string{} } );
            }
        };
        switch( static_cast<main_menu_opts>( sel1 ) )
        {
            case main_menu_opts::NEWCHAR:
                for( auto index = size_t{ 0 }; index < vNewGameSubItems.size(); ++index ) {
                    rows.push_back( {
                        .id = entry_id( "new_game", new_game_ids, index ), .label = plain_label( vNewGameSubItems[index] ),
                        .description = index < vNewGameHints.size() ? vNewGameHints[index] : std::string{},
                        .hotkey = index < vNewGameHotkeys.size() ? first_hotkey( vNewGameHotkeys[index] ) : std::string{},
                    } );
                }
                break;
            case main_menu_opts::SETTINGS:
                for( auto index = size_t{ 0 }; index < vSettingsSubItems.size(); ++index ) {
                    rows.push_back( {
                        .id = entry_id( "settings", settings_ids, index ), .label = plain_label( vSettingsSubItems[index] ),
                        .hotkey = index < vSettingsHotkeys.size() ? first_hotkey( vSettingsHotkeys[index] ) : std::string{},
                    } );
                }
                break;
            case main_menu_opts::WORLD:
                rows.push_back( { .id = "create_world", .label = _( "Create World" ) } );
                world_rows();
                break;
            case main_menu_opts::LOADCHAR:
                world_rows();
                break;
            default:
                break;
        }
        return rows;
    };
    // The title art over the tabs of the menu, the sub menu of the selected tab or the text it
    // shows, and the tip of the day below.
    const auto menu_view = [&]() -> ec::screen_view {
        namespace views = std::views;
        const auto opt = static_cast<main_menu_opts>( sel1 );
        const auto listed = opt == main_menu_opts::NEWCHAR || opt == main_menu_opts::SETTINGS ||
        opt == main_menu_opts::WORLD || opt == main_menu_opts::LOADCHAR;
        const auto rows = listed ? entry_rows() : std::vector<ec::row> {};
        const auto text = opt == main_menu_opts::MOTD ? mmenu_motd : opt == main_menu_opts::CREDITS ? mmenu_credits :
                          std::string{ _( "Bugs?  Suggestions?  Use links in MOTD to report them." ) };
        auto content = listed ?
                       ec::list( { .id = "main_menu:entries", .rows = rows, .selection = "single", .activate = "main_menu:pick", .empty = opt == main_menu_opts::LOADCHAR ? _( "No world to load." ) : std::string{} } ) :
                       ec::component{ .id = "main_menu:text", .body = ec::text_body{ .markup = text } };
        auto tabs = views::iota( size_t{ 0 }, std::min( vMenuItems.size(), menu_tab_ids.size() ) ) | views::transform( [ & ]( const size_t index )
        {
            return ec::tab_entry{
                .id = menu_tab_ids[index], .label = plain_label( vMenuItems[index] ), .selected = static_cast<int>( index ) == sel1,
                .hotkey = index < vMenuHotkeys.size() ? first_hotkey( vMenuHotkeys[index] ) : std::string{},
            };
        } ) | std::ranges::to<std::vector>();
        const auto has_row = listed && sel2 >= 0 && static_cast<size_t>( sel2 ) < rows.size();
        auto parts = std::vector<ec::component> {};
        if( !mmenu_title.empty() )
        {
            parts.push_back( { .id = "main_menu:banner", .body = ec::text_body{ .markup = join( mmenu_title, "\n" ), .role = "banner" } } );
        }
        parts.push_back( ec::tabs( { .id = "main_menu:tabs", .tabs = std::move( tabs ), .select = "main_menu:tab", .child = std::move( content ) } ) );
        if( current_holiday == holiday::halloween )
        {
            parts.push_back( { .id = "main_menu:spider", .body = ec::text_body{ .markup = halloween_spider(), .role = "banner" } } );
            parts.push_back( { .id = "main_menu:graves", .body = ec::text_body{ .markup = halloween_graves(), .role = "banner" } } );
        }
        auto tip = string_format( _( "Tip of the day: %s" ), vdaytip );
        // Where the tab does not already show it as its text.
        if( opt != main_menu_opts::NEWCHAR && ( listed || opt == main_menu_opts::MOTD || opt == main_menu_opts::CREDITS ) )
        {
            tip = std::string{ _( "Bugs?  Suggestions?  Use links in MOTD to report them." ) } + "\n" + tip;
        }
        parts.push_back( { .id = "main_menu:tip", .body = ec::text_body{ .markup = tip } } );
        return {
            .title = _( "Cataclysm: Bright Nights" ),
            .root = ec::panel( {
                .id = "main_menu", .subtitle = string_format( _( "Version: %s" ), getVersionString() ),
                .child = ec::split( {
                    .id = "main_menu:body", .active = "main_menu:tabs",
                    .children = std::move( parts ),
                } ),
            } ),
            .affordances = {
                ec::invoke_affordance( { .id = "main_menu:tab", .label = _( "Show" ), .args = { .row = ec::row_shape{ .component_id = "main_menu:tabs" } } } ),
                ec::invoke_affordance( { .id = "main_menu:pick", .label = _( "Select" ), .args = { .row = ec::row_shape{ .component_id = "main_menu:entries" } }, .role = "select" } ),
                ec::key_affordance(),
            },
            .focus_component = listed ? "main_menu:entries" : "main_menu:tabs",
            .focus_row = has_row ? rows[sel2].id : menu_tab_ids[std::clamp( sel1, 0, max_menu_opts )],
        };
    };
    const auto screen = ec::screen_scope( ctxt, "main_menu", { .role = "screen", .view = [&]( const ec::boundary_state & ) { return menu_view(); } } );

    bool start_new = false;
    while( !start ) {
        // Refresh in case player created new world or deleted old world
        // Since this is an index for a mutable array, it should always be regenerated instead of modified.
        const size_t last_world_pos = world_generator->get_world_index( world_generator->last_world_name );
        std::string action = ctxt.handle_input();
        input_event sInput = ctxt.get_raw_input();

        // A client shows a tab by its id, as its hotkey does, and moves the cursor to an entry of its
        // sub menu by its row; Enter on the entry runs it, as the native CONFIRM does.
        if( const auto call = ec::invoked( sInput ); call && call->args.row ) {
            action.clear();
            if( call->affordance_id == "main_menu:tab" ) {
                const auto found = std::ranges::find( menu_tab_ids, *call->args.row );
                const auto index = static_cast<int>( std::distance( menu_tab_ids.begin(), found ) );
                if( found != menu_tab_ids.end() && index != sel1 ) {
                    sel1 = index;
                    sel2 = sel1 == getopt( main_menu_opts::LOADCHAR ) ? last_world_pos : 0;
                    on_move();
                    // A client sends the hotkey of the tab as this choice, and BN's opens the help.
                    if( sel1 == getopt( main_menu_opts::HELP ) ) {
                        action = "CONFIRM";
                    }
                }
            } else if( call->affordance_id == "main_menu:pick" ) {
                const auto rows = entry_rows();
                const auto found = std::ranges::find( rows, *call->args.row, &ec::row::id );
                if( found != rows.end() ) {
                    sel2 = static_cast<int>( std::distance( rows.begin(), found ) );
                    action = call->activates ? "CONFIRM" : "";
                }
            }
        }

        // check automatic menu shortcuts
        for( int i = 0; static_cast<size_t>( i ) < vMenuHotkeys.size(); ++i ) {
            for( const std::string &hotkey : vMenuHotkeys[i] ) {
                if( sInput.text == hotkey && sel1 != i ) {
                    sel1 = i;
                    sel2 = i == getopt( main_menu_opts::LOADCHAR ) ? last_world_pos : 0;
                    if( i == getopt( main_menu_opts::HELP ) ) {
                        action = "CONFIRM";
                    } else if( i == getopt( main_menu_opts::QUIT ) ) {
                        action = "QUIT";
                    }
                }
            }
        }
        if( sel1 == getopt( main_menu_opts::SETTINGS ) ) {
            for( int i = 0; static_cast<size_t>( i ) < vSettingsSubItems.size(); ++i ) {
                for( const std::string &hotkey : vSettingsHotkeys[i] ) {
                    if( sInput.text == hotkey ) {
                        sel2 = i;
                        action = "CONFIRM";
                    }
                }
            }
        }
        if( sel1 == getopt( main_menu_opts::NEWCHAR ) ) {
            for( int i = 0; static_cast<size_t>( i ) < vNewGameSubItems.size(); ++i ) {
                for( const std::string &hotkey : vNewGameHotkeys[i] ) {
                    if( sInput.text == hotkey ) {
                        sel2 = i;
                        action = "CONFIRM";
                    }
                }
            }
        }

        // also check special keys
        if( action == "QUIT" ) {
            if( query_yn( _( "Really quit?" ) ) ) {
                quit_by_player_ = true;
                return false;
            }
        } else if( action == "LEFT" || action == "PREV_TAB" ) {
            if( sel1 > 0 ) {
                sel1--;
            } else {
                sel1 = max_menu_opts;
            }
            sel2 = sel1 == getopt( main_menu_opts::LOADCHAR ) ? last_world_pos : 0;
            on_move();
        } else if( action == "RIGHT" || action == "NEXT_TAB" ) {
            if( sel1 < max_menu_opts ) {
                sel1++;
            } else {
                sel1 = 0;
            }
            sel2 = sel1 == getopt( main_menu_opts::LOADCHAR ) ? last_world_pos : 0;
            on_move();
        } else if( action == "UP" || action == "DOWN" ||
                   action == "PAGE_UP" || action == "PAGE_DOWN" ||
                   action == "SCROLL_UP" || action == "SCROLL_DOWN" ) {
            int max_item_count = 0;
            int min_item_val = 0;
            main_menu_opts opt = static_cast<main_menu_opts>( sel1 );
            switch( opt ) {
                case main_menu_opts::LOADCHAR:
                    max_item_count = world_generator->all_worldnames().size();
                    break;
                case main_menu_opts::WORLD:
                    // extra 1 = "Create New World"
                    max_item_count = world_generator->all_worldnames().size() + 1;
                    break;
                case main_menu_opts::NEWCHAR:
                    max_item_count = vNewGameSubItems.size();
                    break;
                case main_menu_opts::SETTINGS:
                    max_item_count = vSettingsSubItems.size();
                    break;
                case main_menu_opts::HELP:
                case main_menu_opts::QUIT:
                default:
                    break;
            }
            if( max_item_count > 0 ) {
                if( action == "UP" || action == "PAGE_UP" || action == "SCROLL_UP" ) {
                    sel2--;
                    if( sel2 < min_item_val ) {
                        sel2 = max_item_count - 1;
                    }
                } else if( action == "DOWN" || action == "PAGE_DOWN" || action == "SCROLL_DOWN" ) {
                    sel2++;
                    if( sel2 >= max_item_count ) {
                        sel2 = min_item_val;
                    }
                }
                on_move();
            }
        } else if( action == "CONFIRM" ) {
            switch( static_cast<main_menu_opts>( sel1 ) ) {
                case main_menu_opts::HELP:
                    get_help().display_help();
                    break;
                case main_menu_opts::QUIT:
                    quit_by_player_ = true;
                    return false;
                case main_menu_opts::SETTINGS:
                    if( sel2 == 0 ) {        /// Options
                        get_options().show( false );
                        // The language may have changed- gracefully handle this.
                        init_strings();
                    } else if( sel2 == 1 ) { /// Keybindings
                        input_context ctxt_default = get_default_mode_input_context();
                        ctxt_default.display_menu();
                    } else if( sel2 == 2 ) { /// Autopickup
                        get_auto_pickup().show();
                    } else if( sel2 == 3 ) { /// Safemode
                        get_safemode().show();
                    } else if( sel2 == 4 ) {
                        get_distraction_manager().show();
                    } else if( sel2 == 5 ) {
                        all_colors.show_gui();
                    }
                    break;
                case main_menu_opts::WORLD:
                    world_tab( sel2 > 0 ? world_generator->all_worldnames().at( sel2 - 1 ) : "" );
                    break;
                case main_menu_opts::LOADCHAR:
                    if( static_cast<std::size_t>( sel2 ) < world_generator->all_worldnames().size() ) {
                        start = load_character_tab( world_generator->all_worldnames().at( sel2 ) );
                    } else {
                        on_error();
                        popup( _( "No world to load." ) );
                    }
                    break;
                case main_menu_opts::NEWCHAR:
                    start = new_character_tab();
                    if( start ) {
                        start_new = true;
                    }
                    break;
                case main_menu_opts::MOTD:
                case main_menu_opts::CREDITS:
                default:
                    break;
            }
        }
    }
    if( start_new && get_scenario() ) {
        add_msg( get_scenario()->description( player_character.male ) );
    }
    return true;
}

bool main_menu::new_character_tab()
{
    std::string selected_template;

    avatar &pc = get_avatar();
    // Preset character templates
    if( sel2 == 1 ) {
        if( templates.empty() ) {
            on_error();
            popup( _( "No templates found!" ) );
            return false;
        }
        while( true ) {
            uilist mmenu( _( "Choose a preset character template" ), {} );
            mmenu.border_color = c_light_gray;
            mmenu.hotkey_color = c_yellow;
            sound_on_move_uilist_callback cb( this );
            mmenu.callback = &cb;

            int opt_val = 0;
            for( const std::string &tmpl : templates ) {
                mmenu.entries.emplace_back( opt_val++, true, MENU_AUTOASSIGN, tmpl );
            }
            mmenu.entries.emplace_back( opt_val++, true, 'q', "<= Return" );
            mmenu.query();
            opt_val = mmenu.ret;
            if( opt_val < 0 || static_cast<size_t>( opt_val ) >= templates.size() ) {
                return false;
            }

            std::string res = query_popup()
                              .context( "LOAD_DELETE_CANCEL" ).default_color( c_light_gray )
                              .message( _( "What to do with template \"%s\"?" ), templates[opt_val] )
                              .option( "LOAD" ).option( "DELETE" ).option( "CANCEL" ).cursor( 0 )
                              .query().action;
            if( res == "DELETE" &&
                query_yn( _( "Are you sure you want to delete %s?" ), templates[opt_val] ) ) {
                const auto path = PATH_INFO::templatedir() + templates[opt_val] + ".template";
                if( !remove_file( path ) ) {
                    popup( _( "Sorry, something went wrong." ) );
                } else {
                    templates.erase( templates.begin() + opt_val );
                }
            } else if( res == "LOAD" ) {
                selected_template = templates[opt_val];
                break;
            }

            if( templates.empty() ) {
                return false;
            }
        }
    }

    on_out_of_scope cleanup( [&pc]() {
        g->gamemode.reset();
        pc = avatar();
        world_generator->set_active_world( nullptr );
    } );
    g->gamemode.reset();

    WORLDINFO *world;
    if( sel2 == 5 || sel2 == 6 ) {
        return false;
    } else {
        // Pick a world, suppressing prompts if it's "play now" mode.
        bool empty_only = sel2 == 3 || sel2 == 4;
        bool show_prompt = !empty_only;
        world = world_generator->pick_world( show_prompt, empty_only );
    }

    if( world == nullptr ) {
        return false;
    }
    try {
        world_generator->set_active_world( world );
        if( !g->get_active_world()->ready_to_load() ) {
            return false;
        }
        g->setup();
    } catch( const calculation::world_in_use & ) {
        popup( _( "The world %s is open in another running game.  Close that one first." ),
               world->world_name );
        return false;
    } catch( const std::exception &err ) {
        debugmsg( "Error: %s", err.what() );
        return false;
    }

    if( g->gamemode ) {
        g->get_active_world()->allow_saves();
        bool success = g->gamemode->init();
        if( success ) {
            cleanup.cancel();
        }
        return success;
    }

    character_type play_type = character_type::CUSTOM;
    switch( sel2 ) {
        case 0:
            play_type = character_type::CUSTOM;
            break;
        case 1:
            play_type = character_type::TEMPLATE;
            break;
        case 2:
            play_type = character_type::RANDOM;
            break;
        case 3:
            play_type = character_type::NOW;
            break;
        case 4:
            play_type = character_type::FULL_RANDOM;
            break;
    }
    if( !pc.create( play_type, selected_template ) ) {
        load_char_templates();
        MAPBUFFER.clear();
        get_primary_overmapbuffer().clear();
        return false;
    }

    if( !g->start_game() ) {
        // The next try must not begin with the records and the morale of this one.
        records_store::discard();
        morale_store::discard();
        return false;
    }
    cleanup.cancel();
    return true;
}

bool main_menu::load_character_tab( const std::string &worldname )
{
    WORLDINFO *world = world_generator->get_world( worldname );
    savegames = world->world_saves;
    if( MAP_SHARING::isSharing() ) {
        auto new_end = std::remove_if( savegames.begin(), savegames.end(), []( const save_t &str ) {
            return str.decoded_name() != MAP_SHARING::getUsername();
        } );
        savegames.erase( new_end, savegames.end() );
    }

    if( savegames.empty() ) {
        on_error();
        //~ %s = world name
        popup( _( "%s has no characters to load!" ), worldname );
        return false;
    }

    uilist mmenu( string_format( _( "Load character from \"%s\"" ), worldname ), {} );
    mmenu.border_color = c_light_gray;
    mmenu.hotkey_color = c_yellow;
    sound_on_move_uilist_callback cb( this );
    mmenu.callback = &cb;
    int opt_val = 0;
    for( const save_t &s : savegames ) {
        mmenu.entries.emplace_back( opt_val++, true, MENU_AUTOASSIGN,
                                    colorize( s.decoded_name(), c_white ) );
    }
    mmenu.entries.emplace_back( opt_val++, true, 'q', "<= Return" );
    mmenu.query();
    opt_val = mmenu.ret;
    if( opt_val < 0 || static_cast<size_t>( opt_val ) >= savegames.size() ) {
        return false;
    }

    avatar &pc = get_avatar();
    on_out_of_scope cleanup( [&pc]() {
        pc = avatar();
        world_generator->set_active_world( nullptr );
    } );

    g->gamemode = nullptr;
    world_generator->last_world_name = world->world_name;
    world_generator->last_character_name = savegames[opt_val].decoded_name();
    world_generator->save_last_world_info();
    try {
        world_generator->set_active_world( world );
        if( !g->get_active_world()->ready_to_load( savegames[opt_val].decoded_name() ) ) {
            return false;
        }
        g->setup();
        if( !g->load( savegames[opt_val] ) ) {
            return false;
        }
    } catch( const calculation::world_in_use & ) {
        popup( _( "The world %s is open in another running game.  Close that one first." ),
               world->world_name );
        return false;
    } catch( const std::exception &err ) {
        debugmsg( "Error: %s", err.what() );
        return false;
    }

    cleanup.cancel();
    return true;
}

void main_menu::world_tab( const std::string &worldname )
{
    // Create world
    if( sel2 == 0 ) {
        world_generator->make_new_world();
        return;
    }

    auto *world = world_generator->get_world( worldname );
    const auto is_v2_world = world->world_save_format == save_format::V2_COMPRESSED_SQLITE3;

    uilist mmenu( string_format( _( "Manage world \"%s\"" ), worldname ), {} );
    mmenu.border_color = c_light_gray;
    mmenu.hotkey_color = c_yellow;
    sound_on_move_uilist_callback cb( this );
    mmenu.callback = &cb;
    for( size_t i = 0; i < vWorldSubItems.size(); i++ ) {
        const auto enabled = !( i == 6 && is_v2_world );
        mmenu.entries.emplace_back( static_cast<int>( i ), enabled, vWorldHotkeys[i], vWorldSubItems[i] );
    }
    mmenu.query();
    int opt_val = mmenu.ret;
    if( opt_val < 0 || static_cast<size_t>( opt_val ) >= vWorldSubItems.size() ) {
        return;
    }

    auto clear_world = [this, &worldname]( bool do_delete ) {
        world_generator->delete_world( worldname, do_delete );
        savegames.clear();
        MAPBUFFER.clear();
        get_primary_overmapbuffer().clear();
        if( do_delete ) {
            sel2 = 0; // reset to create world selection
        }
    };

    auto convert_v2 = [this, &worldname]() {
        world_generator->set_active_world( nullptr );
        savegames.clear();
        MAPBUFFER.clear();
        get_primary_overmapbuffer().clear();
        world_generator->convert_to_v2( worldname );
    };

    switch( opt_val ) {
        case 6: // Convert to V2 Save Format
            if( query_yn(
                    _( "Convert to V2 Save Format? A backup will be created. Conversion may take several minutes." ) ) ) {
                convert_v2();
            }
            break;
        case 5: // Delete World
            if( query_yn( _( "Delete the world and all saves within?" ) ) ) {
                clear_world( true );
            }
            break;
        case 4: // Reset World
            if( query_yn( _( "Remove all saves and regenerate world?" ) ) ) {
                clear_world( false );
            }
            break;
        case 0: // Active World Mods
            world_generator->show_active_world_mods(
                world_generator->get_world( worldname )->active_mod_order );
            break;
        case 1: // Edit World Mods
            if( query_yn( _(
                              "Editing mod list or mod load order may render the world unstable or completely unplayable.  "
                              "It is advised to manually back up world files before proceeding.  "
                              "If you have just started playing, consider creating new world instead.\n"
                              "Proceed?"
                          ) ) ) {
                world_generator->edit_active_world_mods( world );
            }
            break;
        case 2: // Copy World settings
            world_generator->make_new_world( true, worldname );
            break;
        case 3: // Character to Template
            if( load_character_tab( worldname ) ) {
                avatar &pc = get_avatar();
                pc.setID( character_id(), true );
                pc.reset_all_missions();
                pc.character_to_template( pc.name );
                pc = avatar();
                MAPBUFFER.clear();
                get_primary_overmapbuffer().clear();
                load_char_templates();
            }
            break;
        default:
            break;
    }
}

std::string main_menu::halloween_spider()
{
    static const std::string spider =
        "\\ \\ \\/ / / / / / / /\n"
        " \\ \\/\\/ / / / / / /\n"
        "\\ \\/__\\/ / / / / /\n"
        " \\/____\\/ / / / /\n"
        "\\/______\\/ / / /\n"
        "/________\\/ / /\n"
        "__________\\/ /\n"
        "___________\\/\n"
        "        |\n"
        "        |\n"
        "        |\n"
        "        |\n"
        "        |\n"
        "        |\n"
        "        |\n"
        "        |\n"
        "        |\n"
        "        |\n"
        "  , .   |  . ,\n" // NOLINT(cata-text-style)
        "  { | ,--, | }\n" // NOLINT(cata-text-style)
        "   \\\\{~~~~}//\n"
        "  /_/ {<color_c_red>..</color>} \\_\\\n"
        "  { {      } }\n"
        "  , ,      , ."; // NOLINT(cata-text-style)

    return spider;
}

std::string main_menu::halloween_graves()
{
    static const std::string graves =
        "                    _\n"
        "        -q       __(\")_\n"
        "         (\\      \\_  _/\n"
        " .-.   .-''\"'.     |/\n" // NOLINT(cata-text-style)
        "|RIP|  | RIP |   .-.\n"
        "|   |  |     |  |RIP|\n"
        ";   ;  |     | ,'---',"; // NOLINT(cata-text-style)

    return graves;
}
