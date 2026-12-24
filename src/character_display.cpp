#include "character_display.h" // IWYU pragma: associated

#include "addiction.h"
#include "avatar.h"
#include "bionics.h"
#include "catalua_hooks.h"
#include "catalua_sol.h"
#include "cata_utility.h"
#include "catacharset.h"
#include "character_effects.h"
#include "character_encumbrance.h"
#include "debug.h"
#include "effect.h"
#include "engine_client/engine_client_component.h"
#include "engine_client/engine_client_panels.h"
#include "game.h"
#include "game_constants.h"
#include "input.h"
#include "item.h"
#include "melee.h"
#include "messages.h"
#include "mutation.h"
#include "options.h"
#include "output.h"
#include "pldata.h"
#include "profession.h"
#include "ranged.h"
#include "skill.h"
#include "utils/string_formatter.h"
#include "utils/string_id.h"
#include "utils/string_utils.h"
#include "string_input_popup.h"
#include "translations.h"
#include "type_id.h"
#include "units.h"
#include "units/units_utility.h"
#include "weather/weather.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <iterator>
#include <memory>
#include <optional>
#include <ranges>
#include <string>
#include <vector>

static const skill_id skill_swimming( "swimming" );
static const skill_id skill_unarmed( "unarmed" );

static const std::string title_STATS = translate_marker( "STATS" );
static const std::string title_ENCUMB = translate_marker( "ENCUMBRANCE AND WARMTH" );
static const std::string title_EFFECTS = translate_marker( "EFFECTS" );
static const std::string title_SPEED = translate_marker( "SPEED" );
static const std::string title_SKILLS = translate_marker( "SKILLS" );
static const std::string title_BIONICS = translate_marker( "BIONICS" );
static const std::string title_TRAITS = translate_marker( "TRAITS" );

static const trait_flag_str_id trait_flag_NEED_ACTIVE_TO_MELEE( "NEED_ACTIVE_TO_MELEE" );
static const trait_flag_str_id trait_flag_UNARMED_BONUS( "UNARMED_BONUS" );

static nc_color encumb_color( int level )
{
    if( level < 0 ) {
        return c_green;
    }
    if( level < 10 ) {
        return c_light_gray;
    }
    if( level < 40 ) {
        return c_yellow;
    }
    if( level < 70 ) {
        return c_light_red;
    }
    return c_red;
}

static auto get_temp_conv( const Character &c, const bodypart_str_id &bp ) -> units::temperature
{
    auto iter = c.get_body().find( bp );
    if( iter == c.get_body().end() ) {
        debugmsg( "Couldn't find bp %s on character %s", bp, c.disp_name() );
        return BODYTEMP_FREEZING;
    }

    return iter->second.get_temp_conv();
}

nc_color warmth::bodytemp_color( const Character &c, const bodypart_str_id &bp )
{
    if( bp == body_part_eyes ) {
        return c_light_gray;    // Eyes don't count towards warmth
    }

    const auto temp_conv = get_temp_conv( c, bp );
    if( temp_conv > BODYTEMP_SCORCHING ) {
        return c_red;
    } else if( temp_conv > BODYTEMP_VERY_HOT ) {
        return c_light_red;
    } else if( temp_conv > BODYTEMP_HOT ) {
        return c_yellow;
    } else if( temp_conv > BODYTEMP_COLD ) {
        return c_green;
    } else if( temp_conv > BODYTEMP_VERY_COLD ) {
        return c_light_blue;
    } else if( temp_conv > BODYTEMP_FREEZING ) {
        return c_cyan;
    } else if( temp_conv <= BODYTEMP_FREEZING ) {
        return c_blue;
    }
    return c_light_gray;
}

// Rescale temperature value to one that the player sees
static auto temperature_print_rescaling( units::temperature temp ) -> int
{
    const auto legacy_temp = units::to_legacy_bodypart_temp( temp );
    return ( legacy_temp / 100.0 ) * 2 - 100;
}

static bool should_combine_bps( const Character &ch,
                                const bodypart_str_id &l, const bodypart_str_id &r )
{
    const char_encumbrance_data enc_data = ch.get_encumbrance();
    return l != r && // are different parts
           l == r->opposite_part && r == l->opposite_part && // are complementary parts
           // same encumberance & temperature
           // @todo Is ::at safe here?
           enc_data.elems.at( l ) == enc_data.elems.at( r ) &&
           temperature_print_rescaling( get_temp_conv( ch,
                                        l ) ) == temperature_print_rescaling( get_temp_conv( ch, r ) );
}

/// The body parts the encumbrance pane lists; true marks a row that stands for both halves.
static auto list_and_combine_bps( const Character &ch ) ->
std::vector<std::pair<bodypart_str_id, bool>>
{
    // bool represents whether the part has been combined with its other half
    std::vector<std::pair<bodypart_str_id, bool>> bps;
    for( auto bp : ch.get_all_body_parts() ) {
        // assuming that a body part has at most one other half
        if( bp->opposite_part->opposite_part != bp.id() ) {
            debugmsg( "Bodypart %s has more than one other half!", bp.id().c_str() );
        }
        if( should_combine_bps( ch, bp.id(), bp->opposite_part ) ) {
            if( bp.to_i() < bp->opposite_part.id().to_i() ) {
                // only add the earlier one
                bps.emplace_back( bp, true );
            }
        } else {
            bps.emplace_back( bp, false );
        }
    }
    return bps;
}

static std::string swim_cost_text( int moves )
{
    return string_format( _( "Swimming movement point cost: <color_white>%+d</color>\n" ), moves );
}

static std::string run_cost_text( int moves )
{
    return string_format( _( "Movement point cost: <color_white>%+d</color>\n" ), moves );
}

static std::string reload_cost_text( int moves )
{
    return string_format( _( "Reloading movement point cost: <color_white>%+d</color>\n" ), moves );
}

static std::string melee_cost_text( int moves )
{
    return string_format(
               _( "Melee and thrown attack movement point cost: <color_white>%+d</color>\n" ), moves );
}
static std::string melee_stamina_cost_text( int cost )
{
    return string_format( _( "Melee stamina cost: <color_white>%+d</color>\n" ), cost );
}
static std::string mouth_stamina_cost_text( int cost )
{
    return string_format( _( "Stamina Regeneration: <color_white>%+d</color>\n" ), cost );
}
static std::string ranged_cost_text( double disp )
{
    return string_format( _( "Dispersion when using ranged attacks: <color_white>%+.1f</color>\n" ),
                          disp );
}
static std::string dodge_skill_text( double mod )
{
    return string_format( _( "Dodge skill: <color_white>%+.1f</color>\n" ), mod );
}

