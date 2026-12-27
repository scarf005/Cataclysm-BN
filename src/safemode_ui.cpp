#include "safemode_ui.h"

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <array>
#include <memory>
#include <optional>
#include <ranges>
#include <string>
#include <utility>

#include "avatar.h"
#include "cata_utility.h"
#include "color.h"
#include "cursesdef.h"
#include "debug.h"
#include "engine_client/engine_client_component.h"
#include "engine_client/profile_options.h"
#include "engine_client/settings_filter.h"
#include "filesystem.h"
#include "fstream_utils.h"
#include "game.h"
#include "input.h"
#include "json.h"
#include "monstergenerator.h"
#include "mtype.h"
#include "options.h"
#include "output.h"
#include "utils/path_info.h"
#include "math/point.h"
#include "utils/string_formatter.h"
#include "string_input_popup.h"
#include "utils/string_utils.h"
#include "translations.h"
#include "world.h"

namespace
{
namespace ec = engine_client;

/// The components and affordances of the rule editor.
constexpr auto safemode_tabs = "safemode:tabs";
constexpr auto safemode_rules = "safemode:rules";
constexpr auto safemode_editor = "safemode:editor";
constexpr auto safemode_tab = "safemode:tab";
constexpr auto safemode_select = "safemode:select";
constexpr auto safemode_set = "safemode:set";

/// A rule is named by its number on its page, as the native `#` column shows it.
auto rule_row_id( const int index ) -> std::string { return "rule:" + std::to_string( index + 1 ); }

/// The id a client names each attitude a rule can match by.
struct attitude_name {
    Attitude attitude;
    const char *id;
};
constexpr auto attitude_names = std::array
{
    attitude_name{ Attitude::A_HOSTILE, "hostile" },
    attitude_name{ Attitude::A_NEUTRAL, "neutral" },
    attitude_name{ Attitude::A_FRIENDLY, "friendly" },
    attitude_name{ Attitude::A_ANY, "any" },
};
auto attitude_id( const Attitude attitude ) -> std::string
{
    const auto found = std::ranges::find( attitude_names, attitude, &attitude_name::attitude );
    return found == attitude_names.end() ? std::string{} :
           found->id;
}
} // namespace

safemode &get_safemode()
{
    static safemode single_instance;
    return single_instance;
}

void safemode::show()
{
    show( _( " SAFE MODE MANAGER " ), true );
}

std::string safemode::npc_type_name()
{
    static std::string name = "human";
    return name;
}

