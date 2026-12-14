#pragma once

#include <string>

#include "units_angle.h"

/// True when the game was built with sound support (SOUND=ON). Without it, the functions below do nothing.
auto sound_supported() -> bool;
/**
 * Attempt to initialize an audio device.  Returns false if initialization fails.
 */
bool init_sound();
void shutdown_sound();
void play_music( const std::string &playlist );
void stop_music();
void update_volumes();
void load_soundset();

/// The folder of the loaded sound pack, or empty when no sound pack is loaded.
auto soundpack_path() -> std::string;

namespace sfx
{
struct paced_sound_options {
    const std::string &id;
    const std::string &variant;
    int volume = 0;
    units::angle angle = units::from_degrees( 0 );
    bool stacks = false;
    /// How long after the last paced sound this one may play.
    int wait_ms = 0;
};
/// A footstep, obstacle or gunshot sound: published every time, whatever its wait.
auto play_paced_sound( const paced_sound_options &options ) -> void;
} // namespace sfx