static int get_encumbrance( const Character &who, body_part bp, bool combine )
{
    // Body parts that can't combine with anything shouldn't print double values on combine
    // This shouldn't happen, but handle this, just in case
    const bool combines_with_other = static_cast<int>( bp_aiOther[bp] ) != bp;
    return who.encumb( convert_bp( bp ) ) * ( ( combine && combines_with_other ) ? 2 : 1 );
}

static std::string get_encumbrance_description( const Character &who, const bodypart_str_id &bp,
        bool combine )
{
    std::string s;

    const int eff_encumbrance = get_encumbrance( who, bp->token, combine );

    switch( bp->token ) {
        case bp_torso: {
            const int melee_roll_pen = std::max( -eff_encumbrance, -80 );
            s += string_format( _( "Melee attack rolls: <color_white>%+d%%</color>\n" ), melee_roll_pen );
            s += dodge_skill_text( -( eff_encumbrance / 10.0 ) );
            s += swim_cost_text( ( eff_encumbrance / 10.0 ) * ( 80 - who.get_skill_level(
                                     skill_swimming ) * 3 ) );
            s += melee_cost_text( eff_encumbrance );
            break;
        }
        case bp_head:
            s += _( "<color_magenta>Head encumbrance has no effect; it simply limits how much you can put on.</color>" );
            break;
        case bp_eyes:
            s += string_format(
                     _( "Perception when checking traps or firing ranged weapons: <color_white>%+d</color>\n"
                        "Dispersion when throwing items: <color_white>%+d</color>\n"
                        "Night vision range: <color_white>%+.1f</color>" ),
                     -( eff_encumbrance / 10 ),
                     eff_encumbrance * 10,
                     vision::nv_range_from_eye_encumbrance( eff_encumbrance ) );
            break;
        case bp_mouth:
            s += _( "<color_magenta>Covering your mouth will make it more difficult to breathe and catch your breath.</color>\n" );
            s += mouth_stamina_cost_text( -( eff_encumbrance / 5 ) );
            break;
        case bp_arm_l:
        case bp_arm_r:
            s += _( "<color_magenta>Arm encumbrance affects stamina cost of melee attacks and accuracy with ranged weapons.</color>\n" );
            s += melee_stamina_cost_text( eff_encumbrance * 2 );
            s += ranged_cost_text( eff_encumbrance / 5.0 );
            break;
        case bp_hand_l:
        case bp_hand_r:
            s += _( "<color_magenta>Reduces the speed at which you can handle or manipulate items.</color>\n\n" );
            s += reload_cost_text( ( eff_encumbrance / 10 ) * 15 );
            s += string_format( _( "Dexterity when throwing items: <color_white>%+.1f</color>\n" ),
                                -( eff_encumbrance / 10.0f ) );
            s += melee_cost_text( eff_encumbrance / 2 );
            s += string_format( _( "Reduced gun aim speed: <color_white>%.1f</color>" ),
                                ranged::aim_speed_encumbrance_modifier( who ) );
            break;
        case bp_leg_l:
        case bp_leg_r:
            s += run_cost_text( static_cast<int>( eff_encumbrance * 0.15 ) );
            s += swim_cost_text( ( eff_encumbrance / 10 ) * ( 50 - who.get_skill_level(
                                     skill_swimming ) * 2 ) / 2 );
            s += dodge_skill_text( -eff_encumbrance / 10.0 / 4.0 );
            break;
        case bp_foot_l:
        case bp_foot_r:
            s += run_cost_text( static_cast<int>( eff_encumbrance * 0.25 ) );
            break;
        case num_bp:
            break;
    }

    return s;
}

static bool is_cqb_skill( const skill_id &id )
{
    // TODO: this skill list here is used in other places as well. Useless redundancy and
    // dependency. Maybe change it into a flag of the skill that indicates it's a skill used
    // by the bionic?
    static const std::array<skill_id, 6> cqb_skills = { {
            skill_id( "melee" ), skill_id( "unarmed" ), skill_id( "cutting" ),
            skill_id( "bashing" ), skill_id( "stabbing" ), skill_id( "dodge" ),
        }
    };
    return std::ranges::contains( cqb_skills, id );
}

namespace
{
enum class player_display_tab {
    stats,
    encumbrance,
    skills,
    traits,
    bionics,
    effects,
    num_tabs,
};
} // namespace

