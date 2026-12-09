#include "../src/map/map.h"
#include "avatar.h"
#include "catch/catch.hpp"
#include "craft/uncraft.h"
#include "crafting.h"
#include "item.h"
#include "item_handling_util.h"
#include "requirements.h"
#include "state_helpers.h"
#include "type_id.h"

/// Checks which components disassembly gives for a crafted item.
/// Before the fix, a large boiled dino egg gave back its raw egg and water.
/// Stores 2 of one component in a TEST sheet metal or a TEST pipe. The uncraft recipe of the sheet
/// gives 24 small sheets. The pipe has no uncraft recipe and two reversible recipes: 4 small sheets
/// (its uncraft recipe) or 2 rocks. Expects a stored component back if it is in the uncraft recipe
/// or in another reversible recipe. Expects the uncraft recipe components for any other one.
/// Checks the prompt list and the items on the ground.
TEST_CASE(
    "gives_recipe_components_when_uncraft_recipe_lacks_stored_ones", "[crafting][disassembly]") {
    const auto [crafted, component, result,
                charges] = GENERATE(table<std::string, std::string, std::string, int>({
        {"test_sheet_metal", "test_sheet_metal_small", "test_sheet_metal_small", 2},
        {"test_sheet_metal", "test_rag", "test_sheet_metal_small", 24},
        {"test_pipe", "test_rock", "test_rock", 2},
        {"test_pipe", "test_rag", "test_sheet_metal_small", 4},
    }));
    CAPTURE(crafted, component);
    clear_all_state();
    auto& you = get_avatar();
    you.set_skill_level(skill_id("fabrication"), 10);
    auto& it = you.i_add(item::spawn(crafted));
    it.get_components().push_back(item::spawn(component, calendar::turn, 2));
    const auto expected = itype_id(result);

    CHECK(uncraft_yield(it) == std::vector{item_comp(expected, charges)});
    crafting::complete_disassemble(you, iuse_location(it, 1), you.bub_pos());

    const auto dropped = get_map().i_at(you.bub_pos());
    REQUIRE(dropped.size() == 1);
    CHECK((*dropped.begin())->typeId() == expected);
    CHECK((*dropped.begin())->charges == charges);
}
