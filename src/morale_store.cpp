#include "morale_store.h"

#include "avatar.h"
#include "catacharset.h"
#include "debug.h"
#include "effect.h"
#include "engine_client/calculation.h"
#include "game.h"
#include "json.h"
#include "morale.h"
#include "overmap/overmap_store.h"
#include "world.h"

#include <atomic>
#include <cstdint>
#include <exception>
#include <nlohmann/json.hpp>
#include <optional>
#include <sstream>
#include <utility>

namespace morale_store
{
namespace
{
using nlohmann::json;

struct holder {
    std::uint64_t session = 0;
    std::string player;
    auto operator==( const holder & ) const -> bool = default;
};

/// Whose mood the server has.
auto held = std::optional<holder> {};
/// Workers make NPCs and ask about their moods, so they compare only this.
auto held_mood = std::atomic<const player_morale *> {nullptr};

/// Nothing if no server can keep a mood of this game.
auto present() -> std::optional<holder>
{
    return overmap_store::session().transform( []( const std::uint64_t session ) {
        return holder{.session = session, .player = base64_encode( get_avatar().get_save_id() )};
    } );
}

struct body : Character {
    /// Each avatar that takes the place of another one moves its mood into the same object.
    static auto mood() -> player_morale & { return *( get_avatar().*&body::morale ); } // *NOPAD*
};

auto ask( const std::string &method, const std::string &player, json params ) -> json
{
    params["player"] = player;
    return g->get_active_world()->request( "morale_store." + method, std::move( params ) ).result;
}

auto points_of( const player_morale &mood ) -> std::string
{
    auto text = std::ostringstream{};
    auto out = JsonOut( text );
    out.start_object();
    mood.store( out );
    out.end_object();
    return text.str();
}

/// Begin a new mood for the body of the avatar. The points come last, because each cause changes them.
auto begin_again( const std::string &points ) -> void
{
    auto fresh = player_morale{};
    const auto now = causes( get_avatar() );
    for( const auto &trait : now.traits ) { fresh.on_mutation_gain( trait ); }
    for( const auto *const garment : now.worn ) { fresh.on_item_wear( *garment ); }
    for( const auto &effect : now.effects ) { fresh.on_effect_int_change( effect ); }
    fresh.on_perceived_pain( now.perceived_pain );
    auto text = std::istringstream( points );
    auto in = JsonIn( text );
    fresh.load( in.get_object() );
    body::mood() = std::move( fresh );
}

auto let_go() -> void
{
    held_mood = nullptr;
    held.reset();
}

} // namespace

auto is_held( const player_morale &mood ) -> bool
{
    return held_mood == &mood && held->session == overmap_store::session();
}

auto is_saved( const player_morale &mood ) -> bool
{
    return is_held( mood ) && must_wait() && held == present();
}

auto must_wait() -> bool
{
    const auto *const world = g->get_active_world();
    return world && world->is_save_tx_active();
}

auto open() -> bool
{
    const auto now = present();
    if( now && held == now ) { return true; }
    // Another character took the place of the held one.
    discard();
    if( !now ) { return false; }
    try {
        // Whatever the server still has of this name, the engine has the mood that counts.
        ask( "discard", now->player, json::object() );
        ask( "open", now->player, json::object() );
    } catch( const calculation::world_in_use & ) {
        throw;
    } catch( const std::exception &err ) {
        DebugLog( DL::Error, DC::Main ) << "The engine saves the morale itself: " << err.what();
        return false;
    }
    const auto points = points_of( body::mood() );
    begin_again( points );
    held = now;
    held_mood = &body::mood();
    return true;
}

namespace
{
auto take_back( const bool required ) -> bool
{
    if( !is_held( body::mood() ) ) {
        let_go();
        return false;
    }
    const auto points = points_of( body::mood() );
    try {
        ask( "discard", held->player, json::object() );
    } catch( const std::exception &err ) {
        if( required ) { throw; }
        DebugLog( DL::Error, DC::Main ) << "Could not discard the morale: " << err.what();
    }
    let_go();
    begin_again( points );
    return true;
}
} // namespace

auto discard() -> void { take_back( false ); }

auto suspend() -> bool { return take_back( true ); }

auto flush() -> void
{
    // Any read sends the changes.
    if( is_held( body::mood() ) ) { body::mood().get_level(); }
}

auto rename( const std::string &from, const std::string &to ) -> void
{
    if( held && held->player == from ) { held->player = to; }
}

auto step( json wish ) -> json
{
    auto answer = json{};
    calculation::decode_or_fail( "morale_store.step", json{}, [&]( const json & ) {
        answer = ask( "step", held->player, std::move( wish ) ).at( "mood" );
    } );
    return answer;
}

auto causes( const Character &who ) -> morale_causes
{
    auto result = morale_causes{
        .traits = who.get_mutations(),
        .perceived_pain = who.get_perceived_pain()
    };
    for( const item * const &garment : who.worn ) { result.worn.push_back( garment ); }
    for( const auto& [type, parts] : who.get_effects() ) {
        for( const auto& [part, effect] : parts ) {
            if( effect.is_removed() ) { continue; }
            result.effects.push_back( {
                .id = effect.get_id(), .intensity = effect.get_intensity(), .part = effect.get_bp()
            } );
        }
    }
    return result;
}

} // namespace morale_store
