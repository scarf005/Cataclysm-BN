#include "avatar.h"
#include "catch/catch.hpp"
#include "data_vars.h"
#include "iexamine.h"
#include "item.h"
#include "map/map.h"
#include "map/mapdata.h"
#include "map_iterator.h"
#include "mcp/client_screen_support.h"
#include "mcp/lua_use_support.h"
#include "type_id.h"

#include <string>

/// Deploy an item with an owner, then accept or refuse teardown through the tile's examine action.
/// The tarp starts as a workbench and the smoking rack calls teardown from its own menu.
TEST_CASE(
    "taking down deployed furniture keeps the item's variables",
    "[mcp][lua_examine][deployed_furniture]") {
    const auto id =
        GENERATE(as<std::string>{}, "test_folded_box", "test_folded_tarp",
                 f_metal_smoking_rack->deployed_item.str());
    const auto accept = GENERATE(false, true);
    CAPTURE(id, accept);
    auto& you = lua_use_test::start_state();
    auto& here = get_map();
    const auto pos = you.bub_pos() + point_east;
    auto& folded = lua_use_test::give(you, id);
    folded.set_var("test_owner", "me");
    REQUIRE(
        lua_use_test::use(
            {.who = you,
             .it = folded,
             .name = "deploy_furn",
             .answers = {lua_use_test::act("RIGHT")}})
        == 1);

    const auto deployed = here.furn(pos);
    const auto& furn = deployed.obj();
    const auto rack = id == f_metal_smoking_rack->deployed_item.str();
    REQUIRE(furn.deployed_item == itype_id(id));
    REQUIRE(furn.examine == &iexamine::lua_examine);
    REQUIRE(furn.examine_action_id == (rack ? "smoker_options" : "deployed_furniture"));
    const auto name = furn.name();
    const auto screen = client_screen_test::screen_guard{};
    auto choose_disassembly = rack;
    auto asked = false;
    client_screen_test::open_screen(
        [&] { here.examine(you, pos); },
        [&](const auto& shown) {
            if (choose_disassembly) {
                choose_disassembly = false;
                return lua_use_test::pick("Disassemble the smoking rack")(shown);
            }
            REQUIRE_FALSE(asked);
            asked = true;
            CHECK(shown.message.contains("Take down the " + name + "?"));
            return (accept ? lua_use_test::yes() : lua_use_test::no())(shown);
        });
    CHECK(asked);
    CHECK(lua_use_test::said("You take down the " + name + ".") == accept);
    if (accept) {
        CHECK(here.furn(pos) == f_null);
    } else {
        REQUIRE(here.furn(pos) == deployed);
        CHECK(here.furn_vars(pos)->get("test_owner", "") == "me");
    }

    // The rack forbids items on its tile until removal, so its item can land nearby.
    auto dropped = 0;
    for (const auto& tile : here.points_in_radius(pos, 2)) {
        for (const auto* it : here.i_at(tile)) {
            if (it->typeId() != itype_id(id)) { continue; }
            ++dropped;
            if (!rack) { CHECK(tile == pos); }
            CHECK(it->get_var("test_owner") == "me");
        }
    }
    CHECK(dropped == (accept ? 1 : 0));
}
