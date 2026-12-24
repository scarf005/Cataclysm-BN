#include "iuse.h"
#include "item/book_scanning.h"

#include "action.h"
#include "addiction.h"
#include "action_time_scale.h"
#include "active_tile_data_def.h"
#include "activity_actor.h"
#include "activity_actor_definitions.h"
#include "activity/tile_work.h"
#include "animation.h"
#include "avatar.h"
#include "bionics.h"
#include "game/bodypart.h"
#include "calendar.h"
#include "cata_utility.h"
#include "character.h"
#include "character_functions.h"
#include "character_martial_arts.h"
#include "color.h"
#include "coordinates.h"
#include "crafting.h"
#include "creature.h"
#include "game/damage.h"
#include "debug.h"
#include "item/digital_media.h"
#include "effect.h" // for weed_msg
#include "enums.h"
#include "flag.h"
#include "flat_set.h"
#include "fstream_utils.h"
#include "game.h"
#include "game_constants.h"
#include "game_inventory.h"
#include "handle_liquid.h"
#include "iexamine.h"
#include "int_id.h"
#include "inventory.h"
#include "item.h"
#include "itype.h"
#include "iuse_actor.h" // For firestarter
#include "json.h"
#include "math/line.h"
#include "locations.h"
#include "map/field.h"
#include "map/field_type.h"
#include "map/map.h"
#include "map/map_selector.h"
#include "map/mapdata.h"
#include "map_iterator.h"
#include "martialarts.h"
#include "memory_fast.h"
#include "messages.h"
#include "mongroup.h"
#include "monster.h"
#include "monstergenerator.h"
#include "morale_types.h"
#include "mtype.h"
#include "mutation.h"
#include "npc.h"
#include "options.h"
#include "output.h"
#include "overmap/omdata.h"
#include "overmap/overmap.h"
#include "overmap/overmapbuffer.h"
#include "pimpl.h"
#include "player.h"
#include "player_activity.h"
#include "pldata.h"
#include "math/point.h"
#include "recipe.h"
#include "craft/consume_requirements.h"
#include "craft/recipe_dictionary.h"
#include "input.h"
#include "requirements.h"
#include "ret_val.h"
#include "rng.h"
#include "sounds.h"
#include "speech.h"
#include "utils/string_formatter.h"
#include "utils/string_id.h"
#include "string_input_popup.h"
#include "utils/string_utils.h"
#include "text_snippets.h"
#include "translations.h"
#include "trap.h"
#include "type_id.h"
#include "ui.h"
#include "units/units_utility.h"
#include "value_ptr.h"
#include "vehicle/veh_type.h"
#include "vehicle/vehicle.h"
#include "vehicle/vehicle_part.h"
#include "vehicle/vpart_position.h"
#include "visitable.h"
#include "weather/weather.h"

#include <algorithm>
#include <array>
#include <exception>
#include <functional>
#include <iterator>
#include <optional>
#include <ranges>
#include <set>
#include <string>
#include <utility>
#include <vector>

static const auto ACT_BOLTCUTTING = activity_id( "ACT_BOLTCUTTING" );
static const activity_id ACT_CHOP_PLANKS( "ACT_CHOP_PLANKS" );
static const auto ACT_DIG = activity_id( "ACT_DIG" );
static const auto ACT_DIG_CHANNEL = activity_id( "ACT_DIG_CHANNEL" );
static const auto ACT_HACKSAW = activity_id( "ACT_HACKSAW" );
static const auto ACT_OXYTORCH = activity_id( "ACT_OXYTORCH" );

static const efftype_id effect_earphones( "earphones" );
static const efftype_id effect_music( "music" );
static const efftype_id effect_sleep( "sleep" );

static const skill_id skill_mechanics( "mechanics" );
static const skill_id skill_survival( "survival" );

static const quality_id qual_AXE( "AXE" );
static const quality_id qual_LOCKPICK( "LOCKPICK" );

static const mongroup_id GROUP_FISH( "GROUP_FISH" );

#include "utils/success_chance.h"