namespace
{
/// The color of a stat's current value against its base, as the stats pane prints it.
auto stat_status_color( const int cur, const int max ) -> nc_color
{
    if( cur <= 0 ) {
        return c_dark_gray;
    } else if( cur < max / 2 ) {
        return c_red;
    } else if( cur < max ) {
        return c_light_red;
    } else if( cur == max ) {
        return c_white;
    } else if( cur < max * 1.5 ) {
        return c_light_green;
    }
    return c_green;
}

struct stat_info {
    std::string description = {};
    std::vector<std::string> facts = {};
};

/// What the info pane says of the stats pane's line `line`.
auto stat_info_of( const Character &you, const unsigned line ) -> stat_info
{
    switch( line ) {
        case 0:
            return { .description = _( "Strength affects your melee damage, the amount of weight you can carry, your total HP, "
                                       "your resistance to many diseases, and the effectiveness of actions which require brute force." ),
            .facts = {
                string_format( _( "Base HP: <color_white>%d</color>" ), you.get_part_hp_max( bodypart_id( "torso" ) ) ),
                string_format( _( "Carry weight (%s): <color_white>%.1f</color>" ), weight_units(), convert_weight( you.weight_capacity() ) ),
                string_format( _( "Melee damage: <color_white>%.1f</color>" ), you.bonus_damage( false ) ),
            } };
        case 1:
            return { .description = _( "Dexterity affects your chance to hit in melee combat, helps you steady your "
                                       "gun for ranged combat, and enhances many actions that require finesse." ),
            .facts = {
                string_format( _( "Melee to-hit bonus: <color_white>%+.1lf</color>" ), you.get_melee_hit( you.used_weapon(), melee::default_attack( you.used_weapon() ) ) ),
                string_format( _( "Ranged penalty: <color_white>%+d</color>" ), -std::abs( you.ranged_dex_mod() ) ),
                string_format( _( "Throwing penalty per target's dodge: <color_white>%+d</color>" ), ranged::throw_dispersion_per_dodge( you, false ) ),
            } };
        case 2: {
            auto result = stat_info{ .description = _( "Intelligence is less important in most situations, but it is vital for more complex tasks like "
                                                    "electronics crafting.  It also affects how much skill you can pick up from reading a book." ) };
            if( you.rust_rate() ) {
                result.facts.push_back( string_format( _( "Skill rust: <color_white>%d%%</color>" ),
                                                       you.rust_rate() ) );
            }
            result.facts.push_back( string_format( _( "Read times: <color_white>%d%%</color>" ),
                                                   you.read_speed( false ) ) );
            result.facts.push_back( string_format( _( "Crafting bonus: <color_white>+%d%%</color>" ),
                                                   you.get_int() ) );
            return result;
        }
        case 3: {
            auto result = stat_info{ .description = _( "Perception is the most important stat for ranged combat.  It's also used for "
                                                    "detecting traps, camouflaged creatures, and other things of interest." ),
            .facts = {
                string_format( _( "Base night vision range: <color_white>%.1f</color>" ), vision::nv_range_from_per( you.get_per() ) ),
                string_format( _( "Trap detection level: <color_white>%d</color>" ), you.get_per() ),
            } };
            if( you.ranged_per_mod() > 0 ) {
                result.facts.push_back( string_format( _( "Aiming penalty: <color_white>%+d</color>" ),
                                                       -you.ranged_per_mod() ) );
            }
            return result;
        }
        case 4:
            return { .description = _( "Your height.  Simply how tall you are." ), .facts = { you.height_string() } };
        case 5:
            return { .description = _( "This is how old you are." ), .facts = { you.age_string() } };
        default:
            return {};
    }
}

/// The level and practice the skills pane shows for `skill`: an active CQB bionic sets its combat
/// skills to its own level and stops their practice.
struct skill_shown {
    int level = 0;
    int exercise = 0;
    bool locked = false;
};
auto skill_shown_of( const Character &you, const Skill &skill ) -> skill_shown
{
    auto result = skill_shown{ .level = you.get_skill_level( skill.ident() ), .exercise = you.get_skill_level_object( skill.ident() ).exercise() };
    if( you.has_active_bionic( bionic_id( "bio_cqb" ) ) && is_cqb_skill( skill.ident() ) ) {
        result = { .level = std::max( result.level, BIO_CQB_LEVEL ), .exercise = 0, .locked = true };
    }
    return result;
}

/// What the info pane says of a skill: its description and what Lua hooks add to it.
auto skill_info_text( const Character &you, const Skill &skill ) -> std::string
{
    auto description = skill.description();
    const auto hook_results = cata::run_hooks( "on_character_display_skill_info",
    [&]( sol::table & params ) {
        params["character"] = &you;
        params["skill"] = skill.ident();
    } );
    const auto extra_text = hook_results.get_or( "text", std::string() );
    if( !extra_text.empty() ) {
        description += "\n\n" + extra_text;
    }
    return description;
}

/// One line of the speed pane under the move cost and speed.
struct speed_line {
    std::string key;
    std::string label;
    int percent = 0;
};

/// What changes the speed of `you`, in the order the speed pane lists it.
auto speed_lines_of( const Character &you,
                     const std::map<std::string, int> &speed_effects ) -> std::vector<speed_line>
{
    auto lines = std::vector<speed_line> {};
    const auto penalty = [&]( const char *key, const std::string & label, const int pen ) {
        lines.push_back( { .key = key, .label = label, .percent = -pen } );
    };
    if( you.weight_carried() > you.weight_capacity() ) {
        penalty( "overburdened", _( "Overburdened" ),
                 25 * ( you.weight_carried() - you.weight_capacity() ) / ( you.weight_capacity() ) );
    }
    if( const auto pen = character_effects::get_pain_penalty( you ).speed; pen >= 1 ) {
        penalty( "pain", _( "Pain" ), pen );
    }
    if( you.get_thirst() > thirst_levels::very_thirsty ) {
        penalty( "thirst", _( "Thirst" ),
                 std::abs( character_effects::get_thirst_speed_penalty( you.get_thirst() ) ) );
    }
    if( character_effects::get_kcal_speed_penalty( you.get_kcal_percent() ) < 0 ) {
        penalty( "starving", _( "Starving" ),
                 std::abs( character_effects::get_kcal_speed_penalty( you.get_kcal_percent() ) ) );
    }
    if( you.has_trait( trait_id( "SUNLIGHT_DEPENDENT" ) ) && !g->is_in_sunlight( you.bub_pos() ) ) {
        penalty( "sunlight", _( "Out of Sunlight" ), g->light_level( you.bub_pos().z() ) >= 12 ? 5 : 10 );
    }

    auto temperature_speed_modifier = you.mutation_value( "temperature_speed_modifier" );
    temperature_speed_modifier += you.bonus_from_enchantments( temperature_speed_modifier,
                                  enchantment_value_id( "BODYTEMP_SPEED" ) );

    if( temperature_speed_modifier != 0 ) {
        std::string pen_sign;
        const auto player_local_temp = units::to_fahrenheit( get_weather().get_temperature(
                                           you.abs_pos() ) );
        if( you.has_trait( trait_id( "COLDBLOOD4" ) ) && player_local_temp > 65 ) {
            pen_sign = "+";
        } else if( player_local_temp < 65 ) {
            pen_sign = "-";
        }
        if( !pen_sign.empty() ) {
            const auto pen = static_cast<int>( ( player_local_temp - 65 ) * temperature_speed_modifier );
            lines.push_back( { .key = "cold_blooded", .label = _( "Cold-Blooded" ), .percent = pen_sign == "+" ? std::abs( pen ) : -std::abs( pen ) } );
        }
    }

    const auto quick_bonus = static_cast<int>( std::round( ( you.mutation_value( "speed_modifier" ) -
                             1 )
                             *
                             100 ) );
    if( quick_bonus != 0 ) {
        lines.push_back( { .key = "mutations", .label = _( "Mutations" ), .percent = quick_bonus } );
    }
    const auto ench_speed = int( ceil( you.bonus_from_enchantments( 100,
                                       enchantment_value_id( "SPEED" ) ) ) );
    if( ench_speed != 0 ) {
        lines.push_back( { .key = "misc", .label = _( "Misc Speed" ), .percent = ench_speed } );
    }

    for( const auto &[name, amount] : speed_effects ) {
        lines.push_back( { .key = "effect:" + name, .label = name, .percent = amount } );
    }
    return lines;
}

/// The name, gender and profession or mutant race the header line shows.
auto header_text( const Character &you, const std::string &race ) -> std::string
{
    const auto gender = you.male ? _( "Male" ) : _( "Female" );
    if( !you.custom_profession.empty() ) {
        return string_format( _( " %1$s | %2$s | %3$s" ), you.name, gender, you.custom_profession );
    }
    if( you.crossed_threshold() ) {
        //~ player info window: 1s - name, 2s - gender, 3s - Prof or Mutation name
        return string_format( _( " %1$s | %2$s | %3$s" ), you.name, gender, race );
    }
    if( !you.prof.is_valid() || you.prof == profession::generic() ) {
        // Regular person. Nothing interesting.
        //~ player info window: 1s - name, 2s - gender '|' - field separator.
        return string_format( _( " %1$s | %2$s" ), you.name, gender );
    }
    return string_format( _( " %1$s | %2$s | %3$s" ), you.name, gender,
                          you.prof->gender_appropriate_name( you.male ) );
}
} // namespace

