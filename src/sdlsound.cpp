#include "sdlsound.h"
#include "sounds.h"

bool sounds::sound_enabled = false;

#if defined(SDL_SOUND)

#include <map>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "cached_options.h"
#include "debug.h"
#include "engine_client/engine_client_presentation.h"
#include "init.h"
#include "json.h"
#include "options.h"
#include "utils/path_info.h"
#include "math/rng_scope.h"
#include "rng.h"
#include "units_angle.h"

#define dbg(x) DebugLogFL((x),DC::SDL)

// ── Types ──────────────────────────────────────────────────────────────────────

using id_and_variant = std::pair<std::string, std::string>;

struct sound_effect_resource {
    std::string path;
};

struct sound_effect {
    int volume;
    int resource_id;
};

struct sfx_resources_t {
    std::vector<sound_effect_resource> resource;
    std::map<id_and_variant, std::vector<sound_effect>> sound_effects;
};

namespace
{

/// The reserved channels a group fades together, for the clients of the headless protocol engine.
auto group_channels( const sfx::group group ) -> std::vector<sfx::channel>
{
    using ch = sfx::channel;
    switch( group ) {
        case sfx::group::time_of_day:
            return { ch::daytime_outdoors_env, ch::nighttime_outdoors_env };
        case sfx::group::weather:
            return { ch::underground_env, ch::indoors_env, ch::indoors_rain_env, ch::outdoors_snow_env,
                     ch::outdoors_flurry_env, ch::outdoors_thunderstorm_env, ch::outdoors_rain_env,
                     ch::outdoors_drizzle_env, ch::outdoor_blizzard };
        case sfx::group::context_themes:
            return { ch::danger_extreme_theme, ch::danger_high_theme, ch::danger_medium_theme, ch::danger_low_theme };
        case sfx::group::fatigue:
            return { ch::stamina_75, ch::stamina_50, ch::stamina_35 };
    }
    return {};
}

} // namespace

static std::string current_soundpack_path;

static std::unordered_map<std::string, int> unique_paths;
static sfx_resources_t sfx_resources;

// ── Initialization / Shutdown ─────────────────────────────────────────────────

auto init_sound() -> bool
{
    // The headless protocol engine plays nothing: its clients play the sounds it publishes.
    return false;
}

auto shutdown_sound() -> void
{
    sfx_resources.resource.clear();
    sfx_resources.sound_effects.clear();
}

auto play_music( const std::string &playlist ) -> void
{
    engine_client::presentation::record_music( playlist );
}

auto stop_music() -> void
{
    engine_client::presentation::record_music( {} );
}

auto update_volumes() -> void {}

// ── SFX resource management ───────────────────────────────────────────────────

static auto add_sfx_path( const std::string &path ) -> int
{
    const auto find_result = unique_paths.find( path );
    if( find_result != unique_paths.end() ) {
        return find_result->second;
    }
    const int result = sfx_resources.resource.size();
    sound_effect_resource new_resource;
    new_resource.path = path;
    sfx_resources.resource.push_back( std::move( new_resource ) );
    unique_paths[path] = result;
    return result;
}

// ── sfx:: JSON loading ────────────────────────────────────────────────────────

auto sfx::load_sound_effects( const JsonObject &jsobj ) -> void
{
    // The headless protocol engine reads the sound pack to know which sounds it has.
    const id_and_variant key( jsobj.get_string( "id" ), jsobj.get_string( "variant", "default" ) );
    const int volume = jsobj.get_int( "volume", 100 );
    auto &effects = sfx_resources.sound_effects[key];

    for( const std::string file : jsobj.get_array( "files" ) ) {
        sound_effect new_sound_effect;
        new_sound_effect.volume      = volume;
        new_sound_effect.resource_id = add_sfx_path( file );
        effects.push_back( new_sound_effect );
    }
}

auto sfx::load_sound_effect_preload( const JsonObject &jsobj ) -> void
{
    jsobj.allow_omitted_members();
}

auto sfx::load_playlist( const JsonObject &jsobj ) -> void
{
    jsobj.allow_omitted_members();
}

// ── Effect lookup ─────────────────────────────────────────────────────────────

static auto find_random_effect( const id_and_variant &id_variants_pair ) -> const sound_effect *
{
    const auto iter = sfx_resources.sound_effects.find( id_variants_pair );
    if( iter == sfx_resources.sound_effects.end() ) {
        return nullptr;
    }
    // Only clients with sound play effects.
    const auto scope = rng_scope( rng_gfx_engine() );
    return &random_entry_ref( iter->second );
}

static auto find_random_effect( const std::string &id,
                                const std::string &variant ) -> const sound_effect *
{
    const sound_effect *eff = find_random_effect( id_and_variant( id, variant ) );
    if( eff != nullptr ) {
        return eff;
    }
    return find_random_effect( id_and_variant( id, "default" ) );
}

