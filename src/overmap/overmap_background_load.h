#pragma once

#include "coordinates.h"
#include "game_constants.h"
#include "type_id.h"

#include <array>
#include <future>
#include <memory>
#include <optional>
#include <string>
#include <vector>

class overmap;
struct regional_settings;

/// Shared game state that a new overmap reads. overmap::resolve_init reads it on the main
/// thread, so the overmap itself can be built on a worker thread.
struct overmap_init {
    point_abs_om loc;
    dimension_id dim_id;
    const regional_settings* settings = nullptr;
    /// Default terrain of each z-level, lowest first.
    std::array<oter_id, OVERMAP_LAYERS> default_terrain;
};

/// Raw JSON text of one overmap member that a background load does not parse.
struct overmap_deferred_member {
    std::string name;
    std::string json;
};

/// Overmap save data that a background load leaves for the main thread.
/// Some members (NPCs, monsters, fluid grids) change shared game state when they load, so a
/// worker keeps them as text and overmap::apply_deferred_sections parses them on the main thread.
struct overmap_deferred_sections {
    /// Deferred members in file order.
    std::vector<overmap_deferred_member> members;
    /// Save version header of the terrain file, if present.
    std::optional<int> terrain_version;
};

/// How overmap::unserialize reads a save file.
struct overmap_read_options {
    /// Name of the file in error messages.
    std::string file_path;
    /// If set, members with shared effects are kept here as text instead of parsed.
    overmap_deferred_sections* deferred = nullptr;
};

/// Result of a background load. @ref om is null when the save files could not be read.
struct overmap_background_result {
    std::unique_ptr<overmap> om;
    overmap_deferred_sections deferred;
};

/// One overmap that loads on a worker thread until the main thread commits it.
struct overmap_background_load {
    point_abs_om loc;
    std::future<overmap_background_result> result;
};
