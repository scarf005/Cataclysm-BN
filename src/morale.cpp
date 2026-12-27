#include "morale.h"

#include "avatar.h"
#include "catalua/save_hook.h"
#include "debug.h"
#include "effect.h"
#include "engine_client/calculation.h"
#include "engine_client/engine_client_component.h"
#include "flag.h"
#include "forked_process.h"
#include "game/bodypart.h"
#include "engine_client/engine_client_panels.h"
#include "item.h"
#include "itype.h"
#include "json.h"
#include "morale_store.h"
#include "morale_types.h"
#include "output.h"
#include "translations.h"
#include "utils/string_formatter.h"

#include <algorithm>
#include <atomic>
#include <mutex>
#include <ranges>
#include <set>
#include <stdexcept>
#include <utility>

using nlohmann::json;

namespace
{

/// The connection between all characters of this program and their moods in exp-server.
class mood_session
{
    public:
        /// One request after the other, from any thread: map generation makes people, too.
        auto step( json request ) -> json {
            const auto guard = std::lock_guard( lock_ );
            open();
            request.update( {{"session", session_}, {"step", step_ + 1}, {"gone", gone_}} );
            auto answer = json{};
            // A failure throws in a test. The next request then opens a session without the old moods.
            const auto session = std::exchange( session_, 0 );
            calculation::demand( "morale.step/1", request, [&]( const json & result ) {
                answer = result.at( "mood" );
            } );
            session_ = session;
            ++step_;
            gone_ = json::array();
            return answer;
        }

        /// Whether exp-server has a rule for this trait or effect of its own.
        auto minds( const char *kind, const std::string &id ) -> bool {
            const auto guard = std::lock_guard( lock_ );
            open();
            return minded_.contains( {kind, id} );
        }

        auto forget( std::uint64_t id ) -> void {
            const auto guard = std::lock_guard( lock_ );
            gone_.push_back( id );
        }

        auto forget_all() -> void {
            session_ = 0;
        }

    private:
        auto open() -> void {
            if( session_ != 0 ) { return; }
            // A repeat of the request has the same number, so that a late one does not drop the moods.
            calculation::demand( "morale.open/1", {{"opening", calculation::opening()}}, [&](
                const json & result ) {
                for( const auto *const kind : {"traits", "effects"} ) {
                    for( const auto &id : result.at( kind ) ) {
                        minded_.emplace( kind, id.get<std::string>() );
                    }
                }
                session_ = result.at( "session" );
            } );
            step_ = 0;
            gone_ = json::array();
        }

        std::mutex lock_;
        std::uint64_t session_ = 0;
        std::uint64_t step_ = 0;
        json gone_ = json::array();
        std::set<std::pair<std::string, std::string>> minded_;
};

/// Never destroyed, because characters in static storage outlive it otherwise.
auto moods() -> mood_session & // *NOPAD*
{
    static auto *const session = new mood_session{};
    return *session;
}

} // namespace

auto forked_process::forget_moods() -> void
{
    moods().forget_all();
}