void safemode::show( const std::string &custom_name_in, bool is_safemode_in )
{
    auto global_rules_old = global_rules;
    auto character_rules_old = character_rules;

    enum Columns : int {
        COLUMN_RULE,
        COLUMN_ATTITUDE,
        COLUMN_PROXIMITY,
        COLUMN_WHITE_BLACKLIST,
        COLUMN_CATEGORY
    };

    const auto num_columns = COLUMN_CATEGORY + 1;

    int tab = GLOBAL_TAB;
    int line = 0;
    int column = 0;
    bool changes_made = false;
    input_context ctxt( "SAFEMODE" );
    ctxt.register_cardinal();
    ctxt.register_action( "CONFIRM" );
    ctxt.register_action( "QUIT" );
    ctxt.register_action( "NEXT_TAB" );
    ctxt.register_action( "PREV_TAB" );
    ctxt.register_action( "ADD_DEFAULT_RULESET" );
    ctxt.register_action( "ADD_RULE" );
    ctxt.register_action( "REMOVE_RULE" );
    ctxt.register_action( "COPY_RULE" );
    ctxt.register_action( "ENABLE_RULE" );
    ctxt.register_action( "DISABLE_RULE" );
    ctxt.register_action( "MOVE_RULE_UP" );
    ctxt.register_action( "MOVE_RULE_DOWN" );
    ctxt.register_action( "TEST_RULE" );
    ctxt.register_action( "HELP_KEYBINDINGS" );

    if( is_safemode_in ) {
        ctxt.register_action( "SWITCH_SAFEMODE_OPTION" );
        ctxt.register_action( "SWAP_RULE_GLOBAL_CHAR" );
    }

    // The page a character's rules are on until a character is loaded: it takes no edit.
    const auto locked = [&]() { return tab == CHARACTER_TAB && g->u.name.empty(); };
    const auto tab_ids = std::array{ "global", "character" };
    // The rules of the shown page beside an editor of the one under the cursor, under the pages as
    // tabs, and the switch of safe mode itself.
    const auto rule_label = []( const auto & entry ) -> std::string {
        return entry.rule.empty() ? _( "<empty rule>" ) : entry.rule;
    };
    auto search = ec::settings_filter( "safemode:filter" );
    const auto safemode_view = [&]() -> ec::screen_view {
        static const auto no_rules = std::vector<rules_class> {};
        const auto &current_tab = locked() ? no_rules : tab == GLOBAL_TAB ? global_rules : character_rules;
        auto rows = std::vector<ec::row> {};
        for( auto index = 0; index < static_cast<int>( current_tab.size() ); ++index )
        {
            if( !search.visible( index ) ) {
                continue;
            }
            const auto &entry = current_tab[index];
            rows.push_back( {
                .id = rule_row_id( index ), .label = rule_label( entry ),
                .selected = index == line,
                .columns = {
                    {
                        .key = "attitude", .label = _( "Attitude" ), .value = entry.category == Categories::HOSTILE_SPOTTED ?
                        Creature::get_attitude_ui_data( entry.attitude ).first.translated() : "---", .color = {},
                    },
                    {
                        .key = "proximity", .label = _( "Dist" ), .value = entry.category == Categories::SOUND || !entry.whitelist ?
                        std::to_string( entry.proximity ) : "---", .color = {},
                    },
                    { .key = "list", .label = _( "B/W" ), .value = entry.whitelist ? _( "Whitelist" ) : _( "Blacklist" ), .color = {} },
                    {
                        .key = "category", .label = pgettext( "category", "Cat" ),
                        .value = entry.category == Categories::SOUND ? _( "Sound" ) : _( "Hostile" ), .color = {},
                    },
                },
.color = entry.active ? std::string{} : string_from_color( c_light_gray ), .toggled = entry.active,
            } );
        }
        const auto has_rule = !search.no_matches() && line >= 0 && line < static_cast<int>( current_tab.size() );
        auto parts = ec::children_of( search.list( {
            .id = safemode_rules, .rows = std::move( rows ), .selection = "single", .activate = safemode_select,
            .empty = locked() ? _( "Please load a character first to use this page!" ) : empty() ?
            string_format( "%s\n%s\n%s", _( "Safe Mode manager currently inactive." ),
                           _( "Default rules are used.  Add a rule to activate." ),
                           _( "Press ~ to add a default ruleset to get started." ) ) : std::string{},
        } ) );
        if( has_rule )
        {
            const auto &entry = current_tab[line];
            auto fields = std::vector<ec::form_field> {
                { .id = "rule", .label = _( "Safe Mode Rule:" ), .value = entry.rule },
                { .id = "active", .label = _( "Enabled" ), .value = entry.active ? "true" : "false", .type = "bool" },
                {
                    .id = "attitude", .label = _( "Attitude" ), .value = attitude_id( entry.attitude ), .type = "select",
                    .options = attitude_names | std::views::transform( []( const attitude_name & name )
                    {
                        return ec::form_option{ .id = name.id, .label = Creature::get_attitude_ui_data( name.attitude ).first.translated() };
                    } ) | std::ranges::to<std::vector>(),
                },
            };
            // The native editor sets a distance only where the rule uses one.
            if( entry.category == SOUND || !entry.whitelist ) {
                fields.push_back( {
                    .id = "proximity", .label = _( "Proximity Distance (0=max view distance)" ),
                    .description = _( "Option: " ) + std::to_string( get_option<int>( "SAFEMODEPROXIMITY" ) ) + " " +
                    get_options().get_option( "SAFEMODEPROXIMITY" ).getDefaultText(),
                    .value = std::to_string( entry.proximity ), .type = "integer", .max_length = 3, .min = 0, .max = 999,
                } );
            }
            fields.push_back( {
                .id = "list", .label = _( "B/W" ), .value = entry.whitelist ? "whitelist" : "blacklist", .type = "select",
                .options = { { .id = "whitelist", .label = _( "Whitelist" ) }, { .id = "blacklist", .label = _( "Blacklist" ) } },
            } );
            fields.push_back( {
                .id = "category", .label = pgettext( "category", "Cat" ), .value = entry.category == SOUND ? "sound" : "hostile",
                .type = "select", .options = { { .id = "hostile", .label = _( "Hostile" ) }, { .id = "sound", .label = _( "Sound" ) } },
            } );
            parts.push_back( { .id = safemode_editor, .affordances = { safemode_set }, .body = ec::form_body{ .fields = std::move( fields ) } } );
        }
        const auto enabled = get_option<bool>( "SAFEMODE" );
        // LEFT and RIGHT pick what CONFIRM edits.
        const auto column_names = std::array<std::string, 5> { _( "Rules" ), _( "Attitude" ), _( "Dist" ), _( "B/W" ), pgettext( "category", "Cat" ) };
        return {
            .title = trim( custom_name_in ),
            .root = ec::panel( {
                .id = "safemode:panel",
                .stats = { { .key = "enabled", .label = _( "Safe Mode enabled:" ), .value = enabled ? _( "True" ) : _( "False" ), .tone = enabled ? "good" : "bad" }, { .key = "column", .label = _( "Column" ), .value = column_names[column] } },
                .child = ec::tabs( {
                    .id = safemode_tabs,
                    .tabs = {
                        { .id = tab_ids[GLOBAL_TAB], .label = remove_color_tags( shortcut_text( c_white, _( "[<Global>]" ) ) ), .selected = tab == GLOBAL_TAB },
                        { .id = tab_ids[CHARACTER_TAB], .label = remove_color_tags( shortcut_text( c_white, _( "[<Character>]" ) ) ), .selected = tab == CHARACTER_TAB },
                    },
                    .select = safemode_tab,
                    .child = ec::split( { .id = "safemode", .relation = "detail", .active = safemode_rules, .children = std::move( parts ) } ),
                } ),
            } ),
            .affordances = {
                search.offer(),
                ec::invoke_affordance( { .id = safemode_tab, .label = _( "Show" ), .args = { .row = ec::row_shape{ .component_id = safemode_tabs } } } ),
                ec::invoke_affordance( { .id = safemode_select, .label = _( "Select" ), .args = { .row = ec::row_shape{ .component_id = safemode_rules } }, .role = "select" } ),
                ec::invoke_affordance( {
                    .id = safemode_set, .label = _( "Edit" ),
                    .args = { .row = ec::row_shape{ .component_id = safemode_editor }, .text = ec::text_shape{} },
                    .enabled = has_rule,
                } ),
            },
            .focus_component = safemode_rules,
            .focus_row = has_rule ? rule_row_id( line ) : std::string{},
        };
    };
    const auto screen = ec::screen_scope( ctxt, "safemode", { .role = "screen", .view = [&]( const ec::boundary_state & ) { return safemode_view(); } } );

    while( true ) {
        // Without a loaded character the page holds no rules.
        if( locked() ) {
            character_rules.clear();
        }
        auto &current_tab = ( tab == GLOBAL_TAB ) ? global_rules : character_rules;
        if( search.active() ) {
            search.refresh( current_tab | std::views::transform( rule_label ) | std::ranges::to<std::vector>(),
                            line );
        }

        auto action = std::string{ ctxt.handle_input() };

        // A client shows a page or moves the cursor to a rule, as the native keys do; Enter on a rule
        // is the native CONFIRM, and the editor sets a column of the rule under the cursor directly.
        if( const auto call = ec::invoked( ctxt.get_raw_input() ); search.read( call ) ) {
            continue;
        } else if( call && call->args.row ) {
            const auto &row = *call->args.row;
            const auto &id = call->affordance_id;
            action.clear();
            if( id == safemode_tab ) {
                search.clear();
                if( const auto found = std::ranges::find( tab_ids, row ); found != tab_ids.end() ) {
                    tab = static_cast<int>( found - tab_ids.begin() );
                    line = 0;
                }
            } else if( locked() ) {
                // Only a loaded game edits the character's rules.
            } else if( id == safemode_select ) {
                const auto at = std::views::iota( 0, static_cast<int>( current_tab.size() ) );
                if( const auto found = std::ranges::find( at, row, rule_row_id ); found != at.end() ) {
                    line = *found;
                    if( call->activates ) {
                        action = "CONFIRM";
                    }
                }
            } else if( id == safemode_set && call->args.text && !current_tab.empty() ) {
                auto &entry = current_tab[line];
                const auto &text = *call->args.text;
                changes_made = true;
                if( row == "rule" ) {
                    entry.rule = wildcard_trim_rule( text );
                } else if( row == "active" ) {
                    action = text == "true" ? "ENABLE_RULE" : "DISABLE_RULE";
                } else if( row == "attitude" ) {
                    const auto found = std::ranges::find( attitude_names, text, []( const attitude_name & name ) {
                        return std::string{ name.id };
                    } );
                    entry.attitude = found != attitude_names.end() ? found->attitude : entry.attitude;
                } else if( row == "proximity" && ( entry.category == SOUND || !entry.whitelist ) ) {
                    // The option checks the distance, as it does the native prompt's.
                    auto temp_option = get_options().get_option( "SAFEMODEPROXIMITY" );
                    temp_option.setValue( text );
                    entry.proximity = atoi( temp_option.getValue().c_str() );
                } else if( row == "list" ) {
                    entry.whitelist = text == "whitelist";
                } else if( row == "category" ) {
                    entry.category = text == "sound" ? SOUND : HOSTILE_SPOTTED;
                }
            }
        }

        if( action == "NEXT_TAB" || action == "PREV_TAB" || action == "ADD_RULE" ||
            action == "ADD_DEFAULT_RULESET" ) {
            search.clear();
        } else if( search.navigate( action, line ) ) {
            continue;
        }

        if( action == "NEXT_TAB" ) {
            tab++;
            if( tab >= MAX_TAB ) {
                tab = 0;
            }
            line = 0;
        } else if( action == "PREV_TAB" ) {
            tab--;
            if( tab < 0 ) {
                tab = MAX_TAB - 1;
            }
            line = 0;
        } else if( action == "QUIT" ) {
            break;
        } else if( locked() || ( search.no_matches() && action != "SWITCH_SAFEMODE_OPTION" ) ) {
            continue;
        } else if( action == "DOWN" ) {
            line++;
            if( line >= static_cast<int>( current_tab.size() ) ) {
                line = 0;
            }
        } else if( action == "UP" ) {
            line--;
            if( line < 0 ) {
                line = current_tab.size() - 1;
            }
        } else if( action == "ADD_DEFAULT_RULESET" ) {
            changes_made = true;
            current_tab.emplace_back( "*", true, false, Attitude::A_HOSTILE,
                                      get_option<int>( "SAFEMODEPROXIMITY" )
                                      , HOSTILE_SPOTTED );
            current_tab.emplace_back( "*", true, true, Attitude::A_HOSTILE, 5, SOUND );
            line = current_tab.size() - 1;
        } else if( action == "ADD_RULE" ) {
            changes_made = true;
            current_tab.emplace_back( "", true, false, Attitude::A_HOSTILE,
                                      get_option<int>( "SAFEMODEPROXIMITY" ), HOSTILE_SPOTTED );
            line = current_tab.size() - 1;
        } else if( action == "REMOVE_RULE" && !current_tab.empty() ) {
            changes_made = true;
            current_tab.erase( current_tab.begin() + line );
            if( line > static_cast<int>( current_tab.size() ) - 1 ) {
                line--;
            }
            if( line < 0 ) {
                line = 0;
            }
        } else if( action == "COPY_RULE" && !current_tab.empty() ) {
            changes_made = true;
            current_tab.push_back( current_tab[line] );
            line = current_tab.size() - 1;
        } else if( action == "SWAP_RULE_GLOBAL_CHAR" && !current_tab.empty() ) {
            if( ( tab == GLOBAL_TAB && !g->u.name.empty() ) || tab == CHARACTER_TAB ) {
                changes_made = true;
                //copy over
                auto &temp_rules_from = ( tab == GLOBAL_TAB ) ? global_rules : character_rules;
                auto &temp_rules_to = ( tab == GLOBAL_TAB ) ? character_rules : global_rules;

                temp_rules_to.push_back( temp_rules_from[line] );

                //remove old
                temp_rules_from.erase( temp_rules_from.begin() + line );
                line = temp_rules_to.size() - 1;
                tab = ( tab == GLOBAL_TAB ) ? CHARACTER_TAB : GLOBAL_TAB;
            }
        } else if( action == "CONFIRM" && !current_tab.empty() ) {
            changes_made = true;
            if( column == COLUMN_RULE ) {
                const auto examples = current_tab[line].category == Categories::SOUND ?
                                      _(
                                          "* is used as a Wildcard.  A few Examples:\n"
                                          "\n"
                                          "footsteps      matches the sound name exactly\n"
                                          "a loud ba*     matches sounds beginning with 'a loud ba'\n"
                                          "*losion!       matches sounds ending with 'losion!'\n"
                                          "a *oud*ba*     multiple * are allowed\n"
                                          "*LoU*bA*       case insensitive search" ) :
                                      _(
                                          "* is used as a Wildcard.  A few Examples:\n"
                                          "\n"
                                          "human          matches every NPC\n"
                                          "zombie         matches the monster name exactly\n"
                                          "acidic zo*     matches monsters beginning with 'acidic zo'\n"
                                          "*mbie          matches monsters ending with 'mbie'\n"
                                          "*cid*zo*ie     multiple * are allowed\n"
                                          "AcI*zO*iE      case insensitive search" );
                current_tab[line].rule = wildcard_trim_rule( string_input_popup()
                                         .title( _( "Safe Mode Rule:" ) )
                                         .description( examples )
                                         .width( 30 )
                                         .text( current_tab[line].rule )
                                         .query_string() );
            } else if( column == COLUMN_WHITE_BLACKLIST ) {
                current_tab[line].whitelist = !current_tab[line].whitelist;
            } else if( column == COLUMN_CATEGORY ) {
                if( current_tab[line].category == HOSTILE_SPOTTED ) {
                    current_tab[line].category = SOUND;
                } else if( current_tab[line].category == SOUND ) {
                    current_tab[line].category = HOSTILE_SPOTTED;
                }
            } else if( column == COLUMN_ATTITUDE ) {
                auto &attitude = current_tab[line].attitude;
                switch( attitude ) {
                    case Attitude::A_HOSTILE:
                        attitude = Attitude::A_NEUTRAL;
                        break;
                    case Attitude::A_NEUTRAL:
                        attitude = Attitude::A_FRIENDLY;
                        break;
                    case Attitude::A_FRIENDLY:
                        attitude = Attitude::A_ANY;
                        break;
                    case Attitude::A_ANY:
                        attitude = Attitude::A_HOSTILE;
                        break;
                    case Attitude::NUM_A:
                        attitude = Attitude::A_NEUTRAL;
                }
            } else if( column == COLUMN_PROXIMITY && ( current_tab[line].category == SOUND ||
                       !current_tab[line].whitelist ) ) {
                const auto text = string_input_popup()
                                  .title( _( "Proximity Distance (0=max view distance)" ) )
                                  .width( 4 )
                                  .text( std::to_string( current_tab[line].proximity ) )
                                  .description( _( "Option: " ) + std::to_string( get_option<int>( "SAFEMODEPROXIMITY" ) ) +
                                                " " + get_options().get_option( "SAFEMODEPROXIMITY" ).getDefaultText() )
                                  .max_length( 3 )
                                  .only_digits( true )
                                  .query_string();
                if( text.empty() ) {
                    current_tab[line].proximity = get_option<int>( "SAFEMODEPROXIMITY" );
                } else {
                    //Let the options class handle the validity of the new value
                    auto temp_option = get_options().get_option( "SAFEMODEPROXIMITY" );
                    temp_option.setValue( text );
                    current_tab[line].proximity = atoi( temp_option.getValue().c_str() );
                }
            }
        } else if( action == "ENABLE_RULE" && !current_tab.empty() ) {
            changes_made = true;
            current_tab[line].active = true;
        } else if( action == "DISABLE_RULE" && !current_tab.empty() ) {
            changes_made = true;
            current_tab[line].active = false;
        } else if( action == "LEFT" ) {
            column--;
            if( column < 0 ) {
                column = num_columns - 1;
            }
        } else if( action == "RIGHT" ) {
            column++;
            if( column >= num_columns ) {
                column = 0;
            }
        } else if( action == "MOVE_RULE_UP" && !current_tab.empty() ) {
            changes_made = true;
            if( line < static_cast<int>( current_tab.size() ) - 1 ) {
                std::swap( current_tab[line], current_tab[line + 1] );
                line++;
                column = 0;
            }
        } else if( action == "MOVE_RULE_DOWN" && !current_tab.empty() ) {
            changes_made = true;
            if( line > 0 ) {
                std::swap( current_tab[line],  current_tab[line - 1] );
                line--;
                column = 0;
            }
        } else if( action == "TEST_RULE" && !current_tab.empty() ) {
            test_pattern( tab, line );
        } else if( action == "SWITCH_SAFEMODE_OPTION" ) {
            get_options().get_option( "SAFEMODE" ).setNext();
            engine_client::save_profile_options( { "SAFEMODE" } );
        }
    }

    if( !changes_made ) {
        return;
    }

    if( query_yn( _( "Save changes?" ) ) ) {
        if( is_safemode_in ) {
            save_global();
            if( !g->u.name.empty() ) {
                save_character();
            }
        } else {
            create_rules();
        }
    } else {
        global_rules = global_rules_old;
        character_rules = character_rules_old;
    }
}

