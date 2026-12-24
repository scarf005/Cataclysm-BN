#include "avatar.h"
#include "calendar.h"
#include "catalua/catalua_impl.h"
#include "catalua_sol.h"
#include "catch/catch.hpp"
#include "debug.h"
#include "game.h"
#include "init.h"
#include "item.h"
#include "itype.h"
#include "iuse.h"
#include "mcp/lua_use_support.h"
#include "npc.h"
#include "player_helpers.h"
#include "type_id.h"

#include <algorithm>
#include <memory>
#include <string>

using lua_use_test::give;
using lua_use_test::pick;
using lua_use_test::said;
using lua_use_test::see_denied;
using lua_use_test::start_state;
using lua_use_test::take;
using lua_use_test::use;

namespace {

auto count_mods(item& gun, const std::string& id) -> int {
    return static_cast<int>(std::ranges::count_if(gun.gunmods(), [&](const item* mod) {
        return mod->typeId() == itype_id(id);
    }));
}

auto add_mod(item& gun, const std::string& id) -> void {
    gun.put_in(item::spawn(itype_id(id), calendar::turn));
}

/// Why `method` refuses the gun. Empty if it does not.
auto denial(item& gun, const std::string& method) -> std::string {
    auto& lua = DynamicDataLoader::get_instance().lua->lua;
    lua["test_gun"] = &gun;
    return lua.script("return test_gun:" + method + "()").get<std::string>();
}

/// Why the mods of the gun cannot be taken off. Empty if they can.
auto detach_denial(const Character& who, const item& gun) -> std::string {
    const auto allowed =
        gun.type->get_use("detach_gunmods")->can_call(who, gun, false, who.bub_pos());
    return allowed.success() ? "" : allowed.str();
}

} // namespace

/// A tool that saws gets both uses from its qualities. Of two equal guns, only the chosen one
/// changes, and cancelling changes neither.
TEST_CASE("a saw shortens the chosen gun", "[iuse][lua][lua_gun]") {
    const auto saw_id = GENERATE(as<std::string>{}, "test_gun_saw", "test_costly_gun_saw");
    const auto barrel = GENERATE(true, false);
    CAPTURE(saw_id, barrel);
    const auto name = std::string(barrel ? "saw_barrel" : "saw_stock");
    const auto part = std::string(barrel ? "barrel_small" : "stock_small");
    auto& you = start_state();
    auto& saw = give(you, saw_id);
    auto& first = give(you, "test_saw_gun");
    auto& second = give(you, "test_saw_gun");
    const auto sawn = [&] { return count_mods(first, part) + count_mods(second, part); };

    CHECK(use({.who = you, .it = saw, .name = name}) == 0);
    CHECK(said("Never mind."));
    CHECK(sawn() == 0);

    CHECK(use({.who = you, .it = saw, .name = name, .answers = take({.id = "test_saw_gun"})}) == 0);
    CHECK(said(barrel ? "You saw down the barrel" : "You saw down the stock"));
    CHECK(sawn() == 1);
}

/// Each reason why a gun cannot be sawn, in the order in which they are checked.
TEST_CASE("some guns cannot be sawn", "[iuse][lua][lua_gun]") {
    auto& you = start_state();
    auto& gun = give(you, "test_saw_gun");
    CHECK(denial(gun, "barrel_denial").empty());
    CHECK(denial(gun, "stock_denial").empty());

    auto& steel = give(you, "test_saw_gun_steel");
    CHECK(denial(steel, "barrel_denial") == "The barrel is too short.");
    CHECK(denial(steel, "stock_denial") == "Can't cut off non-wooden stocks.");
    CHECK(denial(give(you, "test_saw_gun_pistol"), "stock_denial") == "This doesn't have a stock.");

    add_mod(gun, "barrel_small");
    CHECK(denial(gun, "barrel_denial") == "The barrel is already sawn-off.");
    add_mod(gun, "stock_small");
    CHECK(denial(gun, "stock_denial") == "The stock is already sawn-off.");
}

/// The menu says why it refuses a gun.
TEST_CASE("the menu does not take a gun that cannot be sawn", "[iuse][lua][lua_gun]") {
    auto& you = start_state();
    auto& steel = give(you, "test_saw_gun_steel");
    const auto denied =
        see_denied({.id = "test_saw_gun_steel"}, "Can't cut off non-wooden stocks.");
    CHECK(
        use({.who = you, .it = give(you, "test_gun_saw"), .name = "saw_stock", .answers = {denied}})
        == 0);
    CHECK(steel.gunmods().empty());
}

/// One of two equal mods comes off. The barrel that was sawn off stays off.
TEST_CASE("a mod is taken off a gun", "[iuse][lua][lua_gun]") {
    auto& you = start_state();
    auto& gun = give(you, "test_saw_gun");
    CHECK(detach_denial(you, gun) == "Doesn't appear to be modded.");
    add_mod(gun, "barrel_small");
    CHECK(detach_denial(you, gun) == "None of the mods can be removed.");
    add_mod(gun, "test_mod_neg_int");
    add_mod(gun, "test_mod_neg_int");
    CHECK(detach_denial(you, gun).empty());

    const auto mod_name = itype_id("test_mod_neg_int")->nname(1);
    CHECK(use({.who = you, .it = gun, .name = "detach_gunmods"}) == 0);
    CHECK(said("Never mind."));
    CHECK(count_mods(gun, "test_mod_neg_int") == 2);

    CHECK(use({.who = you, .it = gun, .name = "detach_gunmods", .answers = {pick(mod_name)}}) == 0);
    CHECK(count_mods(gun, "test_mod_neg_int") == 1);
    CHECK(count_mods(gun, "barrel_small") == 1);
    CHECK(you.has_amount(itype_id("test_mod_neg_int"), 1));
}

/// The menu is for the player. An NPC leaves the mods alone.
TEST_CASE("an NPC takes no mods off", "[iuse][lua][lua_gun]") {
    auto& you = start_state();
    auto& other = spawn_npc(you.bub_pos() + point(2, 0), "test_talker");
    auto& gun = give(other, "test_saw_gun");
    add_mod(gun, "test_mod_neg_int");
    CHECK(use({.who = other, .it = gun, .name = "detach_gunmods"}) == 0);
    CHECK(count_mods(gun, "test_mod_neg_int") == 1);
}

/// A use that belongs to guns is reported when another item has it.
TEST_CASE("the use for gun mods belongs to guns", "[iuse][lua][lua_gun]") {
    start_state();
    const auto copy = itype_id("test_saw_gun")->get_use("detach_gunmods")->get_actor_ptr()->clone();
    const auto report = [&](const std::string& id) {
        return capture_debugmsg_during([&] { copy->finalize(itype_id(id)); });
    };
    CHECK(report("test_saw_gun").empty());
    CHECK_THAT(report("test_gun_saw"), Catch::Contains("it is not a gun"));
}