static player_display_tab next_tab( const player_display_tab tab )
{
    if( static_cast<int>( tab ) + 1 < static_cast<int>( player_display_tab::num_tabs ) ) {
        return static_cast<player_display_tab>( static_cast<int>( tab ) + 1 );
    } else {
        return static_cast<player_display_tab>( 0 );
    }
}

static player_display_tab prev_tab( const player_display_tab tab )
{
    if( static_cast<int>( tab ) > 0 ) {
        return static_cast<player_display_tab>( static_cast<int>( tab ) - 1 );
    } else {
        return static_cast<player_display_tab>( static_cast<int>( player_display_tab::num_tabs ) - 1 );
    }
}

struct HeaderSkill {
    const Skill *skill;
    bool is_header;
    HeaderSkill( const Skill *skill, bool is_header ): skill( skill ), is_header( is_header ) {
    }
};

int character_display::display_empty_handed_base_damage( const Character &you )
{
    int empty_hand_base_damage = you.has_active_bionic( bionic_id( "bio_cqb" ) ) ? std::max(
                                     you.get_skill_level(
                                         skill_unarmed ), BIO_CQB_LEVEL ) : you.get_skill_level(
                                     skill_unarmed );
    const bool left_empty = !you.natural_attack_restricted_on( bodypart_id( "hand_l" ) );
    const bool right_empty = !you.natural_attack_restricted_on( bodypart_id( "hand_r" ) );

    if( !left_empty && !right_empty ) {
        // Mutation and bionic bonuses don't matter so just print unarmed bonus
        return empty_hand_base_damage;
    } else {

        // Mutation and bionic bonuses double if both hands are free
        int per_hand = 0;
        if( you.has_bionic( bionic_id( "bio_razors" ) ) ) {
            per_hand += 9;
        }
        for( const trait_id &mut : you.get_mutations() ) {
            if( mut->flags.contains( trait_flag_NEED_ACTIVE_TO_MELEE ) &&
                !you.has_active_mutation( mut ) ) {
                continue;
            }
            // Fixed bonuses are nice and simple
            per_hand += mut->bash_dmg_bonus + mut->cut_dmg_bonus + mut->pierce_dmg_bonus;

            // Random bonuses are more fiddly, since we want baseline numbers let's just report the minimum
            const std::pair<int, int> rand_bash = mut->rand_bash_bonus;
            const std::pair<int, int> rand_cut = mut->rand_cut_bonus;
            per_hand += rand_bash.first + rand_cut.first;

            // Extra skill bonus is also fairly simple, but each type of fixed bonus can trigger it separately
            if( mut->flags.contains( trait_flag_UNARMED_BONUS ) ) {
                if( mut->bash_dmg_bonus > 0 ) {
                    per_hand += std::min( you.get_skill_level( skill_unarmed ) / 2, 4 );
                }
                if( mut->cut_dmg_bonus > 0 ) {
                    per_hand += std::min( you.get_skill_level( skill_unarmed ) / 2, 4 );
                }
                if( mut->pierce_dmg_bonus > 0 ) {
                    per_hand += std::min( you.get_skill_level( skill_unarmed ) / 2, 4 );
                }
            }
        }
        empty_hand_base_damage += per_hand; // First hand
        if( left_empty && right_empty ) {
            // Second hand
            empty_hand_base_damage += per_hand;
        }
        return empty_hand_base_damage;
    }
}