void safemode::test_pattern( const int tab_in, const int row_in )
{
    std::vector<std::string> creature_list;
    // The monster type of each match, which names its row for a client.
    auto creature_ids = std::vector<std::string> {};

    auto &temp_rules = ( tab_in == GLOBAL_TAB ) ? global_rules : character_rules;

    if( temp_rules[row_in].rule.empty() ) {
        return;
    }

    if( g->u.name.empty() ) {
        popup( _( "No monsters loaded.  Please start a game first." ) );
        return;
    }

    //Loop through all monster mtypes
    for( const auto &mtype : MonsterGenerator::generator().get_all_mtypes() ) {
        std::string creature_name = mtype.nname();
        if( wildcard_match( creature_name, temp_rules[row_in].rule ) ) {
            creature_list.push_back( creature_name );
            creature_ids.push_back( "monster:" + mtype.id.str() );
        }
    }

    int nmatch = creature_list.size();
    const std::string buf = string_format( vgettext( "%1$d monster matches: %2$s",
                                           "%1$d monsters match: %2$s",
                                           nmatch ), nmatch, temp_rules[row_in].rule.c_str() );

    int line = 0;

    input_context ctxt( "SAFEMODE_TEST" );
    ctxt.register_updown();
    ctxt.register_action( "QUIT" );
    ctxt.register_action( "HELP_KEYBINDINGS" );

    // The monsters the rule matches, and the note under them on what it leaves out.
    const auto screen = ec::screen_scope( ctxt, "safemode_test", { .view = [&]( const ec::boundary_state & )
    {
        auto rows = std::vector<ec::row> {};
        for( auto index = 0; index < static_cast<int>( creature_list.size() ); ++index ) {
            rows.push_back( { .id = creature_ids[index], .label = creature_list[index], .selected = index == line } );
        }
        const auto has_match = line >= 0 && line < static_cast<int>( creature_ids.size() );
        return ec::screen_view{
            .title = buf,
            .root = ec::split( {
                .id = "safemode_test", .relation = "detail",
                .children = ec::children_of(
                ec::list( { .id = "safemode_test:monsters", .rows = std::move( rows ), .selection = "none" } ),
                ec::component{ .id = "safemode_test:note", .body = ec::text_body{ .markup = _( "Lists monsters regardless of their attitude." ) } } ),
            } ),
            .focus_component = "safemode_test:monsters",
            .focus_row = has_match ? creature_ids[line] : std::string{},
        };
    }
                                                                 } );

    while( true ) {
        const std::string action = ctxt.handle_input();
        if( action == "DOWN" ) {
            line++;
            if( line >= static_cast<int>( creature_list.size() ) ) {
                line = 0;
            }
        } else if( action == "UP" ) {
            line--;
            if( line < 0 ) {
                line = creature_list.size() - 1;
            }
        } else if( action == "QUIT" ) {
            break;
        }
    }
}