void remove_radio_mod( item &it, player &p )
{
    if( !it.has_flag( flag_RADIO_MOD ) ) {
        return;
    }
    p.add_msg_if_player( _( "You remove the radio modification from your %s!" ), it.tname() );
    p.i_add_or_drop( item::spawn( "radio_mod" ) );
    it.unset_flag( flag_RADIO_ACTIVATION );
    it.unset_flag( flag_RADIO_MOD );
    it.unset_flag( flag_RADIOSIGNAL_1 );
    it.unset_flag( flag_RADIOSIGNAL_2 );
    it.unset_flag( flag_RADIOSIGNAL_3 );
    it.unset_flag( flag_RADIOCARITEM );
}

auto iuse::unlocked_mutations( const Character &who ) -> std::vector<trait_id>
{
    using namespace std::views;
    // Old characters may lack the category of their threshold.
    const auto category = who.thresh_category.is_null() ? who.get_highest_category()
                          : who.thresh_category;
    const auto is_base_locked = !get_option<bool>( "canmutprofmut" );
    const auto is_locked = [&]( const mutation_branch & it ) -> bool {
        return ( is_base_locked && who.has_base_trait( it.id ) ) ||
        ( who.crossed_threshold() && who.thresh_tier > it.threshold_tier &&
          std::ranges::contains( it.category, category ) );
    };
    return mutation_branch::get_all()
    | filter( [&]( const auto & it ) { return who.has_trait( it.id ) && !is_locked( it ); } )
    | transform( &mutation_branch::id )
    | std::ranges::to<std::vector<trait_id>>();
}

/* iuse methods return the number of charges expended, which is usually it->charges_to_use().
 * Some items that don't normally use charges return 1 to indicate they're used up.
 * Regardless, returning 0 indicates the item has not been used up,
 * though it may have been successfully activated.
 */
// Returns 0-5 based on how good the fishing spot is, 5 being "Middle of the
// ocean" and 0 being "no"
int iuse::good_fishing_spot( const tripoint_bub_ms &pos )
{
    int fishable_locations = g->get_fishable_locations( 60, pos ).size();
    const oter_id &cur_omt =
        get_overmapbuffer( get_map().get_bound_dimension() ).ter( tripoint_abs_omt( project_to<coords::omt>(
                    bub_to_abs( pos ) ) ) );
    std::string om_id = cur_omt.id().c_str();
    if( fishable_locations < 100 && !g->m.has_flag( "CURRENT", pos ) &&
        om_id.find( "river_" ) == std::string::npos && !cur_omt->is_lake() &&
        !cur_omt->is_lake_shore() ) {
        return 0;
    }
    // I hate I cant use a switch for this.
    // Tiles in range is 144k, so knock off 14k to be nice for max fishing e-'fish'-iency.
    if( fishable_locations >= 10400 ) {
        return 5;
    } else if( fishable_locations < 10400 && fishable_locations >= 7800 ) {
        return 4;
    } else if( fishable_locations < 7800 && fishable_locations >= 5200 ) {
        return 3;
    } else if( fishable_locations < 5200 && fishable_locations >= 2600 ) {
        return 2;//If you cant amass a 10x10 for fishing womp womp.
    } else if( fishable_locations < 2600 && fishable_locations >= 100 ) {
        return 1;
    }
    g->u.add_msg_if_player(
        m_info, _( "You doubt you will catch anything here, best look elsewhere" ) );
    return 0;
}

