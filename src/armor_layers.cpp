#include "armor_layers.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <iterator>
#include <memory>
#include <ranges>
#include <string>
#include <vector>

#include "avatar.h"
#include "cata_utility.h"
#include "character_encumbrance.h"
#include "color.h"
#include "item/clothing_utils.h"
#include "debug.h"
#include "engine_client/engine_client_component.h"
#include "engine_client/item_facts.h"
#include "enums.h"
#include "flag.h"
#include "game_inventory.h"
#include "input.h"
#include "item.h"
#include "math/line.h"
#include "output.h"
#include "player_activity.h"
#include "utils/string_formatter.h"
#include "utils/string_utils.h"
#include "translations.h"
#include "units/units_utility.h"


namespace
{
const activity_id ACT_ARMOR_LAYERS( "ACT_ARMOR_LAYERS" );
const bodypart_str_id body_part_appendix( "num_bp" );
const flag_id json_flag_HIDDEN( "HIDDEN" );

std::string clothing_layer( const item &worn_item );
std::vector<std::string> clothing_properties(
    const item &worn_item, int width, const Character &, const bodypart_id &bp );
std::vector<std::string> clothing_protection( const item &worn_item, int width );
std::vector<std::string> clothing_flags_description( const item &worn_item );
/// What the item's layering adds to encumbrance, as the middle pane explains it.
auto penalty_messages( location_vector<item>::const_iterator const &worn_item_it,
                       const Character &c, const bodypart_id &bp ) -> std::vector<std::string>;

struct item_penalties {
    std::vector<bodypart_id> body_parts_with_stacking_penalty;
    std::vector<bodypart_id> body_parts_with_out_of_order_penalty;
    std::set<std::string> bad_items_within;

    int badness() const {
        return !body_parts_with_stacking_penalty.empty() +
               !body_parts_with_out_of_order_penalty.empty();
    }