void safemode::add_rule( const std::string &rule_in, const Attitude attitude_in,
                         const int proximity_in,
                         const rule_state state_in )
{
    character_rules.emplace_back( rule_in, true, ( state_in == RULE_WHITELISTED ),
                                  attitude_in, proximity_in, HOSTILE_SPOTTED );
    create_rules();

    if( !get_option<bool>( "SAFEMODE" ) &&
        query_yn( _( "Safe Mode is not enabled in the options.  Enable it now?" ) ) ) {
        get_options().get_option( "SAFEMODE" ).setNext();
        engine_client::save_profile_options( { "SAFEMODE" } );
    }
}

bool safemode::has_rule( const std::string &rule_in, const Attitude attitude_in )
{
    for( auto &elem : character_rules ) {
        if( rule_in.length() == elem.rule.length()
            && ci_find_substr( rule_in, elem.rule ) != -1
            && elem.attitude == attitude_in ) {
            return true;
        }
    }
    return false;
}

void safemode::remove_rule( const std::string &rule_in, const Attitude attitude_in )
{
    for( auto it = character_rules.begin();
         it != character_rules.end(); ++it ) {
        if( rule_in.length() == it->rule.length()
            && ci_find_substr( rule_in, it->rule ) != -1
            && it->attitude == attitude_in ) {
            character_rules.erase( it );
            create_rules();
            break;
        }
    }
}

