#include "avatar.h"
#include "cata_utility.h"
#include "catalua/catalua_icallback_actor.h"
#include "catalua/catalua_impl.h"
#include "catalua_sol.h"
#include "catch/catch.hpp"
#include "client_screen_support.h"
#include "engine_client/engine_client_contract.h"
#include "engine_client/engine_client_world.h"
#include "init.h"
#include "item.h"
#include "itype.h"
#include "map/map.h"
#include "state_helpers.h"

#include <algorithm>
#include <string>

/// Lua may refuse either half of a weapon swap. A client's wield asks no question when the old
/// weapon fits into the inventory, so nothing but the refusal itself keeps that weapon in hand. The
/// test gives the pipe in hand, then the hammer that would replace it, a function that says no.
TEST_CASE(
    "a script that refuses a swap leaves the old weapon in hand",
    "[client][interaction][mcp][engine_client_contract][lua]") {
    namespace ec = engine_client;
    clear_all_state();
    auto& you = get_avatar();
    you.worn.push_back(item::spawn("test_backpack"));
    REQUIRE_FALSE(you.wield(item::spawn("test_pipe")));
    you.i_add(item::spawn("hammer"));
    auto& lua = DynamicDataLoader::get_instance().lua->lua;
    const auto refuse = [&]() -> sol::protected_function {
        return lua.safe_script("return function( params ) return false end")
            .get<sol::protected_function>();
    };
    const auto verb = GENERATE(ec::item_verb::unwield, ec::item_verb::wield);
    const auto refuses_new = verb == ec::item_verb::wield;
    const auto actor = lua_iwieldable_actor{
        "test",
        {},
        {},
        refuses_new ? refuse() : sol::protected_function{},
        refuses_new ? sol::protected_function{} : refuse()};
    auto& callbacks =
        const_cast<itype&>(*itype_id(refuses_new ? "hammer" : "test_pipe")).iwieldable_callbacks;
    const auto cleanup = on_out_of_scope([&callbacks, old = callbacks] {
        callbacks = old;
        clear_all_state();
    });
    callbacks = &actor;
    // Last, because clearing the state asks questions while a screen is up.
    const auto screen = client_screen_test::screen_guard{};
    const auto stacks = ec::world::item_stacks(get_map(), you);
    const auto row = std::ranges::
        find(stacks.inventory, refuses_new ? "hammer" : "test_pipe", [](const auto& stack) {
            return stack.row.appearance.id.value_or("");
        });
    REQUIRE(row != stacks.inventory.end());
    const auto moves = you.moves;

    REQUIRE(ec::run_item_operation({.verb = verb, .item_id = row->row.id}));

    CHECK(you.primary_weapon().typeId() == itype_id("test_pipe"));
    CHECK(you.moves == moves);
}