    nc_color color_for_stacking_badness() const {
        switch( badness() ) {
            case 0:
                return c_light_gray;
            case 1:
                return c_yellow;
            case 2:
                return c_light_red;
        }
        debugmsg( "Unexpected badness %d", badness() );
        return c_light_gray;
    }
};

// Figure out encumbrance penalties this clothing is involved in
item_penalties get_item_penalties( const location_vector<item>::const_iterator &worn_item_it,
                                   const Character &c, const bodypart_id & )
{
    item *const &worn_item = *worn_item_it;
    layer_level layer = worn_item->get_layer();

    std::vector<bodypart_id> body_parts_with_stacking_penalty;
    std::vector<bodypart_id> body_parts_with_out_of_order_penalty;
    std::vector<std::set<std::string>> lists_of_bad_items_within;

    for( const bodypart_id &bp : c.get_all_body_parts() ) {
        if( !worn_item->covers( bp ) ) {
            continue;
        }
        const int num_items = std::count_if( c.worn.begin(), c.worn.end(),
        [&layer, &bp, &c]( item * const & i ) {
            return i->get_layer() == layer && i->covers( bp )
                   && !( i->has_flag( flag_SEMITANGIBLE ) || is_compact( *i, c ) );
        } );
        if( num_items > 1 ) {
            body_parts_with_stacking_penalty.push_back( bp );
        }

        std::set<std::string> bad_items_within;
        for( auto it = c.worn.begin(); it != worn_item_it; ++it ) {
            if( ( *it )->get_layer() > layer && ( *it )->covers( bp ) ) {
                bad_items_within.insert( ( *it )->type_name() );
            }
        }
        if( !bad_items_within.empty() ) {
            body_parts_with_out_of_order_penalty.push_back( bp );
            lists_of_bad_items_within.push_back( bad_items_within );
        }
    }

    // We intersect all the lists_of_bad_items_within so that if there is one
    // common bad item we're wearing this one over it can be mentioned in the
    // message explaining the penalty.
    while( lists_of_bad_items_within.size() > 1 ) {
        std::set<std::string> intersection_of_first_two;
        std::set_intersection(
            lists_of_bad_items_within[0].begin(), lists_of_bad_items_within[0].end(),
            lists_of_bad_items_within[1].begin(), lists_of_bad_items_within[1].end(),
            std::inserter( intersection_of_first_two, intersection_of_first_two.begin() )
        );
        lists_of_bad_items_within.erase( lists_of_bad_items_within.begin() );
        lists_of_bad_items_within[0] = std::move( intersection_of_first_two );
    }

    if( lists_of_bad_items_within.empty() ) {
        lists_of_bad_items_within.emplace_back();
    }

    return { std::move( body_parts_with_stacking_penalty ),
             std::move( body_parts_with_out_of_order_penalty ),
             std::move( lists_of_bad_items_within[0] ) };
}

std::string body_part_names( const std::vector<bodypart_id> &parts )
{
    if( parts.empty() ) {
        debugmsg( "Asked for names of empty list" );
        return {};
    }

    std::vector<std::string> names;
    names.reserve( parts.size() );
    for( size_t i = 0; i < parts.size(); ++i ) {
        const bodypart_id &part = parts[i];
        if( i + 1 < parts.size() &&
            parts[i + 1] == convert_bp( static_cast<body_part>( bp_aiOther[part->token] ) ).id() ) {
            // Can combine two body parts (e.g. arms)
            names.push_back( body_part_name_accusative( part, 2 ) );
            ++i;
        } else {
            names.push_back( body_part_name_accusative( part ) );
        }
    }

    return enumerate_as_string( names );
}

auto penalty_messages( location_vector<item>::const_iterator const &worn_item_it,
                       const Character &c, const bodypart_id &bp ) -> std::vector<std::string>
{
    item *const &worn_item = *worn_item_it;
    std::vector<std::string> messages;
    const item_penalties penalties = get_item_penalties( worn_item_it, c, bp );

    if( !penalties.body_parts_with_stacking_penalty.empty() ) {
        std::string layer_description = [&]() {
            switch( worn_item->get_layer() ) {
                case PERSONAL_LAYER:
                    return _( "in your <color_light_blue>personal aura</color>" );
                case UNDERWEAR_LAYER:
                    return _( "<color_light_blue>close to your skin</color>" );
                case REGULAR_LAYER:
                    return _( "of <color_light_blue>normal</color> clothing" );
                case WAIST_LAYER:
                    return _( "on your <color_light_blue>waist</color>" );
                case OUTER_LAYER:
                    return _( "of <color_light_blue>outer</color> clothing" );
                case BELTED_LAYER:
                    return _( "<color_light_blue>strapped</color> to you" );
                case AURA_LAYER:
                    return _( "an <color_light_blue>aura</color> around you" );
                default:
                    return _( "Unexpected layer" );
            }
        }
        ();
        std::string body_parts =
            body_part_names( penalties.body_parts_with_stacking_penalty );
        std::string message =
            string_format(
                vgettext( "Wearing multiple items %s on your "
                          "<color_light_red>%s</color> is adding encumbrance there.",
                          "Wearing multiple items %s on your "
                          "<color_light_red>%s</color> is adding encumbrance there.",
                          penalties.body_parts_with_stacking_penalty.size() ),
                layer_description, body_parts
            );
        messages.push_back( std::move( message ) );
    }

    if( !penalties.body_parts_with_out_of_order_penalty.empty() ) {
        std::string body_parts =
            body_part_names( penalties.body_parts_with_out_of_order_penalty );
        std::string message;

        if( penalties.bad_items_within.empty() ) {
            message = string_format(
                          vgettext( "Wearing this outside items it would normally be beneath "
                                    "is adding encumbrance to your <color_light_red>%s</color>.",
                                    "Wearing this outside items it would normally be beneath "
                                    "is adding encumbrance to your <color_light_red>%s</color>.",
                                    penalties.body_parts_with_out_of_order_penalty.size() ),
                          body_parts
                      );
        } else {
            std::string bad_item_name = *penalties.bad_items_within.begin();
            message = string_format(
                          vgettext( "Wearing this outside your <color_light_blue>%s</color> "
                                    "is adding encumbrance to your <color_light_red>%s</color>.",
                                    "Wearing this outside your <color_light_blue>%s</color> "
                                    "is adding encumbrance to your <color_light_red>%s</color>.",
                                    penalties.body_parts_with_out_of_order_penalty.size() ),
                          bad_item_name, body_parts
                      );
        }
        messages.push_back( std::move( message ) );
    }
    return messages;
}

std::string clothing_layer( const item &worn_item )
{
    std::string layer;

    if( worn_item.has_flag( flag_PERSONAL ) ) {
        layer = _( "This is in your personal aura." );
    } else if( worn_item.has_flag( flag_SKINTIGHT ) ) {
        layer = _( "This is worn next to the skin." );
    } else if( worn_item.has_flag( flag_WAIST ) ) {
        layer = _( "This is worn on or around your waist." );
    } else if( worn_item.has_flag( flag_OUTER ) ) {
        layer = _( "This is worn over your other clothes." );
    } else if( worn_item.has_flag( flag_BELTED ) ) {
        layer = _( "This is strapped onto you." );
    } else if( worn_item.has_flag( flag_AURA ) ) {
        layer = _( "This is an aura around you." );
    }

    return layer;
}

std::vector<std::string> clothing_properties(
    const item &worn_item, const int width, const Character &c, const bodypart_id &bp )
{
    std::vector<std::string> props;
    props.reserve( 5 );

    const std::string space = "  ";
    const int coverage = bp.id().is_null() ? worn_item.get_avg_coverage() :
                         worn_item.get_coverage( bp );
    const int encumbrance = bp.id().is_null() ? worn_item.get_avg_encumber(
                                c ) : worn_item.get_encumber( c, bp );
    props.push_back( string_format( "<color_c_green>[%s]</color>", _( "Properties" ) ) );
    props.push_back( name_and_value( space + _( "Coverage:" ),
                                     string_format( "%3d", coverage ), width ) );
    props.push_back( name_and_value( space + _( "Encumbrance:" ),
                                     string_format( "%3d", encumbrance ),
                                     width ) );
    props.push_back( name_and_value( space + _( "Warmth:" ),
                                     string_format( "%3d", worn_item.get_warmth() ), width ) );
    props.push_back( name_and_value( space + string_format( _( "Storage (%s):" ), volume_units_abbr() ),
                                     format_volume( worn_item.get_storage() ), width ) );
    return props;
}

std::vector<std::string> clothing_protection( const item &worn_item, const int width )
{
    std::vector<std::string> prot;
    prot.reserve( 6 );

    const std::string space = "  ";
    prot.push_back( string_format( "<color_c_green>[%s]</color>", _( "Protection" ) ) );
    prot.push_back( name_and_value( space + _( "Bash:" ),
                                    string_format( "%3d", worn_item.bash_resist() ), width ) );
    prot.push_back( name_and_value( space + _( "Cut:" ),
                                    string_format( "%3d", worn_item.cut_resist() ), width ) );
    prot.push_back( name_and_value( space + _( "Ballistic:" ),
                                    string_format( "%3d", worn_item.bullet_resist() ), width ) );
    prot.push_back( name_and_value( space + _( "Acid:" ),
                                    string_format( "%3d", worn_item.acid_resist() ), width ) );
    prot.push_back( name_and_value( space + _( "Fire:" ),
                                    string_format( "%3d", worn_item.fire_resist() ), width ) );
    prot.push_back( name_and_value( space + _( "Environmental:" ),
                                    string_format( "%3d", worn_item.get_env_resist() ), width ) );
    return prot;
}

std::vector<std::string> clothing_flags_description( const item &worn_item )
{
    std::vector<std::string> description_stack;

    if( worn_item.has_flag( flag_FIT ) ) {
        description_stack.emplace_back( _( "It fits you well." ) );
    } else if( worn_item.has_flag( flag_VARSIZE ) ) {
        description_stack.emplace_back( _( "It could be refitted." ) );
    }

    if( worn_item.has_flag( flag_HOOD ) ) {
        description_stack.emplace_back( _( "It has a hood." ) );
    }
    if( worn_item.has_flag( flag_POCKETS ) ) {
        description_stack.emplace_back( _( "It has pockets." ) );
    }
    if( worn_item.has_flag( flag_WATERPROOF ) ) {
        description_stack.emplace_back( _( "It is waterproof." ) );
    }
    if( worn_item.has_flag( flag_WATER_FRIENDLY ) ) {
        description_stack.emplace_back( _( "It is water friendly." ) );
    }
    if( worn_item.has_flag( flag_FANCY ) ) {
        description_stack.emplace_back( _( "It looks fancy." ) );
    }
    if( worn_item.has_flag( flag_SUPER_FANCY ) ) {
        description_stack.emplace_back( _( "It looks really fancy." ) );
    }
    if( worn_item.has_flag( flag_FLOTATION ) ) {
        description_stack.emplace_back( _( "You will not drown today." ) );
    }
    if( worn_item.has_flag( flag_OVERSIZE ) ) {
        description_stack.emplace_back( _( "It is very bulky." ) );
    }
    if( worn_item.has_flag( flag_SWIM_GOGGLES ) ) {
        description_stack.emplace_back( _( "It helps you to see clearly underwater." ) );
    }
    if( worn_item.has_flag( flag_SEMITANGIBLE ) ) {
        description_stack.emplace_back( _( "It can occupy the same space as other things." ) );
    }
    if( worn_item.has_flag( flag_COMPACT ) ) {
        description_stack.emplace_back( _( "It won't encumber you when worn with other things." ) );
    }

    return description_stack;
}

} //namespace

