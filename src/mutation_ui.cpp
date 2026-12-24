#include "mutation_ui.h"

#include <algorithm> //std::min
#include <cstddef>
#include <iterator>
#include <memory>
#include <ranges>
#include <string>
#include <unordered_map>
#include <vector>

#include "cata_utility.h"
#include "character.h"
#include "color.h"
#include "engine_client/engine_client_component.h"
#include "enums.h"
#include "input.h"
#include "inventory.h"
#include "mutation.h"
#include "output.h"
#include "popup.h"
#include "utils/string_formatter.h"
#include "utils/string_id.h"
#include "utils/string_utils.h"
#include "translations.h"
#include "value_ptr.h"

// '!' and '=' are uses as default bindings in the menu
const invlet_wrapper
mutation_chars( "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ\"#&()*+./:;@[\\]^_{|}" );

enum class mutation_menu_mode {
    activating,
    examining,
    reassigning,
    hiding,
};
enum class mutation_tab_mode {
    active,
    passive,
    none
};
// needs extensive improvement

static trait_id GetTrait( std::vector<trait_id> active, std::vector<trait_id> passive, int cursor,
                          mutation_tab_mode tab_mode )
{
    trait_id mut_id;
    if( tab_mode == mutation_tab_mode::active ) {
        mut_id = active[cursor];
    } else {
        mut_id = passive[cursor];
    }
    return mut_id;
}

static std::optional<trait_id> trait_by_invlet( const mutation_collection &mutations, int ch )
{
    for( const std::pair<const trait_id, char_trait_data> &mut : mutations ) {
        if( mut.second.key == ch ) {
            return mut.first;
        }
    }
    return std::nullopt;
}

void show_mutations_ui( Character &who )
{
    if( !who.is_avatar() ) {
        // TODO: Implement NPCs activating mutations
        return;
    }

    // Mutation selection UI obscures the terrain,
    // but some mutations may ask to select a tile when activated.
    // As such, we must (de-)activate only after destroying the UI.
    detail::mutations_ui_result res = detail::show_mutations_ui_internal( who );

    switch( res.cmd ) {
        case detail::mutations_ui_cmd::exit:
            break;
        case detail::mutations_ui_cmd::deactivate:
            who.deactivate_mutation( res.mut );
            break;
        case detail::mutations_ui_cmd::activate:
            who.activate_mutation( res.mut );
            break;
    }
}

