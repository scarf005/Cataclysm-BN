#include "avatar.h"
#include "calendar.h"
#include "cata_utility.h"
#include "catalua/catalua_coord.h"
#include "catalua/catalua_impl.h"
#include "catalua_sol.h"
#include "catch/catch.hpp"
#include "character.h"
#include "coordinates.h"
#include "init.h"
#include "input.h"
#include "item.h"
#include "item/fault.h"
#include "itype.h"
#include "map/mapdata.h"
#include "math/point.h"
#include "mcp/client_screen_support.h"
#include "mcp/lua_use_support.h"
#include "player_activity.h"
#include "requirements.h"
#include "type_id.h"

#include <string>

/// A Lua examine called by name must receive the supplied user and position, even on a tile
/// with no examine action. Record each registered callback in turn.
TEST_CASE("named Lua examines receive the requested tile", "[mcp][lua_examine][autoclave]") {
    auto& you = lua_use_test::start_state();
    const auto pos = you.bub_pos() + point_east;
    const auto id =
        GENERATE(as<std::string>{}, "deployed_furniture", furn_id("test_f_keg")->examine_action_id,
                 "chainfence", "locked_object", "intercom", "reload_furniture");
    CAPTURE(id);
    auto& lua = DynamicDataLoader::get_instance().lua->lua;
    auto examine = lua["game"]["examine_functions"].get<sol::table>();
    const auto original = examine[id].get<sol::object>();
    REQUIRE(original.is<sol::protected_function>());
    auto calls = 0;
    const auto restore = on_out_of_scope([&] { examine[id] = original; });
    examine[id] = [&](const sol::table& params) {
        ++calls;
        CHECK(params["user"].get<Character*>() == &you);
        CHECK(params["pos"].get<tripoint_bub_ms>() == pos);
    };

    const auto call = lua["gapi"]["call_builtin_examine"].get<sol::protected_function>();
    REQUIRE(call(id, you.as_character(), pos).valid());
    CHECK(calls == 1);
}

/// Use the real sterilization menu. Only a confirmed CBM starts work, and neither choice
/// charges the tool at invocation.
TEST_CASE("AUTOCLAVE starts mending only the selected CBM", "[mcp][lua_iuse][autoclave]") {
    auto& you = lua_use_test::start_state();
    auto& tool = lua_use_test::give(you, "autoclave");
    tool.ammo_set(itype_id("battery"), 5000);
    auto& cbm = lua_use_test::give(you, "test_bionic");
    const auto fault = fault_id("fault_bionic_nonsterile");
    cbm.faults.insert(fault);
    const auto* method = fault->find_mending_method("mend_fault_bonic_nonsterile_autoclave");
    REQUIRE(method != nullptr);
    for (const auto& [skill, level] : method->skills) { you.set_skill_level(skill, level); }
    for (const auto& options : method->requirements->get_components()) {
        REQUIRE_FALSE(options.empty());
        const auto& part = options.front();
        you.i_add(item::spawn(part.type, calendar::turn, part.count));
    }

    SECTION("use and active ticks keep the built-in menu even with a Lua namesake") {
        const auto tick = GENERATE(false, true);
        CAPTURE(tick);
        auto& lua = DynamicDataLoader::get_instance().lua->lua;
        auto examine = lua["game"]["examine_functions"].get<sol::table>();
        const auto original = examine["autoclave_empty"].get<sol::object>();
        auto intercepted = false;
        const auto restore = on_out_of_scope([&] { examine["autoclave_empty"] = original; });
        examine["autoclave_empty"] = [&](sol::table) { intercepted = true; };

        if (tick) {
            const auto screen = client_screen_test::screen_guard{};
            tool.activate();
            client_screen_test::open_stack(
                [&] { tool.type->tick(you, tool, you.bub_pos()); },
                [](const auto&, const auto& shown) {
                    CHECK(shown.kind == "inventory");
                    return input_event(KEY_ESCAPE, input_event_t::keyboard);
                });
        } else {
            CHECK(lua_use_test::use({.who = you, .it = tool, .name = "AUTOCLAVE"}) == 0);
        }
        CHECK_FALSE(intercepted);
        CHECK(lua_use_test::said("Never mind."));
        CHECK(you.activity->is_null());
    }

    SECTION("select a non-sterile CBM") {
        const auto answers = lua_use_test::take({.id = "test_bionic"});
        CHECK(lua_use_test::use({.who = you, .it = tool, .name = "AUTOCLAVE", .answers = answers})
              == 0);
        REQUIRE(you.has_activity(activity_id("ACT_MEND_ITEM")));
        REQUIRE(you.activity->targets.size() == 1);
        CHECK(&*you.activity->targets.front() == &cbm);
        CHECK_FALSE(lua_use_test::said("Never mind."));
    }
    CHECK(tool.ammo_remaining() == 5000);
    CHECK(cbm.has_fault(fault));
}
