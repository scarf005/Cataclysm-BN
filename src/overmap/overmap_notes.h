#pragma once

#include "coordinates.h"
#include "type_id.h"

#include <nlohmann/json.hpp>
#include <span>

struct map_layer;

/// exp-server owns the notes of the open world. An overmap keeps a copy of them for display and
/// questions, and changes it only with what an answer says.
namespace overmap_notes {

/// The notes that one overmap keeps.
struct copy {
    const dimension_id& dimension;
    point_abs_om pos;
    /// All levels, the deepest first.
    std::span<map_layer> layers;
};

struct change_request {
    tripoint_om_omt at;
    /// `{"set": text}`, `{"danger": {"on": bool, "radius": integer}}` or `"delete"`.
    nlohmann::json change;
};

/// Take the notes of all levels from the server. Throws if it cannot read them.
auto read(const copy& notes) -> void;

/// Ask the server for a change. A refused one is shown to the player and leaves the copy as it was.
/// Any thread may call it.
auto change(const copy& notes, const change_request& wanted) -> void;

} // namespace overmap_notes