namespace
{
/// The lists the panes of the character sheet show, in the order they show them.
struct display_lists {
    const std::vector<trait_id> &traits;
    const std::vector<std::pair<bionic, int>> &bionics;
    const std::vector<std::pair<std::string, std::string>> &effects;
    const std::vector<HeaderSkill> &skills;
};
/// A pane of the character sheet and the line its cursor is on.
struct display_state {
    const Character &you;
    player_display_tab tab = player_display_tab::stats;
    unsigned line = 0;
    const display_lists &lists;
    /// The pane is read without its screen: no Lua hook runs.
    bool passive = false;
};

constexpr auto display_tabs = std::array
{
    player_display_tab::stats, player_display_tab::encumbrance, player_display_tab::skills,
                       player_display_tab::traits, player_display_tab::bionics, player_display_tab::effects,
};

auto tab_key( const player_display_tab tab ) -> std::string
{
    switch( tab ) {
        case player_display_tab::stats:
            return "stats";
        case player_display_tab::encumbrance:
            return "encumbrance";
        case player_display_tab::skills:
            return "skills";
        case player_display_tab::traits:
            return "traits";
        case player_display_tab::bionics:
            return "bionics";
        case player_display_tab::effects:
            return "effects";
        case player_display_tab::num_tabs:
            break;
    }
    return {};
}

auto tab_title( const player_display_tab tab ) -> std::string
{
    switch( tab ) {
        case player_display_tab::stats:
            return _( title_STATS );
        case player_display_tab::encumbrance:
            return _( title_ENCUMB );
        case player_display_tab::skills:
            return _( title_SKILLS );
        case player_display_tab::traits:
            return _( title_TRAITS );
        case player_display_tab::bionics:
            return _( title_BIONICS );
        case player_display_tab::effects:
            return _( title_EFFECTS );
        case player_display_tab::num_tabs:
            break;
    }
    return {};
}

/// The row ids of the pane's lines, one for each line: a stat, body part, skill heading or skill,
/// trait or bionic is named by its id, and an effect by its name and how many of that name come
/// before it.
auto line_ids( const display_state &state ) -> std::vector<std::string>
{
    using namespace std::views;
    switch( state.tab ) {
        case player_display_tab::stats:
            return { "stat:strength", "stat:dexterity", "stat:intelligence", "stat:perception", "stat:height", "stat:age" };
        case player_display_tab::encumbrance:
            return list_and_combine_bps( state.you ) | transform( []( const auto & entry ) {
                return "part:" + entry.first.str();
            } ) | std::ranges::to<std::vector>();
        case player_display_tab::skills:
            return state.lists.skills | transform( []( const HeaderSkill & entry ) {
                return entry.is_header ? "category:" + entry.skill->display_category().str() : "skill:" +
                       entry.skill->ident().str();
            } ) | std::ranges::to<std::vector>();
        case player_display_tab::traits:
            return state.lists.traits | transform( []( const trait_id & id ) { return "trait:" + id.str(); } ) |
            std::ranges::to<std::vector>();
        case player_display_tab::bionics:
            return state.lists.bionics | transform( []( const auto & entry ) { return "bionic:" + entry.first.id.str(); } )
            | std::ranges::to<std::vector>();
        case player_display_tab::effects: {
            const auto &effects = state.lists.effects;
            return iota( size_t{ 0 }, effects.size() ) | transform( [&]( const size_t index ) {
                const auto alike = std::ranges::count( effects | take( index ) | keys, effects[index].first );
                const auto own = "effect:" + effects[index].first;
                return alike == 0 ? own : own + "#" + std::to_string( alike );
            } ) | std::ranges::to<std::vector>();
        }
        case player_display_tab::num_tabs:
            break;
    }
    return {};
}

/// What the info pane says of the pane's line under the cursor.
auto info_text( const display_state &state ) -> std::string
{
    const auto &you = state.you;
    const auto line = state.line;
    switch( state.tab ) {
        case player_display_tab::stats: {
            const auto info = stat_info_of( you, line );
            auto text = colorize( info.description, c_magenta ) + "\n";
            for( const auto &fact : info.facts ) {
                text += "\n" + fact;
            }
            return text;
        }
        case player_display_tab::encumbrance: {
            const auto bps = list_and_combine_bps( you );
            return line < bps.size() ? get_encumbrance_description( you, bps[line].first,
                    bps[line].second ) : std::string{};
        }
        case player_display_tab::skills: {
            const auto &skills = state.lists.skills;
            if( line >= skills.size() || skills[line].is_header ) {
                return {};
            }
            return state.passive ? skills[line].skill->description() : skill_info_text( you,
                    *skills[line].skill );
        }
        case player_display_tab::traits: {
            const auto &traits = state.lists.traits;
            if( line >= traits.size() ) {
                return {};
            }
            const auto &mdata = traits[line].obj();
            return string_format( "%s: %s", colorize( mdata.name(), mdata.get_display_color() ),
                                  traits[line]->desc() );
        }
        case player_display_tab::bionics: {
            const auto &bionics = state.lists.bionics;
            if( line >= bionics.size() ) {
                return {};
            }
            const auto &[bio, cnt] = bionics[line];
            auto text = bio.info().description.translated();
            if( cnt > 1 ) {
                text += "\n\n" + string_format( vgettext( "You have %d instance of this bionic installed.",
                                                "You have %d instances of this bionic installed.", cnt ), cnt );
            }
            return text;
        }
        case player_display_tab::effects:
            return line < state.lists.effects.size() ? state.lists.effects[line].second : std::string{};
        case player_display_tab::num_tabs:
            break;
    }
    return {};
}

/// The rows of the pane, named as `line_ids` names them.
auto pane_rows( const display_state &state ) -> std::vector<engine_client::row>
{
    namespace ec = engine_client;
    const auto &you = state.you;
    const auto ids = line_ids( state );
    auto rows = std::vector<ec::row> {};
    rows.reserve( ids.size() );
    switch( state.tab ) {
        case player_display_tab::stats: {
            const auto stat_row = [&]( const std::string & label, const int cur, const int max ) {
                return ec::row{
                    .label = label,
                    .columns = {
                        { .key = "value", .label = _( "Value" ), .value = std::to_string( cur ), .color = string_from_color( stat_status_color( cur, max ) ) },
                        { .key = "base", .label = _( "Base" ), .value = std::to_string( max ) },
                    },
                };
            };
            rows = {
                stat_row( _( "Strength:" ), you.get_str(), you.get_str_base() ),
                stat_row( _( "Dexterity:" ), you.get_dex(), you.get_dex_base() ),
                stat_row( _( "Intelligence:" ), you.get_int(), you.get_int_base() ),
                stat_row( _( "Perception:" ), you.get_per(), you.get_per_base() ),
                { .label = _( "Height:" ), .columns = { { .key = "value", .label = _( "Value" ), .value = you.height_string() } } },
                { .label = _( "Age:" ), .columns = { { .key = "value", .label = _( "Value" ), .value = you.age_string() } } },
            };
            break;
        }
        case player_display_tab::encumbrance: {
            const auto enc_data = you.get_encumbrance();
            for( const auto &[bp, combine] : list_and_combine_bps( you ) ) {
                const auto &e = enc_data.elems.at( bp );
                rows.push_back( {
                    .label = body_part_name_as_heading( bp, combine ? 2 : 1 ),
                    .columns = {
                        { .key = "encumbrance", .label = _( "Encumbrance" ), .value = std::to_string( e.encumbrance - e.layer_penalty ), .color = string_from_color( encumb_color( e.encumbrance ) ) },
                        { .key = "layering", .label = _( "Layering" ), .value = std::to_string( e.layer_penalty ), .color = string_from_color( encumb_color( e.encumbrance ) ) },
                        { .key = "warmth", .label = _( "Warmth" ), .value = std::to_string( temperature_print_rescaling( get_temp_conv( you, bp ) ) ), .color = string_from_color( warmth::bodytemp_color( you, bp ) ) },
                    },
                } );
            }
            break;
        }
        case player_display_tab::skills:
            for( const auto &entry : state.lists.skills ) {
                if( entry.is_header ) {
                    rows.push_back( {
                        .label = SkillDisplayType::get_skill_type( entry.skill->display_category() ).display_string(),
                        .selectable = false, .color = string_from_color( c_yellow ), .header = true,
                    } );
                    continue;
                }
                const auto &level = you.get_skill_level_object( entry.skill->ident() );
                const auto shown = skill_shown_of( you, *entry.skill );
                const auto color = shown.locked ? c_yellow : level.isRusting() ? ( level.isTraining() ?
                                   c_light_red : c_red ) :
                                   !level.can_train() ? c_white : level.isTraining() ? c_light_blue : c_blue;
                auto columns = std::vector<game_client::interaction_column> {
                    { .key = "level", .label = _( "Level" ), .value = std::to_string( shown.level ) },
                    { .key = "practice", .label = _( "Practice" ), .value = string_format( "%d%%", std::max( shown.exercise, 0 ) ) },
                };
                if( entry.skill->ident() == skill_id( "dodge" ) ) {
                    columns.push_back( { .key = "dodge", .label = _( "Dodge" ), .value = string_format( "%.1f", you.get_dodge() ) } );
                } else if( entry.skill->ident() == skill_unarmed ) {
                    columns.push_back( { .key = "damage", .label = _( "Damage" ), .value = std::to_string( character_display::display_empty_handed_base_damage( you ) ) } );
                }
                rows.push_back( {
                    .label = entry.skill->name(), .columns = std::move( columns ), .color = string_from_color( color ),
.toggled = level.can_train() && !shown.locked ? std::optional{ level.isTraining() } : std::nullopt,
                } );
            }
            break;
        case player_display_tab::traits:
            for( const auto &id : state.lists.traits ) {
                rows.push_back( { .label = id->name(), .color = string_from_color( id->get_display_color() ) } );
            }
            break;
        case player_display_tab::bionics:
            for( const auto &[bio, cnt] : state.lists.bionics ) {
                rows.push_back( {
                    .label = cnt > 1 ? string_format( "%s (%d)", bio.info().name, cnt ) : bio.info().name.translated(),
                    .color = string_from_color( get_bionic_text_color( bio, false ) ),
                } );
            }
            break;
        case player_display_tab::effects:
            for( const auto &entry : state.lists.effects ) {
                rows.push_back( { .label = entry.first } );
            }
            break;
        case player_display_tab::num_tabs:
            break;
    }
    for( auto index = size_t{ 0 }; index < rows.size() && index < ids.size(); ++index ) {
        rows[index].id = ids[index];
    }
    return rows;
}
} // namespace

