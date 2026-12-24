#include "avatar.h"
#include "calendar.h"
#include "catch/catch.hpp"
#include "data_vars.h"
#include "item.h"
#include "map/map.h"
#include "mcp/lua_use_support.h"
#include "type_id.h"

#include <string>

using lua_use_test::act;
using lua_use_test::check_use;
using lua_use_test::give;
using lua_use_test::load_use;
using lua_use_test::said;
using lua_use_test::start_state;
using lua_use_test::use;

namespace {

const auto furn_deployed = furn_str_id("f_test_deployed");

} // namespace

/// The furniture stands on the chosen tile with the variables of the item, and one charge is used.
/// Cancelling puts nothing up.
TEST_CASE("an item unfolds into furniture", "[iuse][lua][lua_furniture]") {
    const auto id = GENERATE(as<std::string>{}, "test_deployable", "test_deployable_copied");
    CAPTURE(id);
    auto& you = start_state();
    auto& here = get_map();
    auto& folded = give(you, id);
    folded.set_var("test_owner", "me");
    const auto east = you.bub_pos() + tripoint(1, 0, 0);
    you.set_moves(100);

    CHECK(use({.who = you, .it = folded, .name = "deploy_furn"}) == 0);
    CHECK_FALSE(here.has_furn(east));

    CHECK(use({.who = you, .it = folded, .name = "deploy_furn", .answers = {act("RIGHT")}}) == 1);
    CHECK(here.furn(east).id() == furn_deployed);
    CHECK(here.furn_vars(east)->get("test_owner", "") == "me");
    // The use has always given 2 moves.
    CHECK(you.get_moves() == 102);
}

/// Each tile that is refused, with its message.
TEST_CASE("furniture needs a free tile", "[iuse][lua][lua_furniture]") {
    auto& you = start_state();
    auto& here = get_map();
    auto& folded = give(you, "test_deployable");
    const auto east = you.bub_pos() + tripoint(1, 0, 0);
    const auto deploy = [&](const std::string& where) {
        return use({.who = you, .it = folded, .name = "deploy_furn", .answers = {act(where)}});
    };

    SECTION("the tile of the user") {
        CHECK(deploy("pause") == 0);
        CHECK(said("You attempt to become one with the furniture."));
    }
    SECTION("a wall") {
        here.ter_set(east, ter_str_id("t_wall").id());
        CHECK(deploy("RIGHT") == 0);
        CHECK(said("You can't deploy a"));
    }
    SECTION("other furniture") {
        here.furn_set(east, furn_deployed);
        CHECK(deploy("RIGHT") == 0);
        CHECK(said("There is already furniture"));
    }
    SECTION("items in the way") {
        here.add_item_or_charges(east, item::spawn(itype_id("test_rock"), calendar::turn));
        CHECK(deploy("RIGHT") == 0);
        CHECK(said("items in the way"));
    }
    CHECK(here.furn(you.bub_pos()).id() != furn_deployed);
}

/// The description names the furniture and what it is good for.
TEST_CASE("the description says what the furniture is for", "[iuse][lua][lua_furniture]") {
    start_state();
    const auto folded = item::spawn(itype_id("test_deployable"), calendar::turn);
    const auto text = folded->info_string();
    CHECK_THAT(text, Catch::Contains("test table"));
    CHECK_THAT(text, Catch::Contains("a flat surface to"));
    CHECK_THAT(text, Catch::Contains(" or a place to"));
}

/// Mistakes in JSON are reported.
TEST_CASE("the options of deployed furniture are checked", "[iuse][lua][lua_furniture]") {
    start_state();
    CHECK_THROWS_WITH(load_use("test_deployable", "deploy_furn", R"({"type": "deploy_furn"})"),
                      Catch::Contains("furn_type"));
    CHECK_THAT(check_use("test_deployable", "deploy_furn",
                         R"({"type": "deploy_furn", "furn_type": "f_no_such"})"),
               Catch::Contains("no furniture `f_no_such`"));
}