namespace
{

auto next_id() -> std::uint64_t
{
    static auto last = std::atomic<std::uint64_t> {0};
    return ++last;
}

auto garment( const item &it ) -> json
{
    auto parts = json{};
    if( const auto covered = body_part_set( it.get_covered_body_parts() ); covered.any() ) {
        parts = json::array();
        for( const auto &bp : get_avatar().get_all_body_parts() ) {
            if( covered.test( bp.id() ) ) { parts.push_back( {bp.id().str(), bp->stylish_bonus} ); }
        }
    }
    return {{"item", it.typeId().str()},
        {"fancy", it.has_flag( flag_FANCY )},
        {"super_fancy", it.has_flag( flag_SUPER_FANCY )},
        {"parts", std::move( parts )}};
}

/// Nothing if the effect cannot change morale.
auto described( const morale_causes::effect_level &now ) -> std::optional<json>
{
    const auto &type = now.id->get_morale_type();
    if( !type && !moods().minds( "effects", now.id.str() ) ) { return std::nullopt; }
    auto result = json{{"effect", now.id.str()}, {"part", nullptr}, {"intensity", now.intensity}};
    if( now.part ) {
        const auto hot = now.id == efftype_id( "hot" );
        result["part"] = now.part.str();
        result["modifier"] = hot ? now.part->hot_morale_mod : now.part->cold_morale_mod;
    }
    if( type ) {
        const auto lasts = type->is_permanent();
        if( !lasts ) {
            debugmsg( "Effect \"%s\" has the morale type \"%s\", which is not permanent.",
                      now.id.str(), type.str() );
        }
        const auto amount =
            effect( &*now.id, 1_turns, now.part, now.intensity, calendar::turn_zero )
            .get_amount( "MORALE" );
        result["morale"] = {type.str(), lasts ? amount : 0};
    }
    return result;
}

auto name_of( const json &source ) -> std::string
{
    const auto type = morale_type( source.at( "type" ).get<std::string>() );
    if( !type.is_valid() ) { return type.str(); }
    const auto &from = source.at( "source" );
    if( !from.contains( "item_type" ) ) { return type->describe(); }
    const auto item_type = itype_id( from.at( "item_type" ).get<std::string>() );
    return type->describe( item_type->nname( 1 ) );
}

} // namespace

player_morale::player_morale(): id_( next_id() ) {}

player_morale::~player_morale()
{
    if( sent_ ) { moods().forget( id_ ); }
}

auto player_morale::operator=( player_morale &&other ) noexcept -> player_morale & // *NOPAD*
{
    std::swap( id_, other.id_ );
    std::swap( pain_, other.pain_ );
    std::swap( checked_, other.checked_ );
    std::swap( changes_, other.changes_ );
    std::swap( sent_, other.sent_ );
    std::swap( level_, other.level_ );
    std::swap( values_, other.values_ );
    return *this;
}

namespace
{
auto check_morale_change( const player_morale &mood ) -> void
{
    if( cata::in_save_hook() && morale_store::is_held( mood ) ) {
        throw std::runtime_error( "avatar morale cannot change while a save is open" );
    }
}
} // namespace

auto player_morale::change( json what ) -> void
{
    check_morale_change( *this );
    changes_.push_back( std::move( what ) );
    // Someone who was away for years catches up without a read, and a request has a longest size.
    if( changes_.size() >= 1000 ) { refresh(); }
}

auto player_morale::disturb() -> void
{
    checked_.clear();
    pain_.reset();
}

auto player_morale::ask( json wish ) const -> json
{
    const auto held = morale_store::is_held( *this );
    // A change during a save belongs to the next one. Until then a read does not see it.
    const auto waits = held && morale_store::must_wait();
    wish["changes"] = waits ? json::array() : changes_;
    if( !held ) { wish["id"] = id_; }
    auto answer = held ? morale_store::step( std::move( wish ) ) : moods().step( std::move( wish ) );
    if( !waits ) { changes_ = json::array(); }
    sent_ = true;
    level_ = answer.at( "level" );
    values_.clear();
    for( const auto &value : answer.at( "values" ) ) {
        values_.emplace_back( morale_type( value.at( 0 ).get<std::string>() ), value.at( 1 ).get<int>() );
    }
    for( const auto &problem : answer.at( "problems" ) ) {
        debugmsg( "Morale: %s", problem.get<std::string>() );
    }
    return answer;
}

auto player_morale::refresh() const -> void
{
    if( !changes_.empty() ) { ask( json::object() ); }
}

auto player_morale::add( const morale_type &type, const morale_bonus &what ) -> void
{
    if( what.duration == 0_turns ) {
        if( !type->is_permanent() ) {
            debugmsg( "Tried to set a non-permanent morale \"%s\" as permanent.", type.str() );
            return;
        }
    }
    // Even a passing bonus takes the place of the lasting one of the same type.
    if( type->is_permanent() ) { disturb(); }
    change( {
        {"op", "add"},
        {"type", type.str()},
        {"item", what.item_type ? json( what.item_type->get_id().str() ) : json{}},
        {"bonus", what.bonus},
        {"max_bonus", what.max_bonus},
        {"duration", to_turns<int>( what.duration )},
        {"decay_start", to_turns<int>( what.decay_start )},
        {"capped", what.capped}} );
}

