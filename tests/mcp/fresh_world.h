#pragma once

#include "world.h"
#include "worldfactory.h"

#include <functional>

/// Drop all overmaps, as loading a game does.
auto forget_overmaps() -> void;

/// Close the active world as the main menu does, call `during`, and open the world again. Closing
/// drops the options that the data sets, such as the stamina of the player, and the game reads them
/// again only with the data. So this puts them back.
auto while_world_is_closed(const std::function<void()>& during) -> void;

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
