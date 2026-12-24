#include "bionics_ui.h"

#include <algorithm> //std::min
#include <array>
#include <cstddef>
#include <iterator>
#include <memory>
#include <ranges>
#include <string>
#include <vector>

#include "bionics.h"
#include "catacharset.h"
#include "cata_utility.h"
#include "character.h"
#include "color.h"
#include "engine_client/engine_client_component.h"
#include "utils/enum_conversions.h"
#include "flat_set.h"
#include "game.h"
#include "input.h"
#include "inventory.h"
#include "make_static.h"
#include "engine_client/map_perception.h"
#include "item.h"
#include "options.h"
#include "output.h"
#include "utils/string_formatter.h"
#include "utils/string_id.h"
#include "utils/string_utils.h"
#include "translations.h"
#include "ui.h"
#include "uistate.h"
#include "units.h"

static const std::string flag_SAFE_FUEL_OFF( "SAFE_FUEL_OFF" );
static const flag_id flag_MULTIINSTALL( "MULTIINSTALL" );

// '!', '-' and '=' are uses as default bindings in the menu
const invlet_wrapper
bionic_chars( "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ\"#&()*+./:;@[\\]^_{|}" );

namespace
{
enum bionic_tab_mode {
    TAB_ACTIVE,
    TAB_PASSIVE
};
enum bionic_menu_mode {
    ACTIVATING,
    EXAMINING,
    REASSIGNING
};

std::string sort_mode_str( bionic_ui_sort_mode mode )
{
    switch( mode ) {
        case bionic_ui_sort_mode::nsort:
        case bionic_ui_sort_mode::NONE:
            return _( "None" );
        case bionic_ui_sort_mode::POWER:
            return _( "Power usage" );
        case bionic_ui_sort_mode::NAME:
            return _( "Name" );
        case bionic_ui_sort_mode::INVLET:
            return _( "Manual (shortcut)" );
    }
    return "error";
}

bool is_power_cbm( const bionic_data &data )
{
    return !data.fuel_opts.empty() || data.is_remote_fueled;
}

units::energy bionic_sort_power( const bionic_data &lbd )
{
    return is_power_cbm( lbd ) ? units::energy( -1_kJ * lbd.fuel_efficiency ) :
           lbd.power_activate + lbd.power_over_time;
}

using sorted_bionics = cata::flat_set<bionic *, bionic_sort_less>;

sorted_bionics filtered_bionics( bionic_collection &all_bionics,
                                 bionic_tab_mode mode )
{
    const auto less = bionic_sort_less{uistate.bionic_sort_mode};
    sorted_bionics filtered_entries( less );
    std::set<bionic_id> displayed_bionics;
    for( auto &elem : all_bionics ) {
        if( ( mode == TAB_ACTIVE ) == elem.id->activated && !displayed_bionics.contains( elem.id ) ) {
            filtered_entries.insert( &elem );
            displayed_bionics.insert( elem.id );
        }
    }
    return filtered_entries;
}

bionic_ui_sort_mode pick_sort_mode()
{
    uilist tmenu;
    tmenu.text = _( "Sort bionics by:" );
    tmenu.addentry( 1, true, 'p', sort_mode_str( bionic_ui_sort_mode::POWER ) );
    tmenu.addentry( 2, true, 'n', sort_mode_str( bionic_ui_sort_mode::NAME ) );
    tmenu.addentry( 3, true, 'i', sort_mode_str( bionic_ui_sort_mode::INVLET ) );
    tmenu.addentry( 4, true, 'o', sort_mode_str( bionic_ui_sort_mode::NONE ) );

    tmenu.query();
    switch( tmenu.ret ) {
        case 1:
            return bionic_ui_sort_mode::POWER;
        case 2:
            return bionic_ui_sort_mode::NAME;
        case 3:
            return bionic_ui_sort_mode::INVLET;
        case 4:
            return bionic_ui_sort_mode::NONE;
    }

    return bionic_ui_sort_mode::NONE;
}

/// Returns the bionic menu input context with all menu actions registered.
/// Use it to find the keys that the menu reads as actions.
auto bionics_input_context() -> input_context
{
    auto ctxt = input_context( "BIONICS" );
    ctxt.register_updown();
    ctxt.register_action( "ANY_INPUT" );
    ctxt.register_action( "TOGGLE_EXAMINE" );
    ctxt.register_action( "REASSIGN" );
    ctxt.register_action( "NEXT_TAB" );
    ctxt.register_action( "PREV_TAB" );
    ctxt.register_action( "CONFIRM" );
    ctxt.register_action( "QUIT" );
    ctxt.register_action( "HELP_KEYBINDINGS" );
    ctxt.register_action( "TOGGLE_SAFE_FUEL" );
    ctxt.register_action( "TOGGLE_SPRITE" );
    ctxt.register_action( "TOGGLE_AUTO_START" );
    ctxt.register_action( "SORT" );
    return ctxt;
}

} // namespace