int iuse::fish_trap( player *p, item *it, bool t, const tripoint_bub_ms &pos )
{
    if( !t ) {
        // Handle deploying fish trap.
        if( it->is_active() ) {
            it->deactivate();
            return 0;
        }

        if( it->charges < 0 ) {
            it->charges = 0;
            return 0;
        }
        if( p->is_mounted() ) {
            p->add_msg_if_player( m_info, _( "You cannot do that while mounted." ) );
            return 0;
        }
        if( p->is_underwater() ) {
            p->add_msg_if_player( m_info, _( "You can't do that while underwater." ) );
            return 0;
        }

        if( it->charges == 0 ) {
            p->add_msg_if_player( _( "Fish are not foolish enough to go in here without bait." ) );
            return 0;
        }

        const std::optional<tripoint_bub_ms> pnt_ = choose_adjacent( _( "Put fish trap where?" ) );
        if( !pnt_ ) {
            return 0;
        }
        const auto pnt = *pnt_;

        if( !g->m.has_flag( "FISHABLE", pnt ) ) {
            p->add_msg_if_player( m_info, _( "You can't fish there!" ) );
            return 0;
        }
        const auto spot = good_fishing_spot( pnt );
        if( spot == 0 ) {
            return 0;
        }
        if( success_chance::fish_trap( { .spot = spot, .bait = it->charges, .survival = p->get_skill_level( skill_survival ) } )
            < 0 &&
            !query_yn(
                _( "With your survival skill and this much bait, you will never catch a fish here.  Set it anyway?" ) ) ) {
            return 0;
        }
        it->activate();
        it->set_age( 0_turns );
        g->m.add_item_or_charges( pnt, it->detach() );
        p->add_msg_if_player( m_info,
                              _( "You place the fish trap, in three hours or so you may catch some fish." ) );

        return 0;

    } else {
        // Handle processing fish trap over time.
        if( it->charges == 0 ) {
            it->deactivate();
            return 0;
        }
        if( it->age() > 3_hours ) {
            it->deactivate();

            if( !g->m.has_flag( "FISHABLE", pos ) ) {
                return 0;
            }
            const auto success = success_chance::fish_trap( { .spot = good_fishing_spot( pos ), .bait = it->charges, .survival = p->get_skill_level( skill_survival ) } );

            it->charges = 0;

            int caught = 0;

            if( success >= 200 ) {
                caught = rng( 2, 4 );
            } else if( success < 200 && success >= 100 ) {
                caught = rng( 1, 2 );
            } else if( success < 100 && success >= 50 ) {
                caught = rng( 0, 2 );
            } else if( success < 50 && success >= 0 ) {
                caught = rng( 0, 1 );
            } else {
                caught = 0;
            }

            if( caught == 0 ) {
                p->practice( skill_survival, rng( 10, 25 ) );
                return 0;
            }
            for( int i = 0; i < caught; i++ ) {
                p->practice( skill_survival, rng( 4, 8 ) );
                const std::vector<mtype_id> fish_group = MonsterGroupManager::GetMonstersFromGroup(
                            GROUP_FISH );
                const mtype_id &fish_mon = random_entry_ref( fish_group );
                g->m.add_item_or_charges( pos, item::make_corpse( fish_mon, it->birthday() + rng( 0_turns,
                                          3_hours ) ) );
            }
        }
        return 0;
    }
}

auto iuse::ma_manual( player *p, item *it, bool, const tripoint_bub_ms & ) -> int
{
    // [CR] - should NPCs just be allowed to learn this stuff? Just like that?

    const auto style_to_learn = martial_art_learned_from( *it->type );

    if( !style_to_learn.is_valid() ) {
        debugmsg( "ERROR: Invalid martial art" );
        return 0;
    }

    p->martial_arts_data->learn_style( style_to_learn, p->is_avatar() );

    return 1;
}

void act_vehicle_siphon( vehicle * ); // veh_interact.cpp

int iuse::pick_lock( player *p, item *it, bool, const tripoint_bub_ms &pos )
{
    if( p->is_npc() ) {
        return 0;
    }
    avatar &you = dynamic_cast<avatar &>( *p );

    std::optional<tripoint_bub_ms> target;
    // Prompt for a target lock to pick, or use the given tripoint
    if( pos == you.bub_pos() ) {
        target = tile_work::select_lock( you );
    } else {
        target = pos;
    }
    if( !target.has_value() || !tile_work::is_pickable( target.value() ) ) {
        return 0;
    }

    int qual = it->get_quality( qual_LOCKPICK );

    /** @EFFECT_DEX speeds up door lock picking */
    /** @EFFECT_MECHANICS speeds up door lock picking */
    int duration;
    if( it->has_flag( flag_PERFECT_LOCKPICK ) ) {
        duration = to_moves<int>( 5_seconds );
    } else {
        duration = std::max( to_moves<int>( 10_seconds ),
                             to_moves<int>( 10_minutes - time_duration::from_minutes( qual ) ) -
                             ( you.dex_cur + you.get_skill_level( skill_mechanics ) ) * 2300 );
    }

    tile_work::start_lockpick( you, { .pos = *target, .moves = duration, .tool = it } );
    return it->type->charges_to_use();
}

