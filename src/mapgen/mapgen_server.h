#pragma once

#include "calendar.h"
#include "coordinates.h"
#include "type_id.h"
#include "utils/cata_variant.h"

#include <future>
#include <map>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <vector>

class mapgen_constructor;
class mission;

/// Maps that exp-server makes from the mapgen data. The game makes only those of Lua, see mapgen.h.
namespace mapgen_server {

/// The folders of the mods in load order, for calculations that read their data.
auto content_of(const std::vector<mod_id>& mods) -> nlohmann::json;

/// Let exp-server read the data of the world while this engine loads its own.
/// The end of the load has to wait for the result with use().
auto start_check(const std::vector<mod_id>& mods) -> std::future<nlohmann::json>;
/// The findings of `check`, once it has them. A long wait shows the client that the game loads.
auto await_check(std::future<nlohmann::json> check) -> nlohmann::json;
/// Report what the result says about the data, and forget what was reported before.
auto use(const nlohmann::json& findings) -> void;

/// Drop the answers that came for squares nobody made yet. Another game must not use them.
auto forget_answers() -> void;

/// The sum of the weights of the maps that a terrain has beside those in Lua.
auto weight_beside_lua(const std::string& terrain) -> int;

struct special_param {
    cata_variant_type type = cata_variant_type::void_;
    std::vector<std::string> values;
};

/// The parameters that all squares of a special share, by name, with the values they can have.
auto params_of(const overmap_special_id& special) -> std::map<std::string, special_param>;

struct square_options {
    /// The monster density of the overmap terrain around it.
    float density = 0.0f;
    time_point when;
};

/// The number that decides how a square looks.
auto draw() -> int;

struct planned_square {
    tripoint_abs_omt pos;
    float density = 0.0f;
    int draw = 0;
};

struct plan_options {
    dimension_id dim;
    std::vector<planned_square> squares;
    time_point when;
};

/// Ask for squares that make() will want next. The workers of exp-server share them, so all take
/// little longer than the slowest. Answers of an earlier plan are forgotten. make() asks again for
/// a square whose surroundings have changed since then.
auto ask_ahead(const plan_options& options) -> void;

/// Fill the new submaps of `m` with a map, its extras and its monsters. Those that were there
/// before stay as they are. Without an answer the game stops, so that no hole in the map reaches a
/// save. Returns false if exp-server cannot make this one square, and then nothing has changed.
auto make(mapgen_constructor& m, const square_options& options) -> bool;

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
