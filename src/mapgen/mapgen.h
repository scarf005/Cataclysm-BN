#pragma once

#include "coordinates.h"
#include "type_id.h"

#include <memory>
#include <set>
#include <string>

class JsonObject;
class mapgen_function_lua;
class mapgendata;
class mission;

using mapgen_id = std::string;

/// Read a `mapgen` entry. Only the generators in Lua run here. exp-server reads all others and
/// makes their squares, see mapgen_server.h.
auto load_mapgen(const JsonObject& jo) -> void;
/// Read an entry that belongs to an overmap terrain.
auto load_mapgen_of_terrain(const JsonObject& jo, const std::string& terrain) -> void;
auto reset_mapgens() -> void;
auto check_mapgen_definitions() -> void;

namespace mapgen {

/// Choose how to make a square by the weights of all its generators. Null leaves it to exp-server.
auto pick_lua_generator(const std::string& terrain) -> std::shared_ptr<mapgen_function_lua>;

/// Add another map to the square that a generator in Lua makes.
auto generate_in(mapgendata& dat, const std::string& name) -> void;
/// Add a nested map to the square, with its corner at `corner`.
auto nest_in(mapgendata& dat, const std::string& name, const point_rel_ms& corner) -> void;

auto has_update_id(const mapgen_id& id) -> bool;
auto all_nested_ids() -> const std::set<std::string>&;

struct update_options {
    /// The ID of the update, or of the place in a mission that defines one, such as
    /// `MISSION_X/start/0`.
    mapgen_id id;
    tripoint_abs_omt pos;
    /// The mission that wants the change.
    mission* goal = nullptr;
    /// Whether to change nothing if a vehicle is in the way.
    bool verify = false;
};

/// Change a square of the active dimension. Returns whether that was possible.
auto run_update(const update_options& options) -> bool;

} // namespace mapgen
