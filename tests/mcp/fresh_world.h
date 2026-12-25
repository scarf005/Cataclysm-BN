#pragma once

#include "world.h"
#include "worldfactory.h"

/// Drop all overmaps, as loading a game does.
auto forget_overmaps() -> void;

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