auto player_morale::remove( const morale_type &type ) -> void
{
    // Some rules remove a type every minute, whether it is there or not.
    if( changes_.empty() && !has( type ) ) { return; }
    disturb();
    change( {{"op", "remove"}, {"type", type.str()}} );
}

auto player_morale::clear() -> void
{
    checked_.clear();
    change( {{"op", "clear"}} );
}

auto player_morale::decay( const time_duration &ticks ) -> void
{
    change( {{"op", "decay"}, {"turns", to_turns<int>( ticks )}} );
}

auto player_morale::on_mutation_gain( const trait_id &mid ) -> void
{
    if( !moods().minds( "traits", mid.str() ) ) { return; }
    checked_.clear();
    change( {{"op", "trait"}, {"id", mid.str()}, {"active", true}} );
}

auto player_morale::on_mutation_loss( const trait_id &mid ) -> void
{
    if( !moods().minds( "traits", mid.str() ) ) { return; }
    checked_.clear();
    change( {{"op", "trait"}, {"id", mid.str()}, {"active", false}} );
}

auto player_morale::on_perceived_pain( int pain ) -> void
{
    if( pain == pain_ ) { return; }
    checked_.clear();
    change( {{"op", "pain"}, {"value", pain}} );
    pain_ = pain;
}

auto player_morale::on_item_wear( const item &it ) -> void
{
    checked_.clear();
    auto what = garment( it );
    what["op"] = "wear";
    change( std::move( what ) );
}

auto player_morale::on_item_takeoff( const item &it ) -> void
{
    checked_.clear();
    auto what = garment( it );
    what["op"] = "take_off";
    change( std::move( what ) );
}

auto player_morale::on_effect_int_change( const morale_causes::effect_level &now ) -> void
{
    auto what = described( now );
    if( !what ) { return; }
    checked_.clear();
    ( *what )["op"] = "effect";
    change( std::move( *what ) );
}

auto player_morale::check( const morale_causes &causes ) -> bool
{
    auto what = json{
        {"worn", json::array()},
        {"traits", json::array()},
        {"effects", json::array()},
        {"pain", causes.perceived_pain}};
    for( const auto *const it : causes.worn ) { what["worn"].push_back( garment( *it ) ); }
    for( const auto &mid : causes.traits ) {
        if( moods().minds( "traits", mid.str() ) ) { what["traits"].push_back( mid.str() ); }
    }
    for( const auto &now : causes.effects ) {
        if( auto effect = described( now ) ) { what["effects"].push_back( std::move( *effect ) ); }
    }
    auto text = what.dump( -1, ' ', false, json::error_handler_t::replace );
    // Nothing that this compares has changed since the last time.
    if( text == checked_ ) { return true; }
    check_morale_change( *this );
    what["op"] = "check";
    changes_.push_back( std::move( what ) );
    const auto recovered = ask( json::object() ).at( "recovered" ).get<bool>();
    pain_ = causes.perceived_pain;
    checked_ = std::move( text );
    return !recovered;
}

auto player_morale::has( const morale_type &type ) const -> bool
{
    refresh();
    return std::ranges::contains( values_ | std::views::keys, type );
}

auto player_morale::get( const morale_type &type ) const -> int
{
    refresh();
    const auto found = std::ranges::find( values_, type, &std::pair<morale_type, int>::first );
    return found == values_.end() ? 0 : found->second;
}

auto player_morale::get_level() const -> int
{
    refresh();
    return level_;
}

auto player_morale::store( JsonOut &jsout ) const -> void
{
    jsout.member( "morale" );
    jsout.start_array();
    // Someone whose morale never changed, such as most people that map generation makes, has none.
    const auto known = sent_ || !changes_.empty();
    for( const auto &point : known ? ask( {{"save", true}} ).at( "points" ) : json::array() ) {
        const auto &source = point.at( "subtype" );
        jsout.start_object();
        jsout.member( "type", point.at( "type" ).get<std::string>() );
        jsout.member( "subtype" );
        jsout.start_object();
        for( const auto& [name, value] : source.items() ) {
            jsout.member( name, value.get<std::string>() );
        }
        jsout.end_object();
        for( const auto *const name : {"bonus", "duration", "decay_start", "age"} ) {
            jsout.member( name, point.at( name ).get<int>() );
        }
        jsout.end_object();
    }
    jsout.end_array();
}