bool bionic_sort_less::operator()( const bionic &lhs, const bionic &rhs ) const
{
    const bionic_data &lbd = lhs.info();
    const bionic_data &rbd = rhs.info();

    switch( mode ) {
        case bionic_ui_sort_mode::nsort:
        case bionic_ui_sort_mode::NONE:
            //use installation order
            return true;
        case bionic_ui_sort_mode::INVLET:
            return lhs.invlet < rhs.invlet;
        case bionic_ui_sort_mode::POWER: {
            units::energy lbd_sort_power = bionic_sort_power( lbd );
            units::energy rbd_sort_power = bionic_sort_power( rbd );
            if( lbd_sort_power != rbd_sort_power ) {
                return lbd_sort_power < rbd_sort_power;
            }
        }
        /* fallthrough */
        case bionic_ui_sort_mode::NAME:
            return localized_compare( lbd.name.translated(), rbd.name.translated() );
    }
    return false;
}

namespace io
{
template<>
std::string enum_to_string<bionic_ui_sort_mode>( bionic_ui_sort_mode mode )
{
    switch( mode ) {
        case bionic_ui_sort_mode::nsort:
        case bionic_ui_sort_mode::NONE:
            return "none";
        case bionic_ui_sort_mode::POWER:
            return "power";
        case bionic_ui_sort_mode::NAME:
            return "name";
        case bionic_ui_sort_mode::INVLET:
            return "invlet";
    }

    return "error";
}
} // namespace io

static bionic *bionic_by_invlet( bionic_collection &bionics, const int ch )
{
    // space is a special case for unassigned
    if( ch == ' ' ) {
        return nullptr;
    }

    for( auto &elem : bionics ) {
        if( elem.invlet == ch ) {
            return &elem;
        }
    }
    return nullptr;
}

char get_free_invlet( bionic_collection &bionics )
{
    // Skip letters bound to a bionic menu action, e.g. `q` (quit)
    const auto free_chars = bionics_input_context().get_available_single_char_hotkeys(
                                bionic_chars.get_allowed_chars() );
    for( auto &inv_char : free_chars ) {
        if( bionic_by_invlet( bionics, inv_char ) == nullptr ) {
            return inv_char;
        }
    }
    return ' ';
}

