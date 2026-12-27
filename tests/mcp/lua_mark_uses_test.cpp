#include "avatar.h"
#include "calendar.h"
#include "cata_utility.h"
#include "catch/catch.hpp"
#include "game/bodypart.h"
#include "item.h"
#include "itype.h"
#include "iuse.h"
#include "map/map.h"
#include "mcp/lua_use_support.h"
#include "type_id.h"

#include <string>
#include <vector>

using lua_use_test::act;
using lua_use_test::answer;
using lua_use_test::give;
using lua_use_test::listed_item;
using lua_use_test::load_use;
using lua_use_test::no;
using lua_use_test::pick;
using lua_use_test::said;
using lua_use_test::start_state;
using lua_use_test::take;
using lua_use_test::type_in;
using lua_use_test::use;
using lua_use_test::yes;

namespace {

const auto effect_bite = efftype_id("bite");
const auto effect_bleed = efftype_id("bleed");

/// Chooses the torso in the menu of wounds.
auto pick_torso() -> answer { return pick(bodypart_str_id("torso")->name_as_heading.translated()); }

/// Why the item cannot burn a wound shut. Empty if it can.
auto burn_denial(const Character& who, const item& it) -> std::string {
    const auto allowed = it.type->get_use("cauterize")->can_call(who, it, false, who.bub_pos());
    return allowed.success() ? "" : allowed.str();
}

} // namespace

/// Of two equal planks, only the chosen one gets the text. The charges and the gerund come from
/// JSON, also through copy-from. Cancelling the menu or the text changes nothing.
TEST_CASE("a pen writes on the chosen item", "[iuse][lua][lua_mark]") {
    const auto id = GENERATE(as<std::string>{}, "test_mark_pen", "test_mark_pen_copied");
    CAPTURE(id);
    auto& you = start_state();
    auto& pen = give(you, id);
    you.set_primary_weapon(item::spawn(itype_id("test_mark_plank"), calendar::turn));
    auto& held = you.primary_weapon();
    auto& spare = give(you, "test_mark_plank");
    const auto write = [&](const std::vector<answer>& answers) {
        return use({.who = you, .it = pen, .name = "inscribe", .answers = answers});
    };
    const auto marked = [&](const std::string& variable) {
        return held.has_var(variable) + spare.has_var(variable);
    };

    const auto plank = listed_item{.id = "test_mark_plank", .category = "WEAPON_HELD"};
    CHECK(write({}) == 0);
    CHECK(said("Never mind."));
    CHECK(write(take(plank)) == 0);
    CHECK(write(take(plank, {pick("It's a label")})) == 0);
    CHECK(marked("item_label") == 0);

    CHECK(write(take(plank, {pick("It's a label"), type_in("my plank")})) == 3);
    CHECK(marked("item_label") == 1);
    CHECK(held.get_var("item_label") == "my plank");
    CHECK(held.get_var("item_label_tool") == id);
}

/// A note shows up in the description of the item with the gerund of the tool.
TEST_CASE("the description shows a note", "[iuse][lua][lua_mark]") {
    start_state();
    auto plank = item::spawn(itype_id("test_mark_plank"), calendar::turn);
    plank->set_var("item_note", "hello");
    CHECK_THAT(plank->info_string(), Catch::Contains("Note: hello"));
    plank->set_var("item_note_tool", "test_mark_pen");
    CHECK_THAT(plank->info_string(), Catch::Contains("Written on the *test plank* is:"));
    // The tool of an old save may no longer write.
    plank->set_var("item_note_tool", "test_mark_plate");
    CHECK_THAT(plank->info_string(), Catch::Contains("Note: hello"));
}

/// The list of materials comes from JSON and replaces the default, which has steel.
TEST_CASE("a pen refuses other materials", "[iuse][lua][lua_mark]") {
    auto& you = start_state();
    you.set_primary_weapon(item::spawn(itype_id("test_mark_plate"), calendar::turn));
    auto& pen = give(you, "test_mark_pen");
    CHECK(
        use({.who = you, .it = pen, .name = "inscribe", .answers = take({.id = "test_mark_plate"})})
        == 0);
    CHECK(said("You can't write "));
    CHECK_FALSE(you.primary_weapon().has_var("item_label"));
}