namespace
{
/// What the sheet's input reads and moves.
struct sheet_input {
    Character &you;
    unsigned int &line;
    player_display_tab &curtab;
    input_context &ctxt;
    const display_lists &lists;
};

/// Reads one input of the sheet; true once it closes.
auto handle_player_display_action( const sheet_input &input ) -> bool
{
    auto &[you, line, curtab, ctxt, lists] = input;
    const auto &[traitslist, bionicslist, effect_name_and_text, skillslist] = lists;

    unsigned int line_beg = 0;
    unsigned int line_end = 0;
    switch( curtab ) {
        case player_display_tab::stats:
            line_end = 6;
            break;
        case player_display_tab::encumbrance: {
            const auto bps = list_and_combine_bps( you );
            line_end = bps.size();
            break;
        }
        case player_display_tab::traits:
            line_end = traitslist.size();
            break;
        case player_display_tab::bionics:
            line_end = bionicslist.size();
            break;
        case player_display_tab::effects:
            line_end = effect_name_and_text.size();
            break;
        case player_display_tab::skills:
            line_beg = 1; // skip first header
            line_end = skillslist.size();
            break;
        case player_display_tab::num_tabs:
            abort();
    }
    if( line_beg >= line_end || line < line_beg ) {
        line = line_beg;
    } else if( line > line_end - 1 ) {
        line = line_end - 1;
    }

    bool done = false;
    std::string action = ctxt.handle_input();

    // A client shows a pane, or moves the cursor to a line of it; Enter on the line is the native
    // CONFIRM, which raises a stat or toggles a skill's training.
    if( const auto call = engine_client::invoked( ctxt.get_raw_input() ); call && call->args.row ) {
        const auto &row = *call->args.row;
        if( call->affordance_id == "character:tab" ) {
            const auto found = std::ranges::find( display_tabs, row, tab_key );
            if( found != display_tabs.end() && *found != curtab ) {
                line = 0;
                curtab = *found;
            }
            return false;
        }
        if( call->affordance_id != "character:pick" ) {
            return false;
        }
        const auto ids = line_ids( { .you = you, .tab = curtab, .lists = lists } );
        const auto found = std::ranges::find( ids, row );
        if( found == ids.end() ) {
            return false;
        }
        line = static_cast<unsigned>( std::distance( ids.begin(), found ) );
        if( !call->activates ) {
            return false;
        }
        action = "CONFIRM";
    }

    if( action == "UP" ) {
        if( line > line_beg ) {
            --line;
        } else {
            line = line_end - 1;
        }
        if( curtab == player_display_tab::skills && skillslist[line].is_header ) {
            --line;
        }
    } else if( action == "DOWN" ) {
        if( line + 1 < line_end ) {
            ++line;
        } else {
            line = line_beg;
        }
        if( curtab == player_display_tab::skills && skillslist[line].is_header ) {
            ++line;
        }
    } else if( action == "NEXT_TAB" || action == "PREV_TAB" ) {
        line = 0;
        curtab = action == "NEXT_TAB" ? next_tab( curtab ) : prev_tab( curtab );
    } else if( action == "QUIT" ) {
        done = true;
    } else if( action == "CONFIRM" ) {
        switch( curtab ) {
            default:
                break;
            case player_display_tab::stats:
                if( line < 4 && get_option<bool>( "STATS_THROUGH_KILLS" ) && you.is_avatar() ) {
                    character_display::upgrade_stat_prompt( *you.as_avatar(), static_cast<character_stat>( line ) );
                }
                break;
            case player_display_tab::skills: {
                const Skill *selectedSkill = nullptr;
                if( line < skillslist.size() && !skillslist[line].is_header ) {
                    selectedSkill = skillslist[line].skill;
                }
                if( selectedSkill ) {
                    const auto hook_results = cata::run_hooks( "on_character_display_skill_action",
                    [&]( sol::table & params ) {
                        params["character"] = &you;
                        params["skill"] = selectedSkill->ident();
                    } );
                    if( !hook_results.get_or( "handled", false ) ) {
                        you.get_skill_level_object( selectedSkill->ident() ).toggleTraining();
                    }
                }
                break;
            }
        }
    } else if( action == "CHANGE_PROFESSION_NAME" ) {
        string_input_popup popup;
        popup.title( _( "Profession Name: " ) )
        .width( 25 )
        .text( "" )
        .max_length( 25 )
        .query();

        you.custom_profession = popup.text();
        add_msg( "You now consider yourself to be a %s.", popup.text() );
    } else if( action == "CHANGE_NAME" ) {
        string_input_popup popup;
        popup.title( _( "Name: " ) )
        .width( 50 )
        .text( "" )
        .max_length( 50 )
        .query();

        you.name = popup.text();
        add_msg( "From now on, you will refer to yourself as '%s.'", popup.text() );
    }
    return done;
}
} // namespace