auto player_morale::load( const JsonObject &jsin ) -> void
{
    jsin.allow_omitted_members();
    if( !jsin.has_member( "morale" ) ) { return; }
    disturb();
    auto points = json{};
    if( jsin.has_array( "morale" ) ) {
        // The text may go on with the comma behind the list.
        const auto text = jsin.get_array( "morale" ).str();
        // A million bytes are 5000 points. More would not fit in one request.
        if( text.size() <= 1'000'000 ) {
            points = json::parse( text.substr( 0, text.rfind( ']' ) + 1 ), nullptr, false );
        }
    }
    // A damaged save must not end the game. exp-server leaves out the points that it cannot read.
    if( !points.is_array() ) {
        debugmsg( "The morale in the save is damaged.  It starts empty." );
        points = json::array();
    }
    change( {{"op", "load"}, {"points", std::move( points )}} );
}

auto player_morale::panel( int focus_eq, int pain_penalty,
                           int fatigue_cap ) const -> engine_client::screen_view
{
    namespace ec = engine_client;
    const auto signed_or_dash = []( int value ) {
        return value == 0 ? std::string( "-" ) : string_format( "%+d", value );
    };
    auto sources = ask( {{"window", true}} ).at( "window" );
    auto rows = std::vector<ec::row> {};
    const auto add_group = [&]( bool good, const std::string & label, int total ) {
        const auto group = std::string( good ? "group:1" : "group:2" );
        const auto *const color = good ? "c_green" : "c_light_red";
        const auto add_row = [&]( ec::row row, const std::string & value, const std::string & color ) {
            row.selectable = false;
            row.columns = {{.key = "value", .label = _( "Value" ), .value = value, .color = color}};
            row.color = color;
            rows.push_back( std::move( row ) );
        };
        add_row( {.id = group, .label = label, .header = true}, signed_or_dash( total ),
                 total == 0 ? "c_dark_gray" : color );
        auto members = std::vector<std::pair<int, std::string>> {};
        for( const auto &source : sources.at( "sources" ) ) {
            if( source.at( "good" ) == good ) {
                members.emplace_back( -source.at( "percent" ).get<int>(), name_of( source ) );
            }
        }
        std::ranges::sort( members, localized_compare );
        for( auto place = 1; const auto& [percent, name] : members ) {
            add_row( {.id = group + ":" + std::to_string( place++ ), .label = name, .parent_id = group},
                     string_format( "%d%%", -percent ), percent == 0 ? "c_dark_gray" : color );
        }
    };
    if( !sources.at( "sources" ).empty() ) {
        add_group( true, _( "Total positive morale" ), sources.at( "good" ) );
        add_group( false, _( "Total negative morale" ), -sources.at( "bad" ).get<int>() );
    }
    auto stats = std::vector<ec::panel_stat> {};
    const auto add_stat = [&]( const std::string & label, const std::string & value ) {
        stats.push_back(
        {.key = "summary:" + std::to_string( stats.size() ), .label = label, .value = value} );
    };
    add_stat( _( "Total morale:" ), signed_or_dash( level_ ) );
    if( pain_penalty != 0 ) { add_stat( _( "Pain level:" ), signed_or_dash( -pain_penalty ) ); }
    if( fatigue_cap != 0 ) { add_stat( _( "Fatigue Morale Cap:" ), std::to_string( fatigue_cap ) ); }
    add_stat( _( "Focus trends towards:" ), std::to_string( focus_eq ) );

    return ec::screen_view{
        .kind = "morale",
        .title = _( "Morale" ),
        .root = ec::panel(
        {
            .id = "morale",
            .stats = stats,
            .child = ec::list(
            {
                .id = "morale:sources",
                .rows = rows,
                .selection = "none",
                .empty = _( "Nothing affects your morale" )} )} )};
}

void avatar::disp_morale()
{
    engine_client::show_panel( "morale" );
}