namespace
{
/// The fuels the bionics of `who` can draw on now, colored as the title bar shows them; empty when
/// there is none. It looks up remote fuel without changing it.
auto available_fuel_text( Character *who ) -> std::string
{
    static const flag_id json_flag_PERPETUAL( "PERPETUAL" );

    std::string fuel_string;
    bool found_fuel = false;
    for( const bionic &bio : *who->my_bionics ) {
        for( const itype_id &fuel : who->get_fuel_available( bio.id ) ) {
            found_fuel = true;
            //TODO!: figure out tname so we don't need this, it's an infinite one
            const item &temp_fuel = *item::spawn_temporary( fuel );
            if( temp_fuel.has_flag( json_flag_PERPETUAL ) ) {
                if( fuel == itype_id( "sunlight" ) && !g->is_in_sunlight( who->bub_pos() ) ) {
                    continue;
                }
                fuel_string += colorize( temp_fuel.tname(), c_green ) + " ";
                continue;
            }
            fuel_string += temp_fuel.tname() + ": " + colorize( who->get_value( fuel.str() ),
                           c_green ) + "/" + std::to_string( who->get_total_fuel_capacity( fuel ) ) + " ";
        }
        if( bio.info().is_remote_fueled && who->has_active_bionic( bio.id ) ) {
            const itype_id rem_fuel = who->find_remote_fuel( true );
            if( !rem_fuel.is_empty() ) {
                const item &tmp_rem_fuel = *item::spawn_temporary( rem_fuel );
                if( tmp_rem_fuel.has_flag( json_flag_PERPETUAL ) ) {
                    fuel_string += colorize( tmp_rem_fuel.tname(), c_green ) + " ";
                } else {
                    fuel_string += tmp_rem_fuel.tname() + ": " + colorize( who->get_value( "rem_" + rem_fuel.str() ),
                                   c_green ) + " ";
                }
                found_fuel = true;
            }
        }
    }
    return found_fuel ? fuel_string : std::string{};
}

/// The bionic power `who` holds, in the largest unit that keeps it whole.
auto bionic_power_text( const Character *who ) -> std::string
{
    std::string power_string;
    const int curr_power = units::to_joule( who->get_power_level() );
    const int kilo = curr_power / units::to_joule( 1_kJ );
    const int joule = ( curr_power % units::to_joule( 1_kJ ) ) / units::to_joule( 1_J );
    if( kilo > 0 ) {
        power_string = std::to_string( kilo );
        if( joule > 0 ) {
            power_string += pgettext( "decimal separator", "." ) + std::to_string( joule );
        }
        power_string += pgettext( "energy unit: kilojoule", "kJ" );
    } else {
        power_string = std::to_string( joule );
        power_string += pgettext( "energy unit: joule", "J" );
    }
    return power_string;
}

} // namespace

//builds the power usage string of a given bionic
static std::string build_bionic_poweronly_string( const bionic &bio )
{
    const bionic_data &bio_data = bio.id.obj();
    std::vector<std::string> properties;

    if( bio_data.power_activate > 0_kJ ) {
        properties.push_back( string_format( _( "%s act" ),
                                             units::display( bio_data.power_activate ) ) );
    }
    if( bio_data.power_deactivate > 0_kJ ) {
        properties.push_back( string_format( _( "%s deact" ),
                                             units::display( bio_data.power_deactivate ) ) );
    }
    if( bio_data.power_trigger > 0_kJ ) {
        properties.push_back( string_format( _( "%s trigger" ),
                                             units::display( bio_data.power_trigger ) ) );
    }
    if( bio_data.kcal_trigger > 0 ) {
        properties.push_back( string_format( _( "%i kcal trigger" ),
                                             bio_data.kcal_trigger ) );
    }
    if( bio_data.charge_time > 0 && bio_data.power_over_time > 0_kJ ) {
        properties.push_back( bio_data.charge_time == 1
                              ? string_format( _( "%s/turn" ), units::display( bio_data.power_over_time ) )
                              : string_format( _( "%s/%d turns" ), units::display( bio_data.power_over_time ),
                                               bio_data.charge_time ) );
    }
    if( bio_data.has_flag( STATIC( flag_id( "BIONIC_TOGGLED" ) ) ) ) {
        properties.emplace_back( bio.powered ? _( "ON" ) : _( "OFF" ) );
    }
    if( bio.incapacitated_time > 0_turns ) {
        properties.emplace_back( _( "(incapacitated)" ) );
    }
    if( !bio.show_sprite ) {
        properties.emplace_back( _( "(hidden)" ) );
    }
    if( !bio.has_flag( flag_SAFE_FUEL_OFF ) && ( !bio.info().fuel_opts.empty() ||
            bio.info().is_remote_fueled ) ) {
        properties.emplace_back( _( "(fuel saving ON)" ) );
    }
    if( bio.is_auto_start_on() && ( !bio.info().fuel_opts.empty() || bio.info().is_remote_fueled ) ) {
        const std::string label = string_format( _( "(auto start < %d %%)" ),
                                  static_cast<int>( bio.get_auto_start_thresh() * 100 ) );
        properties.push_back( label );
    }

    return enumerate_as_string( properties, enumeration_conjunction::none );
}

//generates the string that show how much power a bionic uses
static std::string build_bionic_powerdesc_string( const bionic &bio )
{
    std::string power_desc;
    const std::string power_string = build_bionic_poweronly_string( bio );
    power_desc += bio.id->name.translated();
    if( !power_string.empty() ) {
        power_desc += ", " + power_string;
    }
    return power_desc;
}

