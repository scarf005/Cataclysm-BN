#include "avatar.h"
#include "calendar.h"
#include "catch/catch.hpp"
#include "item.h"
#include "recipe.h"
#include "state_helpers.h"
#include "type_id.h"

#include <vector>

namespace {

/// Returns a paused craft of `test_quality_craft_result` that holds all of its components.
auto make_paused_craft() -> detached_ptr<item> {
    auto components = std::vector<detached_ptr<item>>{};
    components.push_back(item::spawn("test_craft_part"));
    const auto& rec = recipe_id("test_quality_craft_result").obj();
    auto craft = item::spawn(&rec, 1, std::move(components), std::vector<item_comp>{});
    craft->set_tools_to_continue(true);
    return craft;
}

} // namespace

/// Checks that a paused craft needs its tool qualities to continue. A player could start a craft,
/// pause it, drop the tools and continue the craft without them. The recipe of
/// `test_quality_craft_result` needs CUT 1. The test continues a paused craft with no tools and
/// expects a refusal, then with `test_cutting_tool` and expects success.
/// https://github.com/cataclysmbn/Cataclysm-BN/issues/10704
TEST_CASE(
    "refuses to continue a paused craft without its tool qualities", "[crafting][craft_continue]") {
    clear_all_state();
    auto& you = get_avatar();
    auto craft = make_paused_craft();

    CHECK_FALSE(you.can_continue_craft(*craft));

    you.i_add(item::spawn("test_cutting_tool"));
    you.invalidate_crafting_inventory();
    CHECK(you.can_continue_craft(*craft));
}