static std::string get_music_description()
{
    return SNIPPET.expand( SNIPPET.random_from_category( "<music_description>" ).value_or(
                               translation() ).translated() );
}

void iuse::play_music( player &p, const tripoint_bub_ms &source, const int volume,
                       const int max_morale )
{
    // TODO: what about other "player", e.g. when a NPC is listening or when the PC is listening,
    // the other characters around should be able to profit as well.
    const bool do_effects = p.can_hear( source, volume ) && !p.has_effect( effect_sleep );
    std::string sound = "music";
    if( action_time_scale::once_every_this_tick( 1_hours ) ) {
        // Every 5 minutes, describe the music
        const std::string music = get_music_description();
        if( !music.empty() ) {
            sound = music;
            // descriptions aren't printed for sounds at our position
            if( p.bub_pos() == source && p.can_hear( source, volume ) ) {
                p.add_msg_if_player( _( "You listen to %s" ), music );
            }
        }
    }
    // do not process mp3 player
    if( volume != 0 ) {
        sound_event se;
        se.origin = source;
        se.volume = volume;
        se.category = sounds::sound_t::music;
        se.description = sound;
        sounds::sound( se );
    }
    if( do_effects ) {
        p.add_effect( effect_music, 1_turns );
        p.add_morale( MORALE_MUSIC, 1, max_morale, 5_minutes, 2_minutes, true );
        // mp3 player reduces hearing
        if( volume == 0 ) {
            p.add_effect( effect_earphones, 1_turns );
        }
    }
}

void iuse::cut_log_into_planks( player &p )
{
    if( p.is_mounted() ) {
        p.add_msg_if_player( m_info, _( "You cannot do that while mounted." ) );
        return;
    }
    const int moves = to_moves<int>( 20_minutes );
    p.add_msg_if_player( _( "You cut the log into planks." ) );

    p.assign_activity( ACT_CHOP_PLANKS, moves, -1 );
    p.activity->placement = p.abs_pos();
}

int iuse::chop_moves( Character &ch, item &tool )
{
    // quality of tool
    const int quality = tool.get_quality( qual_AXE );

    // attribute; regular tools - based on STR, powered tools - based on DEX
    const int attr = tool.has_flag( flag_POWERED ) ? ch.dex_cur : ch.str_cur;

    return to_moves<int>( std::max( 10_minutes, time_duration::from_minutes( 60 - attr ) / quality ) );
}

namespace
{

struct cut_choice {
    std::string_view kind;
    /// What the user reads after choosing the own tile.
    std::vector<std::string> self_messages;
};

/// Asks for a tile next to the user that the tool can cut.
auto choose_cut_target( const player &p, const cut_choice &opts ) -> std::optional<tripoint_bub_ms>
{
    const auto can_cut = [&]( const tripoint_bub_ms & pos ) {
        return pos != p.bub_pos() && tile_work::cut_data_at( pos, opts.kind ) != nullptr;
    };
    const auto pos = choose_adjacent_highlight( _( "Cut up metal where?" ),
                     _( "There is no metal to cut up nearby." ), can_cut, false );
    if( !pos || can_cut( *pos ) ) {
        return pos;
    }
    if( *pos == p.bub_pos() ) {
        for( const auto &text : opts.self_messages ) {
            p.add_msg_if_player( m_info, text );
        }
    } else {
        p.add_msg_if_player( m_info, _( "You can't cut that." ) );
    }
    return std::nullopt;
}

} // namespace