bool safemode::empty() const
{
    return global_rules.empty() && character_rules.empty();
}

void safemode::create_rules()
{
    safemode_rules_hostile.clear();
    safemode_rules_sound.clear();
    //process include/exclude in order of rules, global first, then character specific
    add_rules( global_rules );
    add_rules( character_rules );
}

void safemode::add_rules( const std::vector<rules_class> &rules_in )
{
    //if a specific monster is being added, all the rules need to be checked now
    //may have some performance issues since exclusion needs to check all monsters also
    for( auto &rule : rules_in ) {
        switch( rule.category ) {
            case HOSTILE_SPOTTED:
                if( !rule.whitelist ) {
                    //Check include patterns against all monster mtypes
                    for( const auto &mtype : MonsterGenerator::generator().get_all_mtypes() ) {
                        set_rule( rule, mtype.nname(), RULE_BLACKLISTED );
                    }
                } else {
                    //exclude monsters from the existing mapping
                    for( const auto &safemode_rule : safemode_rules_hostile ) {
                        set_rule( rule, safemode_rule.first, RULE_WHITELISTED );
                    }
                }
                break;
            case SOUND:
                set_rule( rule, rule.rule, rule.whitelist ? RULE_WHITELISTED : RULE_BLACKLISTED );
                break;
            default:
                break;
        }
    }
}