/// Chalk that writes only on the ground asks for the tile at once.
TEST_CASE("chalk writes on the ground", "[iuse][lua][lua_mark]") {
    auto& you = start_state();
    auto& chalk = give(you, "test_mark_chalk");
    const auto east = you.bub_pos() + tripoint(1, 0, 0);
    const auto cleanup = on_out_of_scope([east] { get_map().delete_graffiti(east); });
    CHECK(use({.who = you, .it = chalk, .name = "inscribe"}) == 0);
    CHECK(use({.who = you, .it = chalk, .name = "inscribe", .answers = {act("RIGHT")}}) == 0);
    CHECK_FALSE(get_map().has_graffiti_at(east));
    CHECK(
        use({.who = you, .it = chalk, .name = "inscribe", .answers = {act("RIGHT"), type_in("hi")}})
        == 1);
    CHECK(get_map().graffiti_at(east) == "hi");
}

/// JSON that turns off both targets is refused.
TEST_CASE("a pen needs something to write on", "[iuse][lua][lua_mark]") {
    start_state();
    const auto json = std::string(
        R"({"type": "inscribe", "on_items": false, "on_terrain": false})");
    CHECK_THROWS_WITH(
        load_use("test_mark_pen", "inscribe", json),
        Catch::Contains(R"(at least one of "on_items" or "on_terrain" should be true)"));
}

/// Burning stops one wound, hurts and takes the rest of the turn. Cancelling does none of it.
TEST_CASE("a hot iron burns one wound shut", "[iuse][lua][lua_mark]") {
    auto& you = start_state();
    auto& iron = give(you, "test_burn_iron");
    const auto torso = bodypart_str_id("torso");
    const auto head = bodypart_str_id("head");
    you.add_effect(effect_bleed, 10_minutes, torso);
    you.add_effect(effect_bleed, 10_minutes, head);
    // A new wound bleeds at once by a chance of 1 in 36, which hurts before anything is burnt.
    you.set_pain(0);
    you.set_moves(100);
    CHECK(burn_denial(you, iron).empty());
    CHECK(use({.who = you, .it = iron, .name = "cauterize"}) == 0);
    CHECK(you.has_effect(effect_bleed, torso));
    CHECK(you.has_effect(effect_bleed, head));
    CHECK(you.get_pain() == 0);
    CHECK(you.get_moves() == 100);

    CHECK(use({.who = you, .it = iron, .name = "cauterize", .answers = {pick_torso()}}) == 7);
    CHECK_FALSE(you.has_effect(effect_bleed, torso));
    CHECK(you.has_effect(effect_bleed, head));
    // The burn hurts, and so do the two points of damage that it does.
    CHECK(you.get_pain() == 15 + 1);
    CHECK(you.get_moves() == 0);
    CHECK(said("It hurts like hell!"));
}

/// Each reason against burning a wound. A hotplate gets the use without a flame.
TEST_CASE("burning a wound has conditions", "[iuse][lua][lua_mark]") {
    auto& you = start_state();
    auto& iron = give(you, "test_burn_iron");
    auto& torch = give(you, "test_burn_torch");
    auto& hotplate = give(you, "test_burn_hotplate");
    CHECK_THAT(burn_denial(you, iron), Catch::StartsWith("You are not bleeding or bitten"));
    you.add_effect(effect_bite, 10_minutes, bodypart_str_id("torso"));
    CHECK(burn_denial(you, iron).empty());
    CHECK(burn_denial(you, hotplate).empty());
    CHECK_THAT(burn_denial(you, torch), Catch::StartsWith("You need a source of flame"));
    iron.charges = 0;
    CHECK_THAT(burn_denial(you, iron), Catch::StartsWith("You need at least 1 charges"));
}

/// Without a wound, someone who enjoys pain is asked first.
TEST_CASE("burning for fun asks first", "[iuse][lua][lua_mark]") {
    auto& you = start_state();
    you.set_mutation(trait_id("MASOCHIST"));
    auto& iron = give(you, "test_burn_iron");
    CHECK(burn_denial(you, iron).empty());
    CHECK(use({.who = you, .it = iron, .name = "cauterize", .answers = {no()}}) == 0);
    CHECK(you.get_pain() == 0);
    CHECK(
        use({.who = you, .it = iron, .name = "cauterize", .answers = {yes(), pick_torso()}}) == 7);
    CHECK(you.get_pain() > 0);
}