namespace
{
/// What the character sheet lists, gathered from `ch` as the sheet opens; nothing is changed.
struct sheet_data {
    std::vector<std::pair<std::string, std::string>> effects;
    std::vector<trait_id> traits;
    std::vector<std::pair<bionic, int>> bionics;
    std::vector<HeaderSkill> skills;
    std::string race;
    std::map<std::string, int> speed_effects;
};

auto gather_sheet( const Character &ch ) -> sheet_data
{
    std::vector<std::pair<std::string, std::string>> effect_name_and_text;
    for( const auto &elem : ch.get_all_effects() ) {
        for( const auto &_effect_it : elem.second ) {
            const std::string tmp = _effect_it.second.disp_name();
            if( _effect_it.second.is_removed() || tmp.empty() ) {
                continue;
            }
            effect_name_and_text.emplace_back( tmp, _effect_it.second.disp_desc() );
        }
    }
    if( ch.get_perceived_pain() > 0 ) {
        const auto ppen = character_effects::get_pain_penalty( ch );
        std::string pain_text;
        const auto add_if = [&]( const int amount, const char *const name ) {
            if( amount > 0 ) {
                pain_text += string_format( name, amount ) + "   ";
            }
        };
        add_if( ppen.strength, _( "Strength -%d" ) );
        add_if( ppen.dexterity, _( "Dexterity -%d" ) );
        add_if( ppen.intelligence, _( "Intelligence -%d" ) );
        add_if( ppen.perception, _( "Perception -%d" ) );
        add_if( ppen.speed, _( "Speed -%d %%" ) );
        effect_name_and_text.emplace_back( _( "Pain" ), pain_text );
    }

    const float bmi = ch.bmi();

    if( bmi < character_weight_category::underweight ) {
        std::string starvation_name;
        std::string starvation_text;

        if( bmi < character_weight_category::emaciated ) {
            starvation_name = _( "Severely Malnourished" );
            starvation_text =
                _( "Your body is severely weakened by starvation.  You might die if you don't start eating regular meals!\n\n" );
        } else {
            starvation_name = _( "Malnourished" );
            starvation_text =
                _( "Your body is weakened by starvation.  Only time and regular meals will help you recover.\n\n" );
        }

        if( bmi < character_weight_category::underweight ) {
            const float str_penalty = 1.0f - ( ( bmi - 13.0f ) / 3.0f );
            starvation_text += std::string( _( "Strength" ) ) + " -" + string_format( "%2.0f%%\n",
                               str_penalty * 100.0f );
            starvation_text += std::string( _( "Dexterity" ) ) + " -" + string_format( "%2.0f%%\n",
                               str_penalty * 50.0f );
            starvation_text += std::string( _( "Intelligence" ) ) + " -" + string_format( "%2.0f%%",
                               str_penalty * 50.0f );
        }

        effect_name_and_text.emplace_back( starvation_name, starvation_text );
    }

    if( ( ch.has_trait( trait_id( "TROGLO" ) ) && g->is_in_sunlight( ch.bub_pos() ) &&
          get_weather().weather_id->sun_intensity >= sun_intensity_type::high ) ||
        ( ch.has_trait( trait_id( "TROGLO2" ) ) && g->is_in_sunlight( ch.bub_pos() ) &&
          get_weather().weather_id->sun_intensity < sun_intensity_type::high )
      ) {
        effect_name_and_text.emplace_back( _( "In Sunlight" ),
                                           _( "The sunlight irritates you.\n"
                                              "Strength - 1;    Dexterity - 1;    Intelligence - 1;    Perception - 1" )
                                         );
    } else if( ch.has_trait( trait_id( "TROGLO2" ) ) && g->is_in_sunlight( ch.bub_pos() ) ) {
        effect_name_and_text.emplace_back( _( "In Sunlight" ),
                                           _( "The sunlight irritates you badly.\n"
                                              "Strength - 2;    Dexterity - 2;    Intelligence - 2;    Perception - 2" )
                                         );
    } else if( ch.has_trait( trait_id( "TROGLO3" ) ) && g->is_in_sunlight( ch.bub_pos() ) ) {
        effect_name_and_text.emplace_back( _( "In Sunlight" ),
                                           _( "The sunlight irritates you terribly.\n"
                                              "Strength - 4;    Dexterity - 4;    Intelligence - 4;    Perception - 4" )
                                         );
    }

    for( auto &elem : ch.addictions ) {
        if( elem.sated < 0_turns && elem.intensity >= MIN_ADDICTION_LEVEL ) {
            effect_name_and_text.emplace_back( addiction_name( elem ), addiction_text( elem ) );
        }
    }

    std::vector<trait_id> traitslist = ch.get_mutations( false );
    std::ranges::sort( traitslist, trait_display_sort );

    std::multimap<bionic_id, bionic> bionics_map;
    for( const auto &elem : *ch.my_bionics ) {
        bionics_map.emplace( elem.id, elem );
    }
    std::vector<std::pair<bionic, int>> bionics_list;
    for( auto it = bionics_map.begin(); it != bionics_map.end(); ) {
        const auto [k, v] = *it;
        int d = 0;
        do {
            ++it;
            ++d;
        } while( it != bionics_map.end() && k == it->first );
        bionics_list.push_back( std::make_pair( v,  d ) );
    }

    using bionic_pair = decltype( bionics_list )::value_type;
    std::ranges::sort( bionics_list, []( const bionic_pair & a, const bionic_pair & b ) -> bool {
        if( a.first.info().activated != b.first.info().activated )
        {
            return a.first.info().activated;
        }
        constexpr auto less = bionic_sort_less{ bionic_ui_sort_mode::NAME };
        return less( a.first, b.first );
    } );

    const std::vector<const Skill *> player_skill = Skill::get_skills_sorted_by(
    [&]( const Skill & a, const Skill & b ) {
        skill_displayType_id type_a = a.display_category();
        skill_displayType_id type_b = b.display_category();

        return localized_compare( std::make_pair( type_a, a.name() ),
                                  std::make_pair( type_b, b.name() ) );
    } );

    std::vector<HeaderSkill> skillslist;
    skill_displayType_id prev_type = skill_displayType_id::NULL_ID();
    for( auto &s : player_skill ) {
        if( s->display_category() != prev_type ) {
            prev_type = s->display_category();
            skillslist.emplace_back( s, true );
        }
        skillslist.emplace_back( s, false );
    }

    // Print name and header
    // Post-humanity trumps your pre-Cataclysm life
    // Unless you have a custom profession.
    std::string race;
    if( ch.custom_profession.empty() && ch.crossed_threshold() ) {
        for( const trait_id &mut : ch.get_mutations() ) {
            const mutation_branch &mdata = mut.obj();
            if( mdata.threshold ) {
                race = mdata.name();
                break;
            }
        }
    }

    std::map<std::string, int> speed_effects;
    for( const auto &elem : ch.get_all_effects() ) {
        for( const auto &_effect_it : elem.second ) {
            const auto &it = _effect_it.second;
            bool reduced = ch.resists_effect( it );
            int move_adjust = it.get_mod( "SPEED", reduced );
            if( move_adjust != 0 ) {
                const std::string dis_text = it.get_speed_name();
                speed_effects[dis_text] += move_adjust;
            }
        }
    }

    return { .effects = std::move( effect_name_and_text ), .traits = std::move( traitslist ),
             .bionics = std::move( bionics_list ), .skills = std::move( skillslist ),
             .race = std::move( race ), .speed_effects = std::move( speed_effects ) };
}

/// The sheet as a client is shown it, with the pane and line of `state` focused.
auto sheet_view( const display_state &state, const std::string &race,
                 const std::map<std::string, int> &speed_effects ) -> engine_client::screen_view
{
    const auto &you = state.you;
    namespace ec = engine_client;
    const auto rows = pane_rows( state );
    // The speed pane: the move cost and speed, then what changes the speed.
    const auto runcost = you.run_cost( 100 );
    const auto speed = you.get_speed();
    auto stats = std::vector<ec::panel_stat> {
        { .key = "move_cost", .label = trim( _( "Base Move Cost:" ) ), .value = std::to_string( runcost ), .tone = runcost <= 100 ? "good" : "bad" },
        { .key = "speed", .label = trim( _( "Current Speed:" ) ), .value = std::to_string( speed ), .tone = speed >= 100 ? "good" : "bad" },
    };
    if( state.tab == player_display_tab::bionics ) {
        stats.push_back( { .key = "bionic_power", .label = _( "Bionic Power" ), .value = std::to_string( units::to_kilojoule( you.get_power_level() ) ), .max = std::to_string( units::to_kilojoule( you.get_max_power_level() ) ), .unit = "kJ" } );
    }
    for( const auto &entry : speed_lines_of( you, speed_effects ) ) {
        stats.push_back( { .key = "speed:" + entry.key, .label = entry.label, .value = string_format( "%+d%%", entry.percent ), .tone = entry.percent > 0 ? "good" : "bad" } );
    }
    return ec::screen_view{
        .title = trim( header_text( you, race ) ),
        .root = ec::panel( {
            .id = "character",
            .title = _( title_SPEED ),
            .stats = std::move( stats ),
            .child = ec::tabs( {
                .id = "character:tabs",
                .tabs = display_tabs | std::views::transform( [&]( const player_display_tab tab )
                {
                    return ec::tab_entry{ .id = tab_key( tab ), .label = tab_title( tab ), .selected = tab == state.tab };
                } ) | std::ranges::to<std::vector>(),
                .select = "character:tab",
                .child = ec::split( {
                    .id = "character:pane", .relation = "detail",
                    .children = ec::children_of(
                    ec::list( { .id = "character:rows", .rows = rows, .selection = "single", .activate = "character:pick" } ),
                    ec::component{ .id = "character:info", .body = ec::text_body{ .markup = info_text( state ) } } ),
                } ),
            } ),
        } ),
        .affordances = {
            ec::invoke_affordance( { .id = "character:tab", .label = _( "Show" ), .args = { .row = ec::row_shape{ .component_id = "character:tabs" } } } ),
            ec::invoke_affordance( { .id = "character:pick", .label = _( "Select" ), .args = { .row = ec::row_shape{ .component_id = "character:rows" } }, .role = "select" } ),
        },
        .focus_component = "character:rows",
        .focus_row = state.line < rows.size() ? rows[state.line].id : std::string{},
    };
}
} // namespace

