#pragma once

#include "coordinates.h"
#include "world.h"
#include "worldfactory.h"

#include <functional>
#include <string>

/// Drop all overmaps, as loading a game does.
auto forget_overmaps() -> void;

/// Play another character of the active world. The one of now is released as in a death, so what it
/// has not saved is gone, and no overmap of it stays in memory.
auto switch_character(const std::string& save_id) -> void;

/// Let the avatar discover the land under it, and return the place. In every real game the start
/// does so. Call it after the avatar gets a save id and before its first save, because a save has
/// only what this character has seen, and a load warns if that is missing.
auto see_own_land() -> tripoint_abs_omt;

/// Close the active world as the main menu does, call `during`, and open the world again. Closing
/// drops the options that the data sets, such as the stamina of the player, and the game reads them
/// again only with the data. So this puts them back.
auto while_world_is_closed(const std::function<void()>& during) -> void;

/// Saves an empty overmap at each place where the search for a start looks, except at the start
/// itself. The search reads them, and does not have to generate 48 overmaps.
auto save_empty_overmaps_around_start() -> void;

/// A world of its own in one save format, active until the end of the object.
struct format_world {
    explicit format_world(save_format format);
    format_world(const format_world&) = delete;
    auto operator=(const format_world&) -> format_world& = delete;
    ~format_world();
    /// The overmaps, missions and unsaved notes of one world mean nothing in another.
    static auto open(WORLDINFO& next) -> void;

    WORLDINFO* before;
    WORLDINFO info;
};
