#include "catch/catch.hpp"
#include "craft/requirement_choice.h"
#include "inventory.h"
#include "item.h"
#include "output.h"
#include "requirements.h"
#include "ui.h"

/// Checks the menu entry for one set of recipe components.
/// When a recipe can use more than one set of components, the crafter picks a set from a menu.
/// Before the fix, the entries had empty text and the menu showed blank choices.
/// Puts 1 TEST rag and 1 TEST rock in an inventory, builds the entry for a set of 1 rag and 1
/// rock, and expects the text "1 TEST rag of 1; TEST rock (1 of 1)".
TEST_CASE("names_components_in_requirement_choice_entry", "[crafting]") {
    auto inv = inventory();
    inv.add_item(*item::spawn_temporary("test_rag"), false, false);
    inv.add_item(*item::spawn_temporary("test_rock"), false, false);
    const auto req = requirement_data(
        {}, {}, {{item_comp(itype_id("test_rag"), 1)}, {item_comp(itype_id("test_rock"), 1)}});
    const auto filter = std::function<auto(const item&)->bool>(return_true<item>);

    const auto entry = requirement_choice_entry(req, {.inv = inv, .filter = filter});

    CHECK(remove_color_tags(entry.txt) == "1 TEST rag of 1; TEST rock (1 of 1)");
    CHECK_FALSE(entry.desc.empty());
}
