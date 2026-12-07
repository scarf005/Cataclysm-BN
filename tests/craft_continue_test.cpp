#include "avatar.h"
#include "calendar.h"
#include "catch/catch.hpp"
#include "craft_command.h"
#include "item.h"
#include "recipe.h"
#include "requirements.h"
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

/// Checks that a paused craft needs its cached tools to continue. A player could pause a craft,
/// lose a tool such as a fire, and continue the craft for a few more percent. The recipe of
/// `test_tool_craft_result` needs `test_craft_tool`. The test pauses a craft with a cached
/// selection of that tool, removes the tool and expects a refusal.
/// https://github.com/cataclysmbn/Cataclysm-BN/issues/5109
TEST_CASE(
    "refuses to continue a paused craft without its cached tools", "[crafting][craft_continue]") {
    clear_all_state();
    auto& you = get_avatar();
    auto components = std::vector<detached_ptr<item>>{};
    components.push_back(item::spawn("test_craft_part"));
    const auto& rec = recipe_id("test_tool_craft_result").obj();
    auto craft = item::spawn(&rec, 1, std::move(components), std::vector<item_comp>{});
    craft->set_cached_tool_selections({comp_selection<
        tool_comp>(usage_from::player, tool_comp(itype_id("test_craft_tool"), -1))});
    craft->set_tools_to_continue(true);

    auto& tool = you.i_add(item::spawn("test_craft_tool"));
    you.invalidate_crafting_inventory();
    REQUIRE(you.can_continue_craft(*craft));

    tool.detach();
    you.invalidate_crafting_inventory();
    CHECK_FALSE(you.can_continue_craft(*craft));
}

namespace {

/// Returns a paused craft of `batch` x `test_charged_craft_result` with a cached selection of
/// `test_charged_craft_tool` that uses `charges` charges for each item.
auto make_charged_craft(int batch, int charges) -> detached_ptr<item> {
    auto components = std::vector<detached_ptr<item>>{};
    components.push_back(item::spawn("test_craft_part", calendar::turn, batch));
    const auto& rec = recipe_id("test_charged_craft_result").obj();
    auto craft = item::spawn(&rec, batch, std::move(components), std::vector<item_comp>{});
    craft->set_cached_tool_selections({comp_selection<
        tool_comp>(usage_from::player, tool_comp(itype_id("test_charged_craft_tool"), charges))});
    craft->set_tools_to_continue(true);
    return craft;
}

/// Gives the avatar a `test_charged_craft_tool` with `charges` charges.
auto give_charged_tool(avatar& you, int charges) -> void {
    auto& tool = you.i_add(item::spawn("test_charged_craft_tool"));
    tool.ammo_set(tool.ammo_default(), charges);
    you.invalidate_crafting_inventory();
}

} // namespace

/// Checks that a paused craft needs the charges of its cached tools for the next 5% step.
/// The check rounded 10 charges for 5% down to 0, and did not multiply by the batch size.
/// A batch of 10 `test_charged_craft_result` uses 10 charges for each item, so 5 charges for
/// each 5% step. The test expects a refusal with 0 and 4 charges, and success with 5 charges.
/// https://github.com/cataclysmbn/Cataclysm-BN/issues/5109
TEST_CASE(
    "refuses to continue a paused craft without the charges for the next step",
    "[crafting][craft_continue]") {
    clear_all_state();
    auto& you = get_avatar();

    SECTION("one item with an empty tool") {
        auto craft = make_charged_craft(1, 10);
        give_charged_tool(you, 0);
        CHECK_FALSE(you.can_continue_craft(*craft));
    }
    SECTION("a batch of 10 with too few charges") {
        auto craft = make_charged_craft(10, 10);
        give_charged_tool(you, 4);
        CHECK_FALSE(you.can_continue_craft(*craft));
    }
    SECTION("a batch of 10 with enough charges") {
        auto craft = make_charged_craft(10, 10);
        give_charged_tool(you, 5);
        CHECK(you.can_continue_craft(*craft));
    }
}

/// Checks that a fully prepaid craft continues with an empty tool. A craft that used all of the
/// tool charges at the start does not use more charges. The test marks a craft with a cached
/// selection of 40 charges of `test_charged_craft_tool` as prepaid, gives that tool with 0
/// charges and expects success.
/// https://github.com/cataclysmbn/Cataclysm-BN/issues/5109
TEST_CASE("continues a fully prepaid craft with an empty tool", "[crafting][craft_continue]") {
    clear_all_state();
    auto& you = get_avatar();
    auto craft = make_charged_craft(1, 40);
    craft->set_var("craft_tools_fully_prepaid", 1);
    give_charged_tool(you, 0);
    CHECK(you.can_continue_craft(*craft));
}