void safemode::set_rule( const rules_class &rule_in, const std::string &name_in, rule_state rs_in )
{
    static std::vector<Attitude> attitude_any = { {Attitude::A_HOSTILE, Attitude::A_NEUTRAL, Attitude::A_FRIENDLY} };
    switch( rule_in.category ) {
        case HOSTILE_SPOTTED:
            if( !rule_in.rule.empty() && rule_in.active && wildcard_match( name_in, rule_in.rule ) ) {
                if( rule_in.attitude == Attitude::A_ANY ) {
                    for( auto &att : attitude_any ) {
                        safemode_rules_hostile[name_in][att] = rule_state_class( rs_in, rule_in.proximity,
                                                               HOSTILE_SPOTTED );
                    }
                } else {
                    safemode_rules_hostile[name_in][rule_in.attitude] = rule_state_class( rs_in, rule_in.proximity,
                            HOSTILE_SPOTTED );
                }
            }
            break;
        case SOUND:
            safemode_rules_sound.push_back( rule_in );
            break;
        default:
            break;
    }
}

rule_state safemode::check_monster( const std::string &creature_name_in,
                                    const Attitude attitude_in,
                                    const int proximity_in ) const
{
    const auto iter = safemode_rules_hostile.find( creature_name_in );
    if( iter != safemode_rules_hostile.end() ) {
        const auto &tmp = ( iter->second )[static_cast<int>( attitude_in )];
        if( tmp.state == RULE_BLACKLISTED ) {
            if( tmp.proximity == 0 || proximity_in <= tmp.proximity ) {
                return RULE_BLACKLISTED;
            }

        } else if( tmp.state == RULE_WHITELISTED ) {
            return RULE_WHITELISTED;
        }
    }

    return RULE_NONE;
}

