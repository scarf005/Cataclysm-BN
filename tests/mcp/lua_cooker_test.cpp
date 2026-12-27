#include "avatar.h"
#include "calendar.h"
#include "catch/catch.hpp"
#include "flag.h"
#include "item.h"
#include "itype.h"
#include "map/map.h"
#include "mcp/lua_use_support.h"
#include "recipe.h"
#include "type_id.h"

#include <string>
#include <utility>

/// Start a real two-batch job through the menus. Both the move count and the number of
/// output charges must be readable as the integers used by existing saves.
TEST_CASE(
    "a portable cooker stores the selected batch and its ingredients", "[iuse][lua][cooker]") {
    using namespace lua_use_test;
    auto& you = start_state();
    auto& tool = give(you, "test_cooker");
    tool.ammo_set(tool.ammo_default(), 100);
    const auto rec = recipe_id("test_sandwich");
    you.learn_recipe(&rec.obj());
    you.i_add(item::spawn(itype_id("test_bread_light"), calendar::turn, 4));
    you.i_add(item::spawn(itype_id("test_spread"), calendar::turn, 2));
    const auto action = tool.type->use_methods.begin()->first;
    REQUIRE(
        use({.who = you,
             .it = tool,
             .name = action,
             .answers = {pick("Start crafting"), pick("TEST sandwich"), pick("2 batches")}})
        == 25);
    CHECK(tool.is_active());
    CHECK(tool.get_var("RECIPE") == rec.str());
    CHECK(tool.get_var("RESULT") == rec->result().str());
    CHECK(tool.get_var("BATCHCOUNT", 0) == rec->makes_amount() * 2);
    CHECK(tool.get_var("COOKTIME", 0) == rec->batch_time(2, 1, 0) * 3 / 4);
    CHECK(tool.get_components().size() == 2);
    CHECK(use({.who = you, .it = tool, .name = action, .answers = {pick("Stop crafting"), no()}})
          == 0);
    CHECK(tool.is_active());
    CHECK(use({.who = you, .it = tool, .name = action, .answers = {pick("Stop crafting"), yes()}})
          == 0);
    CHECK_FALSE(tool.is_active());
    CHECK(tool.get_components().empty());
    CHECK(get_map().i_at(you.bub_pos()).size() == 2);
}

/// Resume a cooker with the four original saved variables. Power loss returns the raw food,
/// while a completed meal inherits poison and keeps its recipe until taken out.
TEST_CASE("a saved portable cooker job finishes or returns its components", "[iuse][lua][cooker]") {
    using namespace lua_use_test;
    auto& you = start_state();
    auto& tool = give(you, "test_cooker");
    tool.set_var("RECIPE", "test_sandwich");
    tool.set_var("RESULT", "test_sandwich");
    tool.set_var("BATCHCOUNT", 4);
    tool.set_var("COOKTIME", 200);
    auto bread = item::spawn(itype_id("test_bread_light"), calendar::turn, 4);
    bread->set_flag(flag_HIDDEN_POISON);
    bread->poison = 17;
    tool.add_component(std::move(bread));
    tool.activate();
    const auto tick = [&] { tool.type->tick(you, tool, you.bub_pos()); };
    SECTION("power loss") {
        tick();
        REQUIRE(get_map().i_at(you.bub_pos()).size() == 1);
        CHECK(get_map().i_at(you.bub_pos()).only_item().typeId() == itype_id("test_bread_light"));
    }
    SECTION("finish and take") {
        tool.ammo_set(tool.ammo_default(), 100);
        tick();
        CHECK(tool.get_var("COOKTIME") == "100");
        tick();
        CHECK(tool.get_var("RECIPE") == "test_sandwich");
        const auto* dish = tool.contents.get_item_with([](const item& it) {
            return it.typeId() == itype_id("test_sandwich");
        });
        REQUIRE(dish);
        CHECK(dish->charges == 4);
        CHECK(dish->poison == 17);
        CHECK(dish->get_components().size() == 1);
        CHECK(
            use({.who = you,
                 .it = tool,
                 .name = tool.type->use_methods.begin()->first,
                 .answers = {pick("Remove Product")}})
            == 0);
        CHECK(you.has_item_with_id(itype_id("test_sandwich")));
    }
    CHECK_FALSE(tool.is_active());
    CHECK(tool.get_components().empty());
    for (const auto* key : {"RESULT", "COOKTIME", "BATCHCOUNT", "RECIPE"}) {
        CHECK_FALSE(tool.has_var(key));
    }
}