int iuse::oxytorch( player *p, item *it, bool, const tripoint_bub_ms & )
{
    if( p->is_npc() ) {
        // Long action
        return 0;
    }
    if( p->is_mounted() ) {
        p->add_msg_if_player( m_info, _( "You cannot do that while mounted." ) );
        return 0;
    }
    static const quality_id GLARE( "GLARE" );
    if( !p->has_quality( GLARE, 2 ) ) {
        p->add_msg_if_player( m_info, _( "You need welding goggles to do that." ) );
        return 0;
    }

    const auto pos = choose_cut_target( *p, {
        .kind = "oxytorch", .self_messages = { _( "Yuck.  Acetylene gas smells weird." ) }
    } );
    if( !pos ) {
        return 0;
    }
    const auto fuel_requirement = it->ammo_required() *
                                  to_seconds<int>( tile_work::cut_data_at( *pos, "oxytorch" )->duration() );
    if( fuel_requirement > it->ammo_remaining() ) {
        p->add_msg_if_player( m_bad,
                              _( "Your %1$s doesn't have enough charges to cut this, %2$s required." ), it->tname(),
                              fuel_requirement );
        return 0;
    }

    tile_work::start_cut( *p, { .type = ACT_OXYTORCH, .kind = "oxytorch", .pos = *pos, .tool = *it } );
    return 0;
}

int iuse::hacksaw( player *p, item *it, bool t, const tripoint_bub_ms & )
{
    if( !p || t ) {
        return 0;
    }
    if( p->is_mounted() ) {
        p->add_msg_if_player( m_info, _( "You cannot do that while mounted." ) );
        return 0;
    }

    const auto pos = choose_cut_target( *p, {
        .kind = "hacksaw",
        .self_messages = { _( "Why would you do that?" ), _( "You're not even chained to a boiler." ) }
    } );
    if( pos ) {
        tile_work::start_cut( *p, { .type = ACT_HACKSAW, .kind = "hacksaw", .pos = *pos, .tool = *it } );
    }
    return 0;
}

int iuse::boltcutters( player *p, item *it, bool, const tripoint_bub_ms & )
{
    if( p->is_mounted() ) {
        p->add_msg_if_player( m_info, _( "You cannot do that while mounted." ) );
        return 0;
    }

    const auto pos = choose_cut_target( *p, {
        .kind = "boltcut",
        .self_messages = { _( "You neatly sever all of the veins and arteries in your body.  Oh wait, Never mind." ) }
    } );
    if( pos ) {
        tile_work::start_cut( *p, { .type = ACT_BOLTCUTTING, .kind = "boltcut", .pos = *pos, .tool = *it } );
    }
    return 0;
}

int iuse::handle_ground_graffiti( player &p, item *it, const std::string &prefix,
                                  const tripoint_bub_ms &where )
{
    string_input_popup popup;
    std::string message = popup
                          .description( prefix + " " + _( "(To delete, clear the text and confirm)" ) )
                          .text( g->m.has_graffiti_at( where ) ? g->m.graffiti_at( where ) : std::string() )
                          .identifier( "graffiti" )
                          .query_string();
    if( popup.canceled() ) {
        return 0;
    }

    bool grave = g->m.ter( where ) == t_grave_new;
    int move_cost;
    if( message.empty() ) {
        if( g->m.has_graffiti_at( where ) ) {
            move_cost = 3 * g->m.graffiti_at( where ).length();
            g->m.delete_graffiti( where );
            if( grave ) {
                p.add_msg_if_player( m_info, _( "You blur the inscription on the grave." ) );
            } else {
                p.add_msg_if_player( m_info, _( "You manage to get rid of the message on the surface." ) );
            }
        } else {
            return 0;
        }
    } else {
        g->m.set_graffiti( where, message );
        if( grave ) {
            p.add_msg_if_player( m_info, _( "You carve an inscription on the grave." ) );
        } else {
            p.add_msg_if_player( m_info, _( "You write a message on the surface." ) );
        }
        move_cost = 2 * message.length();
    }
    p.moves -= move_cost;
    if( it != nullptr ) {
        return it->type->charges_to_use();
    } else {
        return 0;
    }
}

namespace
{
auto is_hackable_robot( const monster &mon ) -> bool
{
    // HackPRO targets electronic robots regardless of species naming.
    return mon.has_flag( MF_ELECTRONIC );
}

} // namespace

bool iuse::robotcontrol_can_target( player *p, const monster &m )
{
    return !m.is_dead()
           && is_hackable_robot( m )
           && m.friendly == 0
           && rl_dist( p->bub_pos(), m.bub_pos() ) <= 10;
}