namespace
{
/// What the description pane says of a bionic, each part as its own line.
struct bionic_description {
    std::string name = {};
    /// Empty when it uses no power.
    std::string power_usage = {};
    std::string description = {};
    /// Empty unless several of a multi-install bionic, or none, are installed.
    std::string instances = {};
};

auto describe_bionic( const bionic &bio, const Character &who ) -> bionic_description
{
    auto result = bionic_description{ .name = bio.id->name.translated(), .description = bio.id->description.translated() };
    const auto poweronly_string = build_bionic_poweronly_string( bio );
    if( !poweronly_string.empty() ) {
        result.power_usage = string_format( _( "Power usage: %s" ), poweronly_string );
    }
    if( bio.info().has_flag( flag_MULTIINSTALL ) ) {
        const auto count = who.count_bionic_of_type( bio.id );
        if( count != 1 ) {
            result.instances = string_format( vgettext( "You have %d instance of this bionic installed.",
                                              "You have %d instances of this bionic installed.", count ), count );
        }
    }
    return result;
}

/// The body parts the bionic takes slots of, as the description pane lists them.
auto occupied_text( const bionic &bio, const bool each_bp_on_new_line ) -> std::string
{
    return list_occupied_bps( bio.id, _( "This bionic occupies the following body parts:" ),
                              each_bp_on_new_line );
}

} // namespace

//get a text color depending on the power/powering state of the bionic
nc_color get_bionic_text_color( const bionic &bio, const bool isHighlightedBionic )
{
    nc_color type = c_white;
    bool is_power_source = bio.id->has_flag( STATIC( flag_id( "BIONIC_POWER_SOURCE" ) ) );
    if( bio.id->activated ) {
        if( isHighlightedBionic ) {
            if( bio.powered && !is_power_source ) {
                type = h_red;
            } else if( is_power_source && !bio.powered ) {
                type = h_light_cyan;
            } else if( is_power_source && bio.powered ) {
                type = h_light_green;
            } else {
                type = h_light_red;
            }
        } else {
            if( bio.powered && !is_power_source ) {
                type = c_red;
            } else if( is_power_source && !bio.powered ) {
                type = c_light_cyan;
            } else if( is_power_source && bio.powered ) {
                type = c_light_green;
            } else {
                type = c_light_red;
            }
        }
    } else {
        if( isHighlightedBionic ) {
            if( is_power_source ) {
                type = h_light_cyan;
            } else {
                type = h_cyan;
            }
        } else {
            if( is_power_source ) {
                type = c_light_cyan;
            } else {
                type = c_cyan;
            }
        }
    }
    return type;
}