detail::mutations_ui_result detail::show_mutations_ui_internal( Character &who )
{
    std::vector<trait_id> passive;
    std::vector<trait_id> active;
    for( std::pair<const trait_id, char_trait_data> &mut : who.my_mutations ) {
        if( !mut.first->activated && ! mut.first->transform ) {
            passive.push_back( mut.first );
        } else {
            active.push_back( mut.first );
        }
        // New mutations are initialized with no key at all, so we have to do this here.
        if( mut.second.key == ' ' ) {
            for( const auto &letter : mutation_chars ) {
                if( !trait_by_invlet( who.my_mutations, letter ) ) {
                    mut.second.key = letter;
                    break;
                }
            }
        }
    }

    int cursor = 0;
    mutation_menu_mode menu_mode = mutation_menu_mode::activating;
    mutation_tab_mode tab_mode;
    if( !passive.empty() ) {
        tab_mode = mutation_tab_mode::passive;
    } else if( !active.empty() ) {
        tab_mode = mutation_tab_mode::active;
    } else {
        tab_mode = mutation_tab_mode::none;
    }

    input_context ctxt( "MUTATIONS" );
    ctxt.register_updown();
    ctxt.register_action( "ANY_INPUT" );
    ctxt.register_action( "TOGGLE_EXAMINE" );
    ctxt.register_action( "TOGGLE_SPRITE" );
    ctxt.register_action( "REASSIGN" );
    ctxt.register_action( "NEXT_TAB" );
    ctxt.register_action( "PREV_TAB" );
    ctxt.register_action( "CONFIRM" );
    ctxt.register_action( "HELP_KEYBINDINGS" );
    ctxt.register_action( "QUIT" );
#if defined(CATA_ANDROID_APP)
    for( const auto &p : passive ) {
        ctxt.register_manual_key( who.my_mutations[p].key, p.obj().name() );
    }
    for( const auto &a : active ) {
        ctxt.register_manual_key( who.my_mutations[a].key, a.obj().name() );
    }
#endif

    std::optional<trait_id> examine_id;

    // A tab is named by the kind of mutation it lists, and a mutation by its id.
    const auto tab_id = []( const mutation_tab_mode mode ) { return mode == mutation_tab_mode::active ? "active" : "passive"; };
    const auto trait_row_id = []( const trait_id & id ) { return "trait:" + id.str(); };
    const auto list_of = [&]( const mutation_tab_mode mode ) -> const std::vector<trait_id>
    & { // *NOPAD*
        return mode == mutation_tab_mode::active ? active : passive;
    };
    const auto screen = engine_client::screen_scope( ctxt, "mutations", { .view = [&]( const engine_client::boundary_state & )
    {
        namespace ec = engine_client;
        const auto &shown = tab_mode == mutation_tab_mode::none ? std::vector<trait_id> {} :
                            list_of( tab_mode );
        const auto at = static_cast<size_t>( cursor );
        const auto row_of = [&]( const trait_id & id ) {
            const auto &md = id.obj();
            const auto &td = who.my_mutations.at( id );
            const auto base = who.has_base_trait( id );
            if( tab_mode != mutation_tab_mode::active ) {
                return ec::row{
.id = trait_row_id( id ), .label = md.name(), .hotkey = td.key == ' ' ? std::string{} :
                    std::string( 1, td.key ),
.columns = { { .key = "hidden", .label = _( "Hidden" ), .value = td.show_sprite ? std::string{} : trim( _( " H" ) ) } },
                    .color = string_from_color( base ? c_cyan : c_light_cyan ),
                };
            }
            auto label = md.name();
            if( md.cost > 0 && md.cooldown > 0 ) {
                //~ RU means Resource Units
                label += string_format( _( " - %d RU / %d turns" ), md.cost, md.cooldown );
            } else if( md.cost > 0 ) {
                //~ RU means Resource Units
                label += string_format( _( " - %d RU" ), md.cost );
            } else if( md.cooldown > 0 ) {
                label += string_format( _( " - %d turns" ), md.cooldown );
            }
            if( td.powered ) {
                label += _( " - Active" );
            }
            return ec::row{
.id = trait_row_id( id ), .label = label, .hotkey = td.key == ' ' ? std::string{} :
                std::string( 1, td.key ),
                .color = string_from_color( td.powered ? ( base ? c_green : c_light_green ) : ( base ? c_red : c_light_red ) ),
                .toggled = td.powered,
            };
        };
        const auto tab_of = [&]( const mutation_tab_mode mode, const std::string & label ) {
            return ec::tab_entry{ .id = tab_id( mode ), .label = label, .selected = mode == tab_mode, .enabled = !list_of( mode ).empty() };
        };
        const auto mode_name = menu_mode == mutation_menu_mode::reassigning ?
                               std::string{ _( "Reassigning." ) } + "  " + remove_color_tags(
                                   _( "Select a mutation to reassign or press [<color_yellow>SPACE</color>] to cancel. " ) ) :
                               std::string{ menu_mode == mutation_menu_mode::examining ? _( "Examining" ) :
                                            menu_mode == mutation_menu_mode::hiding ? _( "Hiding" ) : _( "Activating" ) };
        // A letter describes a mutation without moving the cursor while examining.
        const auto described = menu_mode == mutation_menu_mode::examining && examine_id ? examine_id :
                               at < shown.size() ? std::optional{ shown[at] } :
                               std::nullopt;
        return ec::screen_view{
            .title = trim( _( " MUTATIONS " ) ),
            .root = ec::panel( {
                .id = "mutations",
                .stats = { { .key = "mode", .label = _( "Mode" ), .value = mode_name } },
                .child = ec::tabs( {
                    .id = "mutations:tabs",
                    .tabs = { tab_of( mutation_tab_mode::passive, _( "Passive" ) ), tab_of( mutation_tab_mode::active, _( "Active" ) ) },
                    .select = "mutations:tab",
                    .child = ec::split( {
                        .id = "mutations:body", .relation = "detail",
                        .children = ec::children_of(
                        ec::list( {
                            .id = "mutations:rows",
                            .rows = shown | std::views::transform( row_of ) | std::ranges::to<std::vector>(),
                            .selection = "single", .activate = "mutations:pick", .empty = _( "None" ),
                        } ),
                        ec::component{ .id = "mutations:detail", .body = ec::text_body{ .markup = described ? colorize( ( *described )->name(), c_white ) + "\n" + colorize( ( *described )->desc(), c_light_blue ) : std::string{} } } ),
                    } ),
                } ),
            } ),
            .affordances = {
                ec::invoke_affordance( { .id = "mutations:tab", .label = _( "Show" ), .args = { .row = ec::row_shape{ .component_id = "mutations:tabs" } } } ),
                ec::invoke_affordance( { .id = "mutations:pick", .label = _( "Select" ), .args = { .row = ec::row_shape{ .component_id = "mutations:rows" } }, .role = "select" } ),
            },
            .focus_component = "mutations:rows",
            .focus_row = at < shown.size() ? trait_row_id( shown[at] ) : std::string{},
        };
    }
                                                                        } );

    mutations_ui_result ret;
    bool exit = false;
    while( !exit ) {
        bool handled = false;
        auto action = std::string{ ctxt.handle_input() };
        // A client shows a tab, or moves the cursor to a mutation; Enter on it is the native CONFIRM,
        // which activates, examines, reassigns or hides it as the menu's mode says.
        if( const auto call = engine_client::invoked( ctxt.get_raw_input() ); call && call->args.row ) {
            const auto &row = *call->args.row;
            if( call->affordance_id == "mutations:tab" ) {
                const auto mode = row == tab_id( mutation_tab_mode::active ) ? mutation_tab_mode::active :
                                  mutation_tab_mode::passive;
                if( row == tab_id( mode ) && mode != tab_mode && !list_of( mode ).empty() ) {
                    tab_mode = mode;
                    cursor = 0;
                    examine_id = list_of( mode ).front();
                }
                continue;
            }
            if( call->affordance_id != "mutations:pick" || tab_mode == mutation_tab_mode::none ) {
                continue;
            }
            const auto &shown = list_of( tab_mode );
            const auto found = std::ranges::find( shown, row, trait_row_id );
            if( found == shown.end() ) {
                continue;
            }
            cursor = static_cast<int>( std::distance( shown.begin(), found ) );
            examine_id = *found;
            if( !call->activates ) {
                continue;
            }
            action = "CONFIRM";
        }
        const input_event evt = ctxt.get_raw_input();
        if( evt.type == input_event_t::keyboard && !evt.sequence.empty() ) {
            const int ch = evt.get_first_input();
            if( ch == ' ' ) { //skip if space is pressed (space is used as an empty hotkey)
                continue;
            }
            std::optional<trait_id> mut_id = trait_by_invlet( who.my_mutations, ch );
            if( mut_id ) {
                const mutation_branch &mut_data = mut_id->obj();
                switch( menu_mode ) {
                    case mutation_menu_mode::reassigning: {
                        query_popup pop;
                        pop.message( _( "%s; enter new letter." ),
                                     mutation_branch::get_name( *mut_id ) )
                        .context( "POPUP_WAIT" )
                        .allow_cancel( true )
                        .allow_anykey( true );

                        bool pop_exit = false;
                        while( !pop_exit ) {
                            const query_popup::result ret = pop.query();
                            bool pop_handled = false;
                            if( ret.evt.type == input_event_t::keyboard && !ret.evt.sequence.empty() ) {
                                const int newch = ret.evt.get_first_input();
                                if( mutation_chars.valid( newch ) ) {
                                    const std::optional<trait_id> other_mut_id = trait_by_invlet( who.my_mutations, newch );
                                    if( other_mut_id ) {
                                        std::swap( who.my_mutations[*mut_id].key, who.my_mutations[*other_mut_id].key );
                                    } else {
                                        who.my_mutations[*mut_id].key = newch;
                                    }
                                    pop_exit = true;
                                    pop_handled = true;
                                }
                            }
                            if( !pop_handled ) {
                                if( ret.action == "QUIT" ) {
                                    pop_exit = true;
                                } else if( ret.action != "HELP_KEYBINDINGS" &&
                                           ret.evt.type == input_event_t::keyboard ) {
                                    popup( _( "Invalid mutation letter.  Only those characters are valid:\n\n%s" ),
                                           mutation_chars.get_allowed_chars() );
                                }
                            }
                        }

                        menu_mode = mutation_menu_mode::activating;
                        examine_id = std::nullopt;
                        // TODO: show a message like when reassigning a key to an item?
                        break;
                    }
                    case mutation_menu_mode::activating: {
                        const cata::value_ptr<mut_transform> &trans = mut_data.transform;
                        if( mut_data.activated || trans ) {
                            if( who.my_mutations[*mut_id].powered ) {
                                if( trans && !trans->msg_transform.empty() ) {
                                    who.add_msg_if_player( m_neutral, trans->msg_transform );
                                } else {
                                    who.add_msg_if_player( m_neutral, _( "You stop using your %s." ), mut_data.name() );
                                }
                                ret.cmd = mutations_ui_cmd::deactivate;
                                ret.mut = *mut_id;
                                exit = true;
                            } else if( can_use_mutation_warn( *mut_id, who ) ) {
                                if( trans && !trans->msg_transform.empty() ) {
                                    who.add_msg_if_player( m_neutral, trans->msg_transform );
                                } else {
                                    who.add_msg_if_player( m_neutral, _( "You activate your %s." ), mut_data.name() );
                                }
                                ret.cmd = mutations_ui_cmd::activate;
                                ret.mut = *mut_id;
                                exit = true;
                            } else {
                                popup( _( "You feel like using your %s would kill you!" ),
                                       mut_data.name() );
                            }
                        } else {
                            popup( _( "You cannot activate %s!  To read a description of "
                                      "%s, press '!'." ),
                                   mut_data.name(), mut_data.name() );
                        }
                        break;
                    }
                    case mutation_menu_mode::examining:
                        // Describing mutations, not activating them!
                        examine_id = mut_id;
                        break;
                    case mutation_menu_mode::hiding:
                        who.my_mutations[*mut_id].show_sprite = !who.my_mutations[*mut_id].show_sprite;
                        break;
                }
                handled = true;
            } else if( mutation_chars.valid( ch ) ) {
                handled = true;
            }
        }
        if( !handled ) {

            // Essentially, up-down navigation adapted from the bionics_ui.cpp, with a bunch of extra workarounds to keep functionality

            if( action == "DOWN" ) {

                int lowerlim;

                if( tab_mode == mutation_tab_mode::passive ) {
                    lowerlim = static_cast<int>( passive.size() ) - 1;
                } else if( tab_mode == mutation_tab_mode::active ) {
                    lowerlim = static_cast<int>( active.size() ) - 1;
                } else {
                    continue;
                }

                if( cursor < lowerlim ) {
                    cursor++;
                } else {
                    cursor = 0;
                }

                examine_id = GetTrait( active, passive, cursor, tab_mode );

            } else if( action == "UP" ) {

                int lim;
                if( tab_mode == mutation_tab_mode::passive ) {
                    lim = passive.size() - 1;
                } else if( tab_mode == mutation_tab_mode::active ) {
                    lim = active.size() - 1;
                } else {
                    continue;
                }
                if( cursor > 0 ) {
                    cursor--;
                } else {
                    cursor = lim;
                }
                examine_id = GetTrait( active, passive, cursor, tab_mode );
            } else if( action == "NEXT_TAB" || action == "PREV_TAB" ) {
                if( tab_mode == mutation_tab_mode::active && !passive.empty() ) {
                    tab_mode = mutation_tab_mode::passive;
                } else if( tab_mode == mutation_tab_mode::passive && !active.empty() ) {
                    tab_mode = mutation_tab_mode::active;
                } else {
                    continue;
                }
                cursor = 0;
                examine_id = GetTrait( active, passive, cursor, tab_mode );
            } else if( action == "CONFIRM" ) {
                trait_id mut_id;
                if( tab_mode == mutation_tab_mode::active ) {
                    mut_id = active[cursor];
                } else if( tab_mode == mutation_tab_mode::passive ) {
                    mut_id = passive[cursor];
                } else {
                    continue;
                }
                if( !mut_id.is_null() ) {
                    const mutation_branch &mut_data = mut_id.obj();
                    switch( menu_mode ) {
                        case mutation_menu_mode::reassigning: {
                            query_popup pop;
                            pop.message( _( "%s; enter new letter." ),
                                         mutation_branch::get_name( mut_id ) )
                            .context( "POPUP_WAIT" )
                            .allow_cancel( true )
                            .allow_anykey( true );

                            bool pop_exit = false;
                            while( !pop_exit ) {
                                const query_popup::result ret = pop.query();
                                bool pop_handled = false;
                                if( ret.evt.type == input_event_t::keyboard && !ret.evt.sequence.empty() ) {
                                    const int newch = ret.evt.get_first_input();
                                    if( mutation_chars.valid( newch ) ) {
                                        const std::optional<trait_id> other_mut_id = trait_by_invlet( who.my_mutations, newch );
                                        if( other_mut_id ) {
                                            std::swap( who.my_mutations[mut_id].key, who.my_mutations[*other_mut_id].key );
                                        } else {
                                            who.my_mutations[mut_id].key = newch;
                                        }
                                        pop_exit = true;
                                        pop_handled = true;
                                    } else if( newch == ' ' ) {
                                        who.my_mutations[mut_id].key = newch;
                                        pop_exit = true;
                                        pop_handled = true;
                                    }
                                }
                                if( !pop_handled ) {
                                    if( ret.action == "QUIT" ) {
                                        pop_exit = true;
                                    } else if( ret.action != "HELP_KEYBINDINGS" &&
                                               ret.evt.type == input_event_t::keyboard ) {
                                        popup( _( "Invalid mutation letter.  Only those characters are valid:\n\n%s" ),
                                               mutation_chars.get_allowed_chars() );
                                    }
                                }
                            }

                            menu_mode = mutation_menu_mode::activating;
                            examine_id = std::nullopt;
                            // TODO: show a message like when reassigning a key to an item?
                            break;
                        }
                        case mutation_menu_mode::activating: {
                            if( mut_data.activated ) {
                                if( who.my_mutations[mut_id].powered ) {
                                    who.add_msg_if_player( m_neutral, _( "You stop using your %s." ), mut_data.name() );

                                    who.deactivate_mutation( mut_id );
                                    // Action done, leave screen
                                    exit = true;
                                } else if( ( !mut_data.hunger || who.get_kcal_percent() >= 0.8f ) &&
                                           ( !mut_data.thirst || who.get_thirst() <= 400 ) &&
                                           ( !mut_data.fatigue || who.get_fatigue() <= 400 ) ) {
                                    who.add_msg_if_player( m_neutral, _( "You activate your %s." ), mut_data.name() );

                                    who.activate_mutation( mut_id );
                                    // Action done, leave screen
                                    exit = true;
                                } else {
                                    popup( _( "You don't have enough in you to activate your %s!" ), mut_data.name() );
                                }
                            } else {
                                popup( _( "You cannot activate %s!  To read a description of "
                                          "%s, press '!'." ),
                                       mut_data.name(), mut_data.name() );
                            }
                            break;
                        }
                        case mutation_menu_mode::examining:
                            // Describing mutations, not activating them!
                            examine_id = mut_id;
                            break;
                        case mutation_menu_mode::hiding:
                            who.my_mutations[mut_id].show_sprite = !who.my_mutations[mut_id].show_sprite;
                            break;
                    }
                }
            } else if( action == "REASSIGN" ) {
                menu_mode = mutation_menu_mode::reassigning;
                examine_id = std::nullopt;
            } else if( action == "TOGGLE_EXAMINE" ) {
                // switches between activation and examination
                menu_mode = menu_mode == mutation_menu_mode::activating ?
                            mutation_menu_mode::examining : mutation_menu_mode::activating;
                examine_id = std::nullopt;
            } else if( action == "TOGGLE_SPRITE" ) {
                menu_mode = mutation_menu_mode::hiding;
                examine_id = std::nullopt;
            } else if( action == "QUIT" ) {
                ret.cmd = mutations_ui_cmd::exit;
                exit = true;
            }
        }
    }

    return ret;
}