struct layering_item_info {
    item_penalties penalties;
    int encumber;
    std::string name;

    // Operator overload required to leverage vector equality operator.
    bool operator ==( const layering_item_info &o ) const {
        // This is used to merge e.g. both arms into one entry when their items
        // are equivalent.  For that purpose we don't care about the exact
        // penalities because they will list different body parts; we just
        // check that the badness is the same (which is all that matters for
        // rendering the right-hand list).
        return this->penalties.badness() == o.penalties.badness() &&
               this->encumber == o.encumber &&
               this->name == o.name;
    }
};

static std::vector<layering_item_info> items_cover_bp( const Character &c, const bodypart_id &bp )
{
    std::vector<layering_item_info> s;
    for( auto elem_it = c.worn.begin(); elem_it != c.worn.end(); ++elem_it ) {
        item *const &elem = *elem_it;
        if( elem->covers( bp ) ) {
            s.push_back( { get_item_penalties( elem_it, c, bp ),
                           elem->get_encumber( c, bp ),
                           elem->tname()
                         } );
        }
    }
    return s;
}

void show_armor_layers_ui( Character &who )
{
    const auto all_parts = who.get_all_body_parts();
    const int num_of_parts = all_parts.size();

    // FIXME: get_all_body_parts() doesn't return a sorted list
    //        and bodypart_id is not compatible with std::sort()
    //        so let's use a dirty hack
    cata::flat_set<bodypart_id> armor_cat;
    for( const bodypart_id &it : all_parts ) {
        armor_cat.insert( it );
    }
    armor_cat.insert( bodypart_str_id::NULL_ID().id() );

    int tabindex = 0;
    const int tabcount = num_of_parts + 1;

    int leftListIndex  = 0;
    int selected       = -1;

    std::vector<int> tmp_worn;

    auto access_tmp_worn = [&]( int index ) {
        int worn_index = tmp_worn[index];
        location_vector<item>::iterator it = who.worn.begin();
        std::advance( it, worn_index );
        return it;
    };

    input_context ctxt( "SORT_ARMOR" );
    ctxt.register_cardinal();
    ctxt.register_action( "QUIT" );
    ctxt.register_action( "PREV_TAB" );
    ctxt.register_action( "NEXT_TAB" );
    ctxt.register_action( "MOVE_ARMOR" );
    ctxt.register_action( "CHANGE_SIDE" );
    ctxt.register_action( "TOGGLE_CLOTH" );
    ctxt.register_action( "ASSIGN_INVLETS" );
    ctxt.register_action( "SORT_ARMOR" );
    ctxt.register_action( "EQUIP_ARMOR" );
    ctxt.register_action( "EQUIP_ARMOR_HERE" );
    ctxt.register_action( "REMOVE_ARMOR" );
    ctxt.register_action( "USAGE_HELP" );
    ctxt.register_action( "HELP_KEYBINDINGS" );

    auto do_return_entry = []() {
        avatar &you = get_avatar();
        you.assign_activity( ACT_ARMOR_LAYERS, 0 );
        you.activity->auto_resume = true;
        you.activity->moves_left = INT_MAX;
    };

    int leftListSize = 0;

    const auto combine_bp = [&who]( const bodypart_id & cover ) -> bool {
        const auto opposite = bodypart_id( cover.obj().opposite_part );
        return cover != opposite &&
        items_cover_bp( who, cover ) == items_cover_bp( who, opposite );
    };
    // The parts the right list heads, a part whose other half covers the same being listed once.
    const auto right_list_parts = [&]() {
        cata::flat_set<bodypart_id> rl;
        for( const bodypart_id cover : armor_cat ) {
            if( !combine_bp( cover ) || rl.count( cover.obj().opposite_part ) == 0 ) {
                rl.insert( cover );
            }
        }
        return rl;
    };

    // A tab is named by its body part, a worn item by its type and how many of that type are worn
    // inside it.
    const auto part_id = []( const bodypart_id & bp ) {
        return bp.id().is_null() ? std::string{ "part:all" } : "part:"
               + bp.id().str();
    };
    const auto worn_row_id = [&]( const int worn_index ) {
        const auto it = std::next( who.worn.begin(), worn_index );
        const auto type = ( *it )->typeId();
        const auto alike = std::count_if( who.worn.begin(), it, [&]( const item * const & i ) {
            return i->typeId() == type;
        } );
        const auto own = "worn:" + type.str();
        return alike == 0 ? own : own + "#" + std::to_string( alike );
    };
    const auto screen = engine_client::screen_scope( ctxt, "armor_layers", { .view = [&]( const engine_client::boundary_state & )
    {
        namespace ec = engine_client;
        const bodypart_id &bp = armor_cat[ tabindex ];
        auto worn = std::vector<ec::row> {};
        for( auto index = 0; index < leftListSize; ++index ) {
            const auto it = access_tmp_worn( index );
            worn.push_back( {
                .id = worn_row_id( tmp_worn[index] ), .label = ( *it )->display_name(), .selected = index == selected,
                .columns = {
                    { .key = "storage", .label = string_format( _( "Storage (%s)" ), volume_units_abbr() ), .value = format_volume( ( *it )->get_storage() ) },
                    { .key = "hidden", .label = _( "Hidden" ), .value = ( *it )->has_flag( json_flag_HIDDEN ) ? _( "H" ) : std::string{} },
                },
                .color = string_from_color( get_item_penalties( it, who, bp ).color_for_stacking_badness() ),
                .item = ec::facts_of( who, { *it } ),
            } );
        }
        // The facts of the item under the cursor, as the middle pane shows them.
        auto detail = std::vector<std::string> {};
        auto detail_title = std::string{};
        if( leftListSize > 0 ) {
            const auto it = access_tmp_worn( leftListIndex );
            const auto &worn_item = **it;
            constexpr auto width = 40;
            detail_title = worn_item.type_name( 1 );
            std::ranges::copy( clothing_properties( worn_item, width, who, bp ), std::back_inserter( detail ) );
            std::ranges::copy( clothing_protection( worn_item, width ), std::back_inserter( detail ) );
            if( const auto layer = clothing_layer( worn_item ); !layer.empty() ) {
                detail.push_back( colorize( layer, c_light_blue ) );
            }
            for( const auto &line : clothing_flags_description( worn_item ) ) {
                detail.push_back( colorize( line, c_light_blue ) );
            }
            std::ranges::copy( penalty_messages( it, who, bp ), std::back_inserter( detail ) );
        }
        // Each part the right list heads, over what covers it from the innermost out.
        auto coverage = std::vector<ec::row> {};
        for( const bodypart_id cover : right_list_parts() ) {
            if( cover.id().is_null() ) {
                continue;
            }
            const auto heading = part_id( cover );
            const auto is_highlighted = cover == bp || ( combine_bp( cover ) &&
                                        static_cast<bodypart_id>( cover.obj().opposite_part ) == bp );
            coverage.push_back( {
                .id = heading, .label = body_part_name_as_heading( cover, combine_bp( cover ) ? 2 : 1 ),
                .selectable = false, .color = is_highlighted ? string_from_color( c_yellow ) : std::string{}, .header = true,
            } );
            auto member = 0;
            for( const layering_item_info &elem : items_cover_bp( who, cover ) ) {
                coverage.push_back( {
                    .id = heading + ":" + std::to_string( ++member ), .label = elem.name, .selectable = false,
                    .columns = { { .key = "encumbrance", .label = _( "Encumbrance" ), .value = string_format( "%d%s", elem.encumber, elem.penalties.badness() > 0 ? "+" : "" ) } },
                    .color = string_from_color( elem.penalties.color_for_stacking_badness() ), .parent_id = heading,
                } );
            }
        }
        // The encumbrance of each part, from clothing and from layering, and how warm it is.
        const auto enc_data = who.get_encumbrance();
        const auto encumbrance = who.get_all_body_parts() | std::views::transform( [&](
        const bodypart_id & part ) {
            const auto &e = enc_data.elems.at( part.id() );
            const auto body = who.get_body().find( part.id() );
            const auto warmth = body == who.get_body().end() ? std::string{} :
                                std::to_string(
                                    static_cast<int>( ( units::to_legacy_bodypart_temp( body->second.get_temp_conv() ) / 100.0 ) * 2 -
                                            100 ) );
            return ec::row{
                .id = part_id( part ), .label = body_part_name_as_heading( part, 1 ), .selectable = false,
                .columns = {
                    { .key = "encumbrance", .label = _( "Encumbrance" ), .value = std::to_string( e.encumbrance - e.layer_penalty ) },
                    { .key = "layering", .label = _( "Layering" ), .value = std::to_string( e.layer_penalty ) },
                    { .key = "warmth", .label = _( "Warmth" ), .value = warmth, .color = string_from_color( warmth::bodytemp_color( who, part.id() ) ) },
                },
                .color = leftListSize > 0 && ( *access_tmp_worn( leftListIndex ) )->covers( part ) ? string_from_color( c_green ) : std::string{},
            };
        } ) | std::ranges::to<std::vector>();
        auto stats = std::vector<ec::panel_stat> {};
        if( bp.id() ) {
            stats = {
                { .key = "bash", .label = trim( _( "Bash: " ) ), .value = std::to_string( who.get_armor_bash( bp ) ) },
                { .key = "cut", .label = trim( _( "Cut: " ) ), .value = std::to_string( who.get_armor_cut( bp ) ) },
                { .key = "stab", .label = trim( _( "Stab: " ) ), .value = std::to_string( static_cast<int>( std::round( who.get_armor_cut( bp ) * 0.8f ) ) ) },
                { .key = "ballistic", .label = trim( _( "Ballistic: " ) ), .value = std::to_string( who.get_armor_bullet( bp ) ) },
            };
        }
        return ec::screen_view{
            .title = _( "Sort Armor" ),
            .root = ec::tabs( {
                .id = "armor:tabs",
                .tabs = std::views::iota( 0, tabcount ) | std::views::transform( [&]( const int index )
                {
                    const bodypart_id &part = armor_cat[index];
                    return ec::tab_entry{ .id = part_id( part ), .label = part.id() ? body_part_name_as_heading( part, 1 ) : _( "All" ), .selected = index == tabindex };
                } ) | std::ranges::to<std::vector>(),
                .select = "armor:part",
                .child = ec::split( {
                    .id = "armor", .relation = "detail", .active = "armor:worn",
                    .children = ec::children_of(
                    ec::panel( {
                        .id = "armor:protection", .title = bp.id() ? _( "Total Protection:" ) : std::string{},
                        .subtitle = string_format( "%s → %s", _( "(Innermost)" ), _( "(Outermost)" ) ), .stats = std::move( stats ),
                        .child = ec::list( { .id = "armor:worn", .rows = std::move( worn ), .selection = "single", .activate = "armor:pick", .empty = _( "Nothing to see here!" ) } ),
                    } ),
                    ec::panel( {
                        .id = "armor:detail", .title = detail_title,
                        .child = ec::component{ .id = "armor:facts", .body = ec::text_body{ .markup = join( detail, "\n" ) } },
                    } ),
                    ec::panel( {
                        .id = "armor:warmth", .title = _( "Encumbrance and Warmth" ),
                        .child = ec::list( { .id = "armor:encumbrance", .rows = encumbrance, .selection = "none" } ),
                    } ),
                    ec::list( { .id = "armor:coverage", .rows = std::move( coverage ), .selection = "none" } ) ),
                } ),
            } ),
            .affordances = {
                ec::invoke_affordance( { .id = "armor:part", .label = _( "Show" ), .args = { .row = ec::row_shape{ .component_id = "armor:tabs" } } } ),
                ec::invoke_affordance( { .id = "armor:pick", .label = _( "Select" ), .description = selected >= 0 ? _( "Moves the held armor to this place." ) : std::string{}, .args = { .row = ec::row_shape{ .component_id = "armor:worn" } }, .role = "select" } ),
            },
            .focus_component = "armor:worn",
            .focus_row = leftListSize > 0 ? worn_row_id( tmp_worn[leftListIndex] ) : std::string{},
        };
    }
                                                                           } );

    avatar &you = get_avatar();
    bool exit = false;
    while( !exit ) {
        if( who.is_avatar() ) {
            // Totally hoisted this from advanced_inv
            if( you.moves < 0 ) {
                do_return_entry();
                return;
            }
        } else {
            // Player is sorting NPC's armor here
            if( rl_dist( you.bub_pos(), who.bub_pos() ) > 1 ) {
                you.add_msg_if_npc( m_bad, _( "%s is too far to sort armor." ), who.name );
                return;
            }
            if( you.attitude_to( you ) != Attitude::A_FRIENDLY ) {
                you.add_msg_if_npc( m_bad, _( "%s is not friendly!" ), who.name );
                return;
            }
        }

        // Create ptr list of items to display
        tmp_worn.clear();
        const bodypart_id &bp = armor_cat[ tabindex ];
        if( bp.id().is_null() ) {
            // All
            int i = 0;
            for( auto it = who.worn.begin(); it != who.worn.end(); ++it ) {
                tmp_worn.push_back( i++ );
            }
        } else {
            // bp_*
            int i = 0;
            for( auto it = who.worn.begin(); it != who.worn.end(); ++it ) {
                if( ( *it )->covers( bp ) ) {
                    tmp_worn.push_back( i );
                }
                i++;
            }
        }
        leftListSize = tmp_worn.size();

        // Ensure leftListIndex is in bounds
        int new_index_upper_bound = std::max( 0, leftListSize - 1 );
        leftListIndex = std::min( leftListIndex, new_index_upper_bound );

        const std::string action = ctxt.handle_input();
        if( who.is_npc() && action == "ASSIGN_INVLETS" ) {
            // It doesn't make sense to assign invlets to NPC items
            continue;
        }

        // Helper function for moving items in the list
        auto shift_selected_item = [&]() {
            if( selected >= 0 ) {
                auto selected_it = access_tmp_worn( selected );
                auto left_it = access_tmp_worn( leftListIndex );

                std::swap( *selected_it, *left_it );

                int temp = tmp_worn[selected];
                tmp_worn[selected] = tmp_worn[leftListIndex];
                tmp_worn[leftListIndex] = temp;
                selected = leftListIndex;
                who.reset_encumbrance();
            }
        };

        // A client shows a body part's tab, as the native left and right keys do, or moves the cursor to a
        // worn item; the item held for reordering moves along with it one place at a time, as it does
        // under the native up and down keys.
        if( const auto call = engine_client::invoked( ctxt.get_raw_input() ); call && call->args.row ) {
            const auto &row = *call->args.row;
            if( call->affordance_id == "armor:part" ) {
                const auto found = std::ranges::find( armor_cat, row, part_id );
                if( found != armor_cat.end() ) {
                    tabindex = static_cast<int>( std::distance( armor_cat.begin(), found ) );
                    leftListIndex = 0;
                    selected = -1;
                }
            } else if( call->affordance_id == "armor:pick" ) {
                const auto at = std::views::iota( 0, leftListSize );
                const auto found = std::ranges::find( at, row, [&]( const int index ) {
                    return worn_row_id( tmp_worn[index] );
                } );
                if( found != at.end() ) {
                    const auto target = *found;
                    while( leftListIndex != target ) {
                        leftListIndex += leftListIndex < target ? 1 : -1;
                        shift_selected_item();
                    }
                }
            }
            continue;
        }

        if( action == "UP" && leftListSize > 0 ) {
            if( leftListIndex > 0 ) {
                leftListIndex--;
            } else {
                leftListIndex = leftListSize - 1;
            }

            shift_selected_item();
        } else if( action == "DOWN" && leftListSize > 0 ) {
            if( leftListIndex + 1 < leftListSize ) {
                leftListIndex++;
            } else {
                leftListIndex = 0;
            }

            shift_selected_item();
        } else if( action == "LEFT" ) {
            tabindex--;
            if( tabindex < 0 ) {
                tabindex = tabcount - 1;
            }
            leftListIndex = 0;
            selected = -1;
        } else if( action == "RIGHT" ) {
            tabindex = ( tabindex + 1 ) % tabcount;
            leftListIndex = 0;
            selected = -1;
        } else if( action == "MOVE_ARMOR" ) {
            if( selected >= 0 ) {
                selected = -1;
            } else {
                selected = leftListIndex;
            }
        } else if( action == "CHANGE_SIDE" ) {
            if( leftListIndex < leftListSize && ( *access_tmp_worn( leftListIndex ) )->is_sided() ) {
                if( you.query_yn( _( "Swap side for %s?" ),
                                  colorize( ( *access_tmp_worn( leftListIndex ) )->tname(),
                                            ( *access_tmp_worn( leftListIndex ) )->color_in_inventory() ) ) ) {
                    who.change_side( *access_tmp_worn( leftListIndex ) );
                }
            }
        } else if( action == "TOGGLE_CLOTH" ) {
            if( !( *access_tmp_worn( leftListIndex ) )->has_flag( json_flag_HIDDEN ) ) {
                ( *access_tmp_worn( leftListIndex ) )->set_flag( json_flag_HIDDEN );
            } else {
                ( *access_tmp_worn( leftListIndex ) )->unset_flag( json_flag_HIDDEN );
            }
        } else if( action == "SORT_ARMOR" ) {
            std::stable_sort( who.worn.begin(),
                              who.worn.end(),
            []( item * const & l, item * const & r ) {
                return l->get_layer() < r->get_layer();
            }
                            );
            who.reset_encumbrance();
        } else if( action == "EQUIP_ARMOR" ) {
            // filter inventory for all items that are armor/clothing
            item *loc = game_menus::inv::wear( *who.as_player() );

            // only equip if something valid selected!
            if( loc ) {
                // wear the item
                loc->obtain( who );
                bool equipped = who.as_player()->wear_possessed( *loc );
                if( equipped ) {
                    const bodypart_id &bp = armor_cat[tabindex];
                    if( tabindex == num_of_parts || loc->covers( bp ) ) {
                        // Set ourselves up to be pointing at the new item
                        // TODO: This doesn't work yet because we don't save our
                        // state through other activities, but that's a thing
                        // that would be nice to do.
                        bool found = false;
                        leftListIndex =
                            std::count_if( who.worn.begin(), who.worn.end(),
                        [&]( item * const & i ) {
                            if( i == loc ) {
                                found = true;
                            }
                            return !found && ( tabindex == num_of_parts || i->covers( bp ) );
                        } );
                    }
                } else if( who.is_npc() ) {
                    // TODO: Pass the reason here
                    popup( _( "Can't put this on!" ) );
                }
            }
        } else if( action == "EQUIP_ARMOR_HERE" ) {
            // filter inventory for all items that are armor/clothing
            item *loc = game_menus::inv::wear( *who.as_player() );

            // only equip if something valid selected!
            if( loc ) {
                // wear the item
                loc->obtain( who );
                const std::optional<location_vector<item>::iterator> position = ( leftListSize > 0 ) ?
                        access_tmp_worn( leftListIndex ) : std::optional<location_vector<item>::iterator>( std::nullopt );
                if( !who.as_player()->wear_possessed( *loc, true, position ) &&
                    who.is_npc() ) {
                    // TODO: Pass the reason here
                    popup( _( "Can't put this on!" ) );
                }
            }
        } else if( action == "REMOVE_ARMOR" ) {
            // query (for now)
            if( leftListIndex < leftListSize ) {
                if( you.query_yn( _( "Remove selected armor?" ) ) ) {
                    do_return_entry();
                    // remove the item, asking to drop it if necessary
                    item &to_takeoff = **access_tmp_worn( leftListIndex );
                    who.as_player()->takeoff( to_takeoff );
                    if( !you.has_activity( ACT_ARMOR_LAYERS ) ) {
                        // An activity has been created to take off the item;
                        // we must surrender control until it is done.
                        return;
                    }
                    you.cancel_activity();
                    selected = -1;
                    leftListIndex = std::max( 0, leftListIndex - 1 );
                }
            }
        } else if( action == "ASSIGN_INVLETS" ) {
            assert( who.is_avatar() );
            // prompt first before doing this (yes, yes, more popups...)
            if( query_yn( _( "Reassign invlets for armor?" ) ) ) {
                // Start with last armor (the most unimportant one?)
                auto iiter = inv_chars.rbegin();
                auto witer = who.worn.rbegin();
                while( witer != who.worn.rend() && iiter != inv_chars.rend() ) {
                    const char invlet = *iiter;
                    item &w = **witer;
                    if( invlet == w.invlet ) {
                        ++witer;
                    } else if( who.invlet_to_item( invlet ) != nullptr ) {
                        ++iiter;
                    } else {
                        who.inv_reassign_item( w, invlet );
                        ++witer;
                        ++iiter;
                    }
                }
            }
        } else if( action == "USAGE_HELP" ) {
            popup_getkey(
                _( "Use the [<color_yellow>arrow- or keypad keys</color>] to navigate the left list.\n"
                   "[<color_yellow>%s</color>] to select highlighted armor for reordering.\n"
                   "[<color_yellow>%s</color>] / [<color_yellow>%s</color>] to scroll the right list.\n"
                   "[<color_yellow>%s</color>] to assign special inventory letters to clothing.\n"
                   "[<color_yellow>%s</color>] to change the side on which item is worn.\n"
                   "[<color_yellow>%s</color>] to sort armor into natural layer order.\n"
                   "[<color_yellow>%s</color>] to equip a new item.\n"
                   "[<color_yellow>%s</color>] to equip a new item at the currently selected position.\n"
                   "[<color_yellow>%s</color>] to remove selected armor from oneself.\n"
                   "\n"
                   "\n"
                   "Encumbrance explanation:\n"
                   "\n"
                   "<color_light_gray>The first number is the summed encumbrance from all clothing "
                   "on that bodypart.  The second number is an additional encumbrance penalty "
                   "caused by wearing either multiple items on one of the bodypart's layers or "
                   "wearing items the wrong way (e.g. a shirt over a backpack).  "
                   "The sum of these values is the effective encumbrance value "
                   "your character has for that bodypart.</color>" ),
                ctxt.get_desc( "MOVE_ARMOR" ),
                ctxt.get_desc( "PREV_TAB" ),
                ctxt.get_desc( "NEXT_TAB" ),
                ctxt.get_desc( "ASSIGN_INVLETS" ),
                ctxt.get_desc( "CHANGE_SIDE" ),
                ctxt.get_desc( "TOGGLE_CLOTH" ),
                ctxt.get_desc( "SORT_ARMOR" ),
                ctxt.get_desc( "EQUIP_ARMOR" ),
                ctxt.get_desc( "EQUIP_ARMOR_HERE" ),
                ctxt.get_desc( "REMOVE_ARMOR" )
            );
        } else if( action == "QUIT" ) {
            exit = true;
        }
    }
}