auto sfx::has_variant_sound( const std::string &id, const std::string &variant ) -> bool
{
    return find_random_effect( id, variant ) != nullptr;
}

// ── Playback ──────────────────────────────────────────────────────────────────

auto sfx::play_variant_sound( const std::string &id, const std::string &variant,
                              const int volume, const bool stacks ) -> void
{
    engine_client::presentation::record_sound_effect( { .id = id, .variant = variant, .volume = volume, .stacks = stacks } );
}

auto sfx::play_variant_sound( const std::string &id, const std::string &variant, const int volume,
                              const units::angle angle,
                              double /*pitch_min*/, double /*pitch_max*/, const bool stacks ) -> void
{
    engine_client::presentation::record_sound_effect( { .id = id, .variant = variant, .volume = volume, .angle = angle, .stacks = stacks } );
}

auto sfx::play_paced_sound( const paced_sound_options &options ) -> void
{
    engine_client::presentation::record_sound_effect( {
        .id = options.id, .variant = options.variant, .volume = options.volume,
        .angle = options.angle, .stacks = options.stacks, .wait_ms = options.wait_ms
    } );
}

auto sfx::play_ambient_variant_sound( const std::string &id, const std::string &variant,
                                      const int volume, const channel channel,
                                      const int fade_in_duration,
                                      double /*pitch*/, const int loops ) -> void
{
    engine_client::presentation::record_channel_sound( {
        .channel = channel, .id = id, .variant = variant, .volume = volume,
        .fade_in_ms = fade_in_duration, .loops = loops
    } );
}

auto sfx::fade_audio_group( const group group, const int duration ) -> void
{
    for( const auto channel : group_channels( group ) ) {
        engine_client::presentation::record_channel_stop( channel, duration );
    }
}

auto sfx::fade_audio_channel( const channel channel, const int duration ) -> void
{
    engine_client::presentation::record_channel_stop( channel, duration );
}

auto sfx::is_channel_playing( const channel channel ) -> bool
{
    return !test_mode && engine_client::presentation::channel_playing( channel );
}

auto sfx::stop_sound_effect_fade( const channel channel, const int duration ) -> void
{
    engine_client::presentation::record_channel_stop( channel, duration );
}

auto sfx::set_channel_volume( const channel channel, const int volume ) -> int
{
    engine_client::presentation::record_channel_change( { .channel = channel, .volume = volume } );
    return test_mode ? 0 : -1;
}

auto sfx::set_channel_3d_position( const channel channel, const units::angle angle,
                                   int /*distance*/ ) -> void
{
    engine_client::presentation::record_channel_change( { .channel = channel, .angle = angle } );
}

auto sfx::get_channel_volume( const channel /*channel*/ ) -> int
{
    return 0;
}

// ── Soundset loading ──────────────────────────────────────────────────────────

auto load_soundset() -> void
{
    const std::string default_path     = PATH_INFO::defaultsounddir();
    const std::string default_soundpack = "basic";
    std::string current_soundpack       = get_option<std::string>( "SOUNDPACKS" );
    std::string soundpack_path;

    if( current_soundpack.empty() ) {
        dbg( DL::Error ) << "Soundpack not set in options or empty.";
        soundpack_path    = default_path;
        current_soundpack = default_soundpack;
    } else {
        dbg( DL::Info ) << "Current soundpack is: " << current_soundpack;
        soundpack_path = SOUNDPACKS[current_soundpack];
    }

    if( soundpack_path.empty() ) {
        dbg( DL::Error ) << "Soundpack with name " << current_soundpack
                         << " can't be found or empty string";
        soundpack_path    = default_path;
        current_soundpack = default_soundpack;
    } else {
        dbg( DL::Info ) << '"' << current_soundpack << '"'
                        << " soundpack: found path: " << soundpack_path;
    }

    current_soundpack_path = soundpack_path;
    try {
        init::load_soundpack_files( soundpack_path );
    } catch( const std::exception &err ) {
        dbg( DL::Error ) << "failed to load sounds: " << err.what();
    }

    {
        unique_paths.clear();
        std::unordered_map<std::string, int> t_swap;
        unique_paths.swap( t_swap );
    }
}

auto sound_supported() -> bool { return true; }
auto soundpack_path() -> std::string { return current_soundpack_path; }

#else

auto sound_supported() -> bool { return false; }
auto init_sound() -> bool { return false; }
auto shutdown_sound() -> void {}
auto play_music( const std::string &/*playlist*/ ) -> void {}
auto stop_music() -> void {}
auto update_volumes() -> void {}
auto load_soundset() -> void {}
auto soundpack_path() -> std::string { return {}; }

#endif
