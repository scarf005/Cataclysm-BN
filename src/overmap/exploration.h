#pragma once

#include "coordinates.h"

#include <expected>
#include <optional>
#include <string>

struct overmap_with_local_coords;

namespace overmap_notes {

/// Only the overmap screen asks for a toggle. An RPC retry names a value instead.
auto toggle_explored(const overmap_with_local_coords& square) -> void;

struct exploration_request {
    std::string dimension;
    tripoint_abs_omt at;
    std::optional<bool> value;
};

struct exploration_result {
    bool explored;
    bool changed = false;
};

/// Read or set a mark on an existing overmap without opening a screen.
auto explore(const exploration_request& request) -> std::expected<exploration_result, std::string>;

} // namespace overmap_notes