bool safemode::is_sound_safe( const std::string &sound_name_in,
                              const int proximity_in ) const
{
    bool sound_safe = false;
    for( const rules_class &rule : safemode_rules_sound ) {
        if( wildcard_match( sound_name_in, rule.rule ) &&
            proximity_in >= rule.proximity ) {
            if( rule.whitelist ) {
                sound_safe = true;
            } else {
                return false;
            }
        }
    }
    return sound_safe;
}

void safemode::clear_character_rules()
{
    character_rules.clear();
}

bool safemode::save_character()
{
    return save( true );
}

bool safemode::save_global()
{
    return save( false );
}

bool safemode::save( const bool is_character_in )
{
    is_character = is_character_in;
    auto serializer = [&]( std::ostream & fout ) {
        JsonOut jout( fout, true );
        serialize( jout );

        if( !is_character ) {
            create_rules();
        }
    };

    if( is_character ) {
        world *world = g->get_active_world();
        if( !world->player_file_exist( ".sav" ) ) {
            return true; //Character not saved yet.
        }

        return world->write_to_player_file( ".sfm.json", serializer, _( "safemode configuration" ) );
    } else {
        return write_to_file( PATH_INFO::safemode(), serializer, _( "safemode configuration" ) );
    }
}

void safemode::load_character()
{
    load( true );
}

