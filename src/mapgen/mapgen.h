#pragma once

#include "coordinates.h"
#include "type_id.h"

#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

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

/// The terrain of a square that has nothing else, such as the air. No generator makes it.
auto uniform_terrain(const oter_id& terrain) -> std::optional<ter_id>;

/// Let exp-server make those of these squares that are not in Lua, all at once. The squares stay
/// missing: mapbuffer::generate_omt() takes the answers.
auto plan(const dimension_id& dim, const std::vector<tripoint_abs_omt>& places) -> void;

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
