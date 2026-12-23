#pragma once

#include "calendar.h"
#include "coordinates.h"
#include "type_id.h"

#include <future>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <vector>

class mapgen_constructor;
class mission;

/// Maps that exp-server makes from the mapgen data. It names those that this engine still has to
/// make, and they come from the C++ generator.
namespace mapgen_server {

/// The folders of the mods in load order, for calculations that read their data.
auto content_of(const std::vector<mod_id>& mods) -> nlohmann::json;

/// Let exp-server read the data of the world while this engine loads its own.
/// The end of the load has to wait for the result with use().
auto start_check(const std::vector<mod_id>& mods) -> std::future<nlohmann::json>;
/// Let exp-server make the maps that the result allows, from now on. Null stops that. It names the
/// data that no map can use. Returns the result from before.
auto use(nlohmann::json findings) -> nlohmann::json;

/// Whether exp-server makes the maps with this mapgen ID.
auto makes(const std::string& mapgen_id) -> bool;

/// What the C++ generator still has to add.
struct rest {
    bool extras = false;
    bool spawns = false;
};

struct square_options {
    /// The monster density of the overmap terrain around it.
    float density = 0.0f;
    time_point when;
};

/// Fill the empty submaps of `m`. Without an answer the game stops, so that no hole in the map
/// reaches a save. Nothing changes if exp-server cannot make this one square.
auto make(mapgen_constructor& m, const square_options& options) -> std::optional<rest>;

/// Whether exp-server knows the update with this ID.
auto updates(const std::string& update_id) -> bool;

/// Whether exp-server can place the map extra with this ID.
auto places(const std::string& extra_id) -> bool;
/// Whether exp-server knows the nested chunk with this ID.
auto nests(const std::string& nested_id) -> bool;

struct change_options {
    /// One of `update`, `extra`, `nest` and `map` with its members.
    nlohmann::json task;
    /// The mission that wants the change.
    mission* goal = nullptr;
    time_point when;
};

/// Change a square that is there already. Returns false if a vehicle is in the way or the extra
/// does not fit there, and nothing if exp-server cannot do it.
auto change(mapgen_constructor& m, const change_options& options) -> std::optional<bool>;

} // namespace mapgen_server