void safemode::load_global()
{
    load( false );
}

void safemode::load( const bool is_character_in )
{
    is_character = is_character_in;
    auto loader = [&]( JsonIn & jsin ) { deserialize( jsin ); };

    std::ifstream fin;
    if( is_character ) {
        g->get_active_world()->read_from_player_file_json( ".sfm.json", loader, true );
    } else {
        read_from_file_json( PATH_INFO::safemode(), loader, true );
    }

    create_rules();
}

void safemode::serialize( JsonOut &json ) const
{
    json.start_array();

    auto &temp_rules = ( is_character ) ? character_rules : global_rules;
    for( auto &elem : temp_rules ) {
        json.start_object();

        json.member( "rule", elem.rule );
        json.member( "active", elem.active );
        json.member( "whitelist", elem.whitelist );
        json.member( "attitude", elem.attitude );
        json.member( "proximity", elem.proximity );
        json.member( "category", elem.category );

        json.end_object();
    }

    json.end_array();
}

void safemode::deserialize( JsonIn &jsin )
{
    auto &temp_rules = ( is_character ) ? character_rules : global_rules;
    temp_rules.clear();

    jsin.start_array();
    while( !jsin.end_array() ) {
        JsonObject jo = jsin.get_object();

        const std::string rule = jo.get_string( "rule" );
        const bool active = jo.get_bool( "active" );
        const bool whitelist = jo.get_bool( "whitelist" );
        const Attitude attitude = static_cast<Attitude>( jo.get_int( "attitude" ) );
        const int proximity = jo.get_int( "proximity" );
        const Categories cat = jo.has_member( "category" ) ? static_cast<Categories>
                               ( jo.get_int( "category" ) ) : HOSTILE_SPOTTED;

        temp_rules.emplace_back( rule, active, whitelist, attitude, proximity, cat
                               );
    }
}
