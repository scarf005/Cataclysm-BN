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
/// Stores 2 of one component in a TEST sheet metal. The uncraft recipe gives 24 small sheets.
/// A stored small sheet is in the recipe: expects 2 small sheets. A stored rag is not in the
/// recipe: expects 24 small sheets. Checks the prompt list and the items on the ground.
TEST_CASE(
    "gives_recipe_components_when_uncraft_recipe_lacks_stored_ones", "[crafting][disassembly]") {
    const auto [component, charges] = GENERATE(
        table<std::string, int>({{"test_sheet_metal_small", 2}, {"test_rag", 24}}));
    CAPTURE(component);
    clear_all_state();
    auto& you = get_avatar();
    you.set_skill_level(skill_id("fabrication"), 10);
    auto& sheet = you.i_add(item::spawn("test_sheet_metal"));
    sheet.get_components().push_back(item::spawn(component, calendar::turn, 2));
    const auto small = itype_id("test_sheet_metal_small");

    CHECK(uncraft_yield(sheet) == std::vector{item_comp(small, charges)});
    crafting::complete_disassemble(you, iuse_location(sheet, 1), you.bub_pos());

    const auto dropped = get_map().i_at(you.bub_pos());
    REQUIRE(dropped.size() == 1);
    CHECK((*dropped.begin())->typeId() == small);
    CHECK((*dropped.begin())->charges == charges);
}