auto character_display::passive_sheet( const Character &you,
                                       const std::string &row ) -> engine_client::screen_view
{
    const auto sheet = gather_sheet( you );
    const auto lists = display_lists{ .traits = sheet.traits, .bionics = sheet.bionics, .effects = sheet.effects, .skills = sheet.skills };
    // A passive read runs no hook.
    auto state = display_state{ .you = you, .lists = lists, .passive = true };
    // `row` names a line, or the tab to show from its first line.
    for( const auto shown : display_tabs ) {
        const auto ids = line_ids( { .you = you, .tab = shown, .lists = lists } );
        if( tab_key( shown ) == row ) {
            state.tab = shown;
            // As the screen itself, past the heading over the first skills.
            const auto first = std::ranges::find_if( ids, []( const std::string & id ) {
                return !id.starts_with( "category:" );
            } );
            state.line = first == ids.end() ? 0 : static_cast<unsigned>( first - ids.begin() );
            break;
        }
        if( const auto found = std::ranges::find( ids, row ); found != ids.end() ) {
            state.tab = shown;
            state.line = static_cast<unsigned>( found - ids.begin() );
            break;
        }
    }
    return sheet_view( state, sheet.race, sheet.speed_effects );
}

void character_display::disp_info( Character &ch )
{
    // The names the screen below reads the sheet's data by.
    auto [effect_name_and_text, traitslist, bionics_list, skillslist, race,
                                speed_effects] = gather_sheet( ch );

    auto ctxt = input_context( "PLAYER_INFO" );
    ctxt.register_updown();
    ctxt.register_action( "NEXT_TAB", to_translation( "Cycle to next category" ) );
    ctxt.register_action( "PREV_TAB", to_translation( "Cycle to previous category" ) );
    ctxt.register_action( "QUIT" );
    ctxt.register_action( "CONFIRM", to_translation( "Toggle skill training / Upgrade stat" ) );
    ctxt.register_action( "CHANGE_PROFESSION_NAME", to_translation( "Change profession name" ) );
    ctxt.register_action( "CHANGE_NAME", to_translation( "Change name" ) );
    ctxt.register_action( "HELP_KEYBINDINGS" );

    player_display_tab curtab = player_display_tab::stats;
    unsigned int line = 0;

    const auto lists = display_lists{ .traits = traitslist, .bionics = bionics_list, .effects = effect_name_and_text, .skills = skillslist };
    const auto screen = engine_client::screen_scope( ctxt, "character", { .role = "screen", .view = [&]( const engine_client::boundary_state & )
    {
        const auto state = display_state{ .you = ch, .tab = curtab, .line = line, .lists = lists };
        return sheet_view( state, race, speed_effects );
    }
                                                                        } );

    while( !handle_player_display_action( { .you = ch, .line = line, .curtab = curtab, .ctxt = ctxt, .lists = lists } ) ) {
    }
}

void character_display::upgrade_stat_prompt( avatar &you, const character_stat &stat )
{
    const int free_points = you.free_upgrade_points();

    if( free_points <= 0 ) {
        std::optional<int> xp_remains = you.kill_xp_for_next_point();
        if( !xp_remains ) {
            popup( _( "You've already reached maximum level." ) );
        } else {
            popup( _( "Needs %d more experience to gain next level." ), *xp_remains );
        }
        return;
    }

    std::string stat_string;
    switch( stat ) {
        case character_stat::STRENGTH:
            stat_string = _( "strength" );
            break;
        case character_stat::DEXTERITY:
            stat_string = _( "dexterity" );
            break;
        case character_stat::INTELLIGENCE:
            stat_string = _( "intelligence" );
            break;
        case character_stat::PERCEPTION:
            stat_string = _( "perception" );
            break;
        case character_stat::DUMMY_STAT:
            stat_string = _( "invalid stat" );
            debugmsg( "Tried to use invalid stat" );
            break;
        default:
            return;
    }

    if( query_yn( _( "Are you sure you want to raise %s?  %d points available." ), stat_string,
                  free_points ) ) {
        you.upgrade_stat( stat );
    }
}
