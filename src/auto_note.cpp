#include "auto_note.h"

#include "cata_utility.h"
#include "color.h"
#include "cursesdef.h"
#include "engine_client/engine_client_component.h"
#include "engine_client/profile_options.h"
#include "filesystem.h"
#include "fstream_utils.h"
#include "game.h"
#include "utils/generic_factory.h"
#include "input.h"
#include "json.h"
#include "mapgen/map_extras.h"
#include "options.h"
#include "output.h"
#include "math/point.h"
#include "translations.h"
#include "utils/string_utils.h"
#include "world.h"

#include <algorithm>
#include <iostream>
#include <memory>
#include <ranges>

namespace
{
namespace ec = engine_client;

/// The components and affordances of the auto notes manager.
constexpr auto notes_extras = "auto_notes:extras";
constexpr auto notes_select = "auto_notes:select";

/// A map extra is named by its id.
auto extra_row_id( const string_id<map_extra> &id ) -> std::string { return "extra:" + id.str(); }
} // namespace

namespace auto_notes
{
void auto_note_settings::clear()
{
    autoNoteEnabled.clear();
    discovered.clear();
}

bool auto_note_settings::save()
{
    world *world = g->get_active_world();
    if( !world->player_file_exist( ".sav" ) ) {
        return true;
    }

    return world->write_to_player_file( ".ano.json", [&]( std::ostream & fstr ) {
        JsonOut jout{ fstr, true };

        jout.start_object();

        jout.member( "enabled" );

        jout.start_array();
        for( const string_id<map_extra> &entry : autoNoteEnabled ) {
            jout.write( entry.str() );
        }
        jout.end_array();

        jout.member( "discovered" );

        jout.start_array();
        for( const string_id<map_extra> &entry : discovered ) {
            jout.write( entry.str() );
        }
        jout.end_array();

        jout.end_object();

    }, _( "auto notes configuration" ) );
}

void auto_note_settings::load()
{
    clear();

    const auto parseJson = [&]( JsonIn & jin ) {
        jin.start_object();

        while( !jin.end_object() ) {
            const std::string name = jin.get_member_name();

            if( name == "enabled" ) {
                jin.start_array();
                while( !jin.end_array() ) {
                    const std::string entry = jin.get_string();
                    autoNoteEnabled.insert( string_id<map_extra> {entry} );
                }
            } else if( name == "discovered" ) {
                jin.start_array();
                while( !jin.end_array() ) {
                    const std::string entry = jin.get_string();
                    discovered.insert( string_id<map_extra> {entry} );
                }
            } else {
                jin.skip_value();
            }

        }
    };

    if( !g->get_active_world()->read_from_player_file_json( ".ano.json", parseJson,
            true ) ) {
        default_initialize();
    }
}

void auto_note_settings::default_initialize()
{
    clear();

    for( auto &extra : MapExtras::mapExtraFactory().get_all() ) {
        if( extra.autonote ) {
            autoNoteEnabled.insert( extra.id );
        }
    }
}

void auto_note_settings::set_discovered( const string_id<map_extra> &mapExtId )
{
    discovered.insert( mapExtId );
}

bool auto_note_settings::was_discovered( const string_id<map_extra> &mapExtId ) const
{
    return discovered.contains( mapExtId );
}

void auto_note_settings::show_gui()
{
    auto_note_manager_gui gui{ };
    gui.show();

    if( gui.was_changed() ) {
        save();
    }
}

bool auto_note_settings::has_auto_note_enabled( const string_id<map_extra> &mapExtId ) const
{
    return autoNoteEnabled.contains( mapExtId );
}

void auto_note_settings::set_auto_note_status( const string_id<map_extra> &mapExtId,
        const bool enabled )
{
    if( enabled ) {
        autoNoteEnabled.insert( mapExtId );
    } else if( has_auto_note_enabled( mapExtId ) ) {
        autoNoteEnabled.erase( mapExtId );
    }
}

auto_note_manager_gui::auto_note_manager_gui()
{
    const auto_note_settings &settings = get_auto_notes_settings();

    for( auto &extra : MapExtras::mapExtraFactory().get_all() ) {
        // Ignore all extras that have autonote disabled in the JSON.
        // This filters out lots of extras users shouldn't see (like "normal")
        if( !extra.autonote ) {
            continue;
        }

        bool isAutoNoteEnabled = settings.has_auto_note_enabled( extra.id );

        mapExtraCache.emplace( extra.id, std::make_pair( extra,
                               isAutoNoteEnabled ) );

        if( settings.was_discovered( extra.id ) ) {
            displayCache.push_back( extra.id );
        }
    }
}

bool auto_note_manager_gui::was_changed() const
{
    return wasChanged;
}

void auto_note_manager_gui::show()
{
    // ===========================================================================
    // If the display cache contains no entries, the player might not have discovered any of
    // the map extras. In this case, we switch to a special state that alerts the user of this
    // in order to avoid confusion a completely empty GUI might normally create.
    const bool emptyMode = displayCache.empty();
    const int cacheSize = static_cast<int>( displayCache.size() );

    int currentLine = 0;

    input_context ctx{ "AUTO_NOTES" };
    ctx.register_action( "QUIT" );
    ctx.register_action( "SWITCH_AUTO_NOTE_OPTION" );
    ctx.register_action( "HELP_KEYBINDINGS" );

    if( !emptyMode ) {
        ctx.register_cardinal();
        ctx.register_action( "CONFIRM" );
        ctx.register_action( "QUIT" );
        ctx.register_action( "ENABLE_MAPEXTRA_NOTE" );
        ctx.register_action( "DISABLE_MAPEXTRA_NOTE" );
        ctx.register_action( "CHANGE_MAPEXTRA_CHARACTER" );
    }

    // The discovered map extras with their map symbol and whether they get a note, and the switch
    // of auto notes itself.
    const auto screen = ec::screen_scope( ctx, "auto_notes", { .role = "screen", .view = [&]( const ec::boundary_state & )
    {
        auto rows = std::vector<ec::row> {};
        for( auto index = 0; index < cacheSize; ++index ) {
            const auto &[extra, enabled] = mapExtraCache.at( displayCache[index] );
            rows.push_back( {
                .id = extra_row_id( displayCache[index] ), .label = extra.name(), .selected = index == currentLine,
                .columns = {
                    { .key = "symbol", .label = _( "Symbol" ), .value = extra.get_symbol(), .color = string_from_color( extra.color ) },
                    {
                        .key = "enabled", .label = _( "Enabled" ),
                        .value = enabled ? pgettext( "auto notes status value", "yes" ) : pgettext( "auto notes status value", "no" ),
                        .color = string_from_color( enabled ? c_green : c_red ),
                    },
                },
                .toggled = enabled,
            } );
        }
        const auto on = get_option<bool>( "AUTO_NOTES" );
        auto affordances = std::vector<ec::affordance> {};
        if( !emptyMode ) {
            affordances.push_back( ec::invoke_affordance( {
                .id = notes_select, .label = _( "Select" ), .args = { .row = ec::row_shape{ .component_id = notes_extras } }, .role = "select",
            } ) );
        }
        return ec::screen_view{
            .title = trim( _( " AUTO NOTES MANAGER " ) ),
            .root = ec::panel( {
                .id = "auto_notes",
                .stats = { { .key = "enabled", .label = _( "Auto notes enabled:" ), .value = on ? _( "True" ) : _( "False" ), .tone = on ? "good" : "bad" } },
                .child = ec::list( {
                    .id = notes_extras, .rows = std::move( rows ), .selection = "single",
.activate = emptyMode ? std::string{} : notes_select,
                    .empty = _( "Discover more special encounters to populate this list" ),
                } ),
            } ),
            .affordances = std::move( affordances ),
            .focus_component = notes_extras,
.focus_row = emptyMode ? std::string{} :
            extra_row_id( displayCache[currentLine] ),
        };
    }
                                                             } );

    while( true ) {
        auto currentAction = std::string{ ctx.handle_input() };

        // A client moves the cursor to a map extra, as the native keys do; Enter on it is the native
        // CONFIRM, which toggles its note.
        if( const auto call = ec::invoked( ctx.get_raw_input() );
            call && call->affordance_id == notes_select && call->args.row && !emptyMode ) {
            currentAction.clear();
            const auto found = std::ranges::find( displayCache, *call->args.row, extra_row_id );
            if( found != displayCache.end() ) {
                currentLine = static_cast<int>( found - displayCache.begin() );
                if( call->activates ) {
                    currentAction = "CONFIRM";
                }
            }
        }

        // Actions that also work with no items to display
        if( currentAction == "SWITCH_AUTO_NOTE_OPTION" ) {
            get_options().get_option( "AUTO_NOTES" ).setNext();

            if( get_option<bool>( "AUTO_NOTES" ) && !get_option<bool>( "AUTO_NOTES_MAP_EXTRAS" ) ) {
                get_options().get_option( "AUTO_NOTES_MAP_EXTRAS" ).setNext();
            }

            engine_client::save_profile_options( { "AUTO_NOTES", "AUTO_NOTES_MAP_EXTRAS" } );
        } else if( currentAction == "QUIT" ) {
            break;
        }

        if( emptyMode ) {
            continue;
        }

        const string_id<map_extra> &currentItem = displayCache[currentLine];
        std::pair<const map_extra, bool> &entry = mapExtraCache[currentItem];

        if( currentAction == "UP" ) {
            if( currentLine > 0 ) {
                --currentLine;
            } else {
                currentLine = cacheSize - 1;
            }
        } else if( currentAction == "DOWN" ) {
            if( currentLine == cacheSize - 1 ) {
                currentLine = 0;
            } else {
                ++currentLine;
            }
        }  else if( currentAction == "ENABLE_MAPEXTRA_NOTE" ) {
            entry.second = true;
            wasChanged = true;
        } else if( currentAction == "DISABLE_MAPEXTRA_NOTE" ) {
            entry.second = false;
            wasChanged = true;
        } else if( currentAction == "CONFIRM" ) {
            entry.second = !entry.second;
            wasChanged = true;
        }
    }

    if( !was_changed() ) {
        return;
    }

    if( query_yn( _( "Save changes?" ) ) ) {
        auto_notes::auto_note_settings &settings = get_auto_notes_settings();

        for( const auto &entry : mapExtraCache ) {
            settings.set_auto_note_status( entry.second.first.id, entry.second.second );
        }
    }
}
} // namespace auto_notes

auto_notes::auto_note_settings &get_auto_notes_settings()
{
    static auto_notes::auto_note_settings staticSettings;
    return staticSettings;
}
