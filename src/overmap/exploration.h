#pragma once

#include "coordinates.h"

#include <expected>
#include <optional>
#include <string>

struct overmap_with_local_coords;

/// The marks that a person sets on overmap squares. exp-server owns them, as it owns the notes.
namespace overmap_notes {

/// Only the overmap screen asks for a toggle. An RPC retry names a value instead.
auto toggle_explored(const overmap_with_local_coords& square) -> void;
/// The same for the mark that makes a square as cheap to travel as a road.
auto toggle_path(const overmap_with_local_coords& square) -> void;

struct mark_request {
    std::string dimension;
    tripoint_abs_omt at;
    /// Nothing to only read the mark.
    std::optional<bool> value = std::nullopt;
};

struct mark_result {
    bool marked;
    bool changed = false;
};

/// Read or set a mark on an existing overmap without opening a screen.
auto explore(const mark_request& request) -> std::expected<mark_result, std::string>;
auto mark_path(const mark_request& request) -> std::expected<mark_result, std::string>;

} // namespace overmap_notes
