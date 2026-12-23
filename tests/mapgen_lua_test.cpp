#include "cata_utility.h"
#include "catalua/catalua_impl.h"
#include "catalua_sol.h"
#include "catch/catch.hpp"
#include "init.h"
#include "json.h"
#include "map/map.h"
#include "mapgen/mapgen.h"
#include "mapgen/mapgen_server.h"
#include "rng.h"
#include "state_helpers.h"

#include <sstream>
#include <string>

namespace {

auto load(const std::string& text) -> void {
    auto stream = std::istringstream(text);
    auto jsin = JsonIn(stream);
    load_mapgen(jsin.get_object());
}

} // namespace

/// Loads a generator in Lua with weight 300 for a terrain whose other maps have 100 together, as
/// exp-server says. The game must run Lua for three squares in four and leave the others to
/// exp-server. A generator that is disabled never runs.
TEST_CASE("lua_and_json_generators_share_a_terrain_by_weight", "[mapgen][lua]") {
    clear_all_state();
    const auto restore_mapgen = restore_on_out_of_scope(disable_mapgen);
    disable_mapgen = false;
    const auto restore_rng = restore_on_out_of_scope(rng_get_engine());
    auto& lua = DynamicDataLoader::get_instance().lua->lua;
    lua["game"]["mapgen_functions"]["test_shared"] = [](sol::object /*dat*/) {};
    load(R"({"type": "mapgen", "om_terrain": ["test_shared", "test_other"], "method": "lua",
             "luamethod": "test_shared", "weight": 300})");
    load(R"({"type": "mapgen", "om_terrain": [["test_off"]], "method": "lua",
             "luamethod": "test_shared", "disabled": true})");
    const auto none = nlohmann::json::object();
    mapgen_server::use(
        {{"beside_lua", {{"test_shared", 100}}},
         {"special_params", none},
         {"skipped", nlohmann::json::array()},
         {"without_map", nlohmann::json::array()}});

    rng_set_engine_seed(1);
    auto in_lua = 0;
    for (auto i = 0; i < 4000; ++i) {
        if (mapgen::pick_lua_generator("test_shared") != nullptr) { ++in_lua; }
    }
    // Six standard deviations of 27.
    CHECK(in_lua > 2836);
    CHECK(in_lua < 3164);
    CHECK(mapgen::pick_lua_generator("test_other") != nullptr);
    CHECK(mapgen::pick_lua_generator("test_off") == nullptr);
    CHECK(mapgen::pick_lua_generator("test_unknown") == nullptr);
}