int iuse::autoclave( player *p, item *, bool, const tripoint_bub_ms &pos )
{
    iexamine::autoclave_empty( *p, pos );
    return 0;
}

bool item::release_monster( const tripoint_bub_ms &target, const int radius )
{
    shared_ptr_fast<monster> new_monster = make_shared_fast<monster>();
    try {
        ::deserialize( *new_monster, get_var( "contained_json", "" ) );
    } catch( const std::exception &e ) {
        debugmsg( _( "Error restoring monster: %s" ), e.what() );
        return false;
    }
    if( !g->place_critter_around( new_monster, target, radius ) ) {
        return false;
    }
    erase_var( "contained_name" );
    erase_var( "contained_json" );
    erase_var( "name" );
    erase_var( "weight" );
    return true;
}

// didn't want to drag the monster:: definition into item.h, so just reacquire the monster
// at target
int item::contain_monster( const tripoint_bub_ms &target )
{
    const monster *const mon_ptr = g->critter_at<monster>( target );
    if( !mon_ptr ) {
        return 0;
    }
    const monster &f = *mon_ptr;

    set_var( "contained_json", ::serialize( f ) );
    set_var( "contained_name", f.type->nname() );
    set_var( "name", string_format( _( "%s holding %s" ), type->nname( 1 ),
                                    f.type->nname() ) );
    // Need to add the weight of the empty container because item::weight uses the "weight" variable directly.
    set_var( "weight", to_milligram( type->weight + f.get_weight() + f.get_carried_weight() ) );
    g->remove_zombie( f );
    return 0;
}

int iuse::craft( player *p, item *it, bool, const tripoint_bub_ms & )
{
    if( p->is_mounted() ) {
        p->add_msg_if_player( m_info, _( "You cannot do that while mounted." ) );
        return 0;
    }

    const std::string craft_name = it->tname();

    if( !it->is_craft() ) {
        debugmsg( "Attempted to start working on non craft '%s.'  Aborting.", craft_name );
        return 0;
    }

    if( !p->can_continue_craft( *it ) ) {
        return 0;
    }
    const recipe &rec = it->get_making();
    if( p->has_recipe( &rec, p->crafting_inventory(),
                       character_funcs::get_crafting_helpers( *p ) ) == -1 ) {
        p->add_msg_player_or_npc(
            _( "You don't know the recipe for the %s and can't continue crafting." ),
            _( "<npcname> doesn't know the recipe for the %s and can't continue crafting." ),
            rec.result_name() );
        return 0;
    }

    bench_location best_bench = find_best_bench( *p, *it );
    p->add_msg_player_or_npc(
        pgettext( "in progress craft", "You start working on the %s." ),
        pgettext( "in progress craft", "<npcname> starts working on the %s." ), craft_name );

    {
        const recipe &rec = it->get_making();
        auto actor = std::make_unique<craft_activity_actor>(
                         &rec,
                         it->charges,
                         it->get_counter(),
                         best_bench.position,
                         std::vector<comp_selection<item_comp>> {},
                         it->get_cached_tool_selections(),
                         it->get_var( "craft_tools_fully_prepaid", 0 ) == 1
                     );
        auto craft_activity = std::make_unique<player_activity>( std::move( actor ) );
        craft_activity->targets.emplace_back( it );
        p->assign_activity( std::move( craft_activity ) );
    }

    return 0;
}

void use_function::dump_info( const item &it, std::vector<iteminfo> &dump ) const
{
    if( actor != nullptr ) {
        actor->info( it, dump );
    }
}

ret_val<bool> use_function::can_call( const Character &p, const item &it, bool t,
                                      const tripoint_bub_ms &pos ) const
{
    if( actor == nullptr ) {
        return ret_val<bool>::make_failure( _( "You can't do anything interesting with your %s." ),
                                            it.tname() );
    }

    return actor->can_use( p, it, t, pos );
}

int use_function::call( player &p, item &it, bool active, const tripoint_bub_ms &pos ) const
{
    return actor->use( p, it, active, pos );
}