void show_bionics_ui( Character &who )
{
    bionic_collection &bionics = *who.my_bionics;
    sorted_bionics passive = filtered_bionics( bionics, TAB_PASSIVE );
    sorted_bionics active = filtered_bionics( bionics, TAB_ACTIVE );
    bionic *bio_last = nullptr;
    bionic_tab_mode tab_mode = TAB_ACTIVE;

    int cursor = 0;
    bionic_menu_mode menu_mode = ACTIVATING;

    auto ctxt = bionics_input_context();

    // A tab is named by the kind of bionic it lists, and a bionic by its id: filtered_bionics lists
    // each id once, with the count of a multi-install bionic in its description.
    const auto tab_id = []( const bionic_tab_mode mode ) { return mode == TAB_ACTIVE ? "active" : "passive"; };
    const auto bionic_row_id = []( const bionic * bio ) { return "bionic:" + bio->id.str(); };
    const auto screen = engine_client::screen_scope( ctxt, "bionics", { .view = [&]( const engine_client::boundary_state & )
    {
        namespace ec = engine_client;
        const auto &shown = tab_mode == TAB_ACTIVE ? active : passive;
        const auto at = static_cast<size_t>( cursor );
        const auto slots_shown = get_option<bool>( "CBM_SLOTS_ENABLED" );
        auto detail = std::vector<std::string> {};
        if( at < shown.size() ) {
            const auto &bio = *shown[at];
            const auto described = describe_bionic( bio, who );
            detail = { colorize( described.name, c_white ) };
            if( !described.power_usage.empty() ) {
                detail.push_back( colorize( described.power_usage, c_light_gray ) );
            }
            detail.push_back( colorize( described.description, c_light_blue ) );
            if( !described.instances.empty() ) {
                detail.push_back( colorize( described.instances, c_magenta ) );
            }
            if( slots_shown ) {
                detail.push_back( colorize( occupied_text( bio, true ), c_light_gray ) );
            }
        }
        const auto mode_name = menu_mode == REASSIGNING ?
                               remove_color_tags(
                                   _( "Reassigning.  Select a bionic to reassign or press [<color_yellow>SPACE</color>] to cancel." ) )
                               :
                               std::string{ menu_mode == EXAMINING ? _( "Examining" ) : _( "Activating" ) };
        auto stats = std::vector<ec::panel_stat> {
            { .key = "power", .label = _( "Bionic Power" ), .value = bionic_power_text( &who ), .max = string_format( "%ikJ", units::to_kilojoule( who.get_max_power_level() ) ) },
            { .key = "fuel", .label = _( "Available Fuel" ), .value = available_fuel_text( &who ) },
            { .key = "mode", .label = _( "Mode" ), .value = mode_name },
            { .key = "sort", .label = _( "Sort" ), .value = sort_mode_str( uistate.bionic_sort_mode ) },
        };
        if( slots_shown ) {
            for( const bodypart_id &bp : who.get_all_body_parts() ) {
                const auto total = who.get_total_bionics_slots( bp );
                stats.push_back( { .key = "slots:" + bp.id().str(), .label = body_part_name_as_heading( bp->token, 1 ), .value = std::to_string( total - who.get_free_bionics_slots( bp ) ), .max = std::to_string( total ) } );
            }
        }
        const auto tab_of = [&]( const bionic_tab_mode mode, const std::string & label ) {
            return ec::tab_entry{ .id = tab_id( mode ), .label = label, .selected = mode == tab_mode };
        };
        return ec::screen_view{
            .title = trim( _( " BIONICS " ) ),
            .root = ec::panel( {
                .id = "bionics",
                .stats = std::move( stats ),
                .child = ec::tabs( {
                    .id = "bionics:tabs",
                    .tabs = {
                        tab_of( TAB_ACTIVE, string_format( _( "ACTIVE (%i)" ), active.size() ) ),
                        tab_of( TAB_PASSIVE, string_format( _( "PASSIVE (%i)" ), passive.size() ) ),
                    },
                    .select = "bionics:tab",
                    .child = ec::split( {
                        .id = "bionics:body", .relation = "detail",
                        .children = ec::children_of(
                        ec::list( {
                            .id = "bionics:rows",
                            .rows = shown | std::views::transform( [&]( const bionic * bio )
                            {
                                return ec::row{
                                    .id = bionic_row_id( bio ), .label = build_bionic_powerdesc_string( *bio ),
.hotkey = bio->invlet == ' ' ? std::string{} :
                                    std::string( 1, bio->invlet ),
                                    .color = string_from_color( get_bionic_text_color( *bio, false ) ),
                                };
                            } ) | std::ranges::to<std::vector>(),
                            .selection = "single", .activate = "bionics:pick",
                            .empty = tab_mode == TAB_ACTIVE ? _( "No activatable bionics installed." ) : _( "No passive bionics installed." ),
                        } ),
                        ec::component{ .id = "bionics:detail", .body = ec::text_body{ .markup = join( detail, "\n" ) } } ),
                    } ),
                } ),
            } ),
            .affordances = {
                ec::invoke_affordance( { .id = "bionics:tab", .label = _( "Show" ), .args = { .row = ec::row_shape{ .component_id = "bionics:tabs" } } } ),
                ec::invoke_affordance( { .id = "bionics:pick", .label = _( "Select" ), .args = { .row = ec::row_shape{ .component_id = "bionics:rows" } }, .role = "select" } ),
            },
            .focus_component = "bionics:rows",
            .focus_row = at < shown.size() ? bionic_row_id( shown[at] ) : std::string{},
        };
    }
                                                                      } );

    for( ;; ) {
        //track which list we are looking at
        ::sorted_bionics *current_bionic_list = ( tab_mode == TAB_ACTIVE ? &active : &passive );
        cursor = clamp<int>( cursor, 0, current_bionic_list->size() );

#if defined(CATA_ANDROID_APP)
        ctxt.get_registered_manual_keys().clear();
        for( size_t i = 0; i < current_bionic_list->size(); i++ ) {
            ctxt.register_manual_key( ( *current_bionic_list )[i]->invlet,
                                      build_bionic_powerdesc_string( *( *current_bionic_list )[i] ).c_str() );
        }
#endif

        auto action = std::string{ ctxt.handle_input() };
        const int ch = ctxt.get_raw_input().get_first_input();
        bionic *tmp = nullptr;

        // A client shows a tab, or moves the cursor to a bionic; Enter on it is the native CONFIRM, which
        // activates, examines or reassigns it as the menu's mode says.
        if( const auto call = engine_client::invoked( ctxt.get_raw_input() ); call && call->args.row ) {
            const auto &row = *call->args.row;
            if( call->affordance_id == "bionics:tab" ) {
                const auto mode = row == tab_id( TAB_ACTIVE ) ? TAB_ACTIVE : TAB_PASSIVE;
                if( row == tab_id( mode ) && mode != tab_mode ) {
                    tab_mode = mode;
                    cursor = 0;
                }
                continue;
            }
            if( call->affordance_id != "bionics:pick" ) {
                continue;
            }
            const auto found = std::ranges::find( *current_bionic_list, row, bionic_row_id );
            if( found == current_bionic_list->end() ) {
                continue;
            }
            cursor = static_cast<int>( std::distance( current_bionic_list->begin(), found ) );
            if( !call->activates ) {
                continue;
            }
            action = "CONFIRM";
        }

        if( action == "DOWN" ) {
            if( static_cast<size_t>( cursor ) < current_bionic_list->size() - 1 ) {
                cursor++;
            } else {
                cursor = 0;
            }
        } else if( action == "UP" ) {
            if( cursor > 0 ) {
                cursor--;
            } else {
                cursor = current_bionic_list->size() - 1;
            }
        } else if( menu_mode == REASSIGNING ) {
            menu_mode = ACTIVATING;

            if( action == "CONFIRM" && !current_bionic_list->empty() ) {
                auto &bio_list = tab_mode == TAB_ACTIVE ? active : passive;
                tmp = bio_list[cursor];
            } else {
                tmp = bionic_by_invlet( bionics, ch );
            }

            if( tmp == nullptr ) {
                // Selected an non-existing bionic (or Escape, or ...)
                continue;
            }
            const int newch = popup_getkey( _( "%s; enter new letter.  Space to clear.  Esc to cancel." ),
                                            tmp->id->name );
            if( newch == ch || newch == KEY_ESCAPE ) {
                continue;
            }
            if( newch == ' ' ) {
                tmp->invlet = ' ';
                continue;
            }
            if( !bionic_chars.valid( newch ) ) {
                popup( _( "Invalid bionic letter.  Only those characters are valid:\n\n%s" ),
                       bionic_chars.get_allowed_chars() );
                continue;
            }
            bionic *otmp = bionic_by_invlet( bionics, newch );
            if( otmp != nullptr ) {
                std::swap( tmp->invlet, otmp->invlet );
            } else {
                tmp->invlet = newch;
            }
            // TODO: show a message like when reassigning a key to an item?
        } else if( action == "NEXT_TAB" ) {
            cursor = 0;
            if( tab_mode == TAB_ACTIVE ) {
                tab_mode = TAB_PASSIVE;
            } else {
                tab_mode = TAB_ACTIVE;
            }
        } else if( action == "PREV_TAB" ) {
            cursor = 0;
            if( tab_mode == TAB_PASSIVE ) {
                tab_mode = TAB_ACTIVE;
            } else {
                tab_mode = TAB_PASSIVE;
            }
        } else if( action == "REASSIGN" ) {
            menu_mode = REASSIGNING;
        } else if( action == "TOGGLE_EXAMINE" ) {
            // switches between activation and examination
            menu_mode = menu_mode == ACTIVATING ? EXAMINING : ACTIVATING;
        } else if( action == "TOGGLE_SAFE_FUEL" ) {
            auto &bio_list = tab_mode == TAB_ACTIVE ? active : passive;
            if( !current_bionic_list->empty() ) {
                tmp = bio_list[cursor];
                if( !tmp->info().fuel_opts.empty() || tmp->info().is_remote_fueled ) {
                    tmp->toggle_safe_fuel_mod();
                    g->invalidate_main_ui_adaptor();
                } else {
                    popup( _( "You can't toggle fuel saving mode on a non-fueled CBM." ) );
                }
            }
        } else if( action == "TOGGLE_AUTO_START" ) {
            auto &bio_list = tab_mode == TAB_ACTIVE ? active : passive;
            if( !current_bionic_list->empty() ) {
                tmp = bio_list[cursor];
                if( !tmp->info().fuel_opts.empty() || tmp->info().is_remote_fueled ) {
                    tmp->toggle_auto_start_mod();
                    g->invalidate_main_ui_adaptor();
                } else {
                    popup( _( "You can't toggle auto start mode on a non-fueled CBM." ) );
                }
            }

        } else if( action == "TOGGLE_SPRITE" ) {
            auto &bio_list = tab_mode == TAB_ACTIVE ? active : passive;
            if( !current_bionic_list->empty() ) {
                tmp = bio_list[cursor];
                tmp->show_sprite = !tmp->show_sprite;
            }
        } else if( action == "SORT" ) {
            uistate.bionic_sort_mode = pick_sort_mode();
            // FIXME: is there a better way to resort?
            active = filtered_bionics( bionics, TAB_ACTIVE );
            passive = filtered_bionics( bionics, TAB_PASSIVE );
        } else if( action == "CONFIRM" || action == "ANY_INPUT" ) {
            auto &bio_list = tab_mode == TAB_ACTIVE ? active : passive;
            if( action == "CONFIRM" && !current_bionic_list->empty() ) {
                tmp = bio_list[cursor];
            } else {
                tmp = bionic_by_invlet( bionics, ch );
                if( tmp && tmp != bio_last ) {
                    // new bionic selected, update cursor and scroll position
                    int temp_cursor = 0;
                    for( temp_cursor = 0; temp_cursor < static_cast<int>( bio_list.size() ); temp_cursor++ ) {
                        if( bio_list[temp_cursor] == tmp ) {
                            break;
                        }
                    }
                    // if bionic is not found in current list, ignore the attempt to view/activate
                    if( temp_cursor >= static_cast<int>( bio_list.size() ) ) {
                        continue;
                    }
                    //relocate cursor to the bionic that was found
                    cursor = temp_cursor;
                }
            }
            if( !tmp ) {
                // entered a key that is not mapped to any bionic
                continue;
            }
            bio_last = tmp;
            const bionic_id &bio_id = tmp->id;
            const bionic_data &bio_data = bio_id.obj();
            if( menu_mode == ACTIVATING ) {
                if( bio_data.activated ) {
                    if( tmp->powered ) {
                        who.deactivate_bionic( *tmp );
                        if( who.is_avatar() ) { map_perception::acquire(); }
                    } else {
                        bool close_ui = false;
                        who.activate_bionic( *tmp, false, &close_ui );
                        // Another manager input can erase transient illumination.
                        if( who.is_avatar() ) { map_perception::acquire(); }
                        // Clear the menu if we are firing a bionic gun
                        if( close_ui || tmp->ammo_count > 0 ) {
                            break;
                        }
                    }
                    g->invalidate_main_ui_adaptor();
                    if( who.moves < 0 ) {
                        return;
                    }
                    continue;
                } else {
                    popup( _( "You can not activate %s!\n"
                              "To read a description of %s, press '%s'" ), bio_data.name,
                           bio_data.name, ctxt.get_desc( "TOGGLE_EXAMINE" ) );
                }
            } else if( menu_mode == EXAMINING ) {
                // Describing bionics, allow user to jump to description key
                if( action != "CONFIRM" ) {
                    for( size_t i = 0; i < active.size(); i++ ) {
                        if( active[i] == tmp ) {
                            tab_mode = TAB_ACTIVE;
                            cursor = static_cast<int>( i );
                            break;
                        }
                    }
                    for( size_t i = 0; i < passive.size(); i++ ) {
                        if( passive[i] == tmp ) {
                            tab_mode = TAB_PASSIVE;
                            cursor = static_cast<int>( i );
                            break;
                        }
                    }
                }
            }
        } else if( action == "QUIT" ) {
            break;
        }
    }
}
