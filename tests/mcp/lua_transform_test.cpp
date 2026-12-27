#include "avatar.h"
#include "calendar.h"
#include "cata_utility.h"
#include "catalua/catalua_impl.h"
#include "catalua_sol.h"
#include "catch/catch.hpp"
#include "game.h"
#include "init.h"
#include "item.h"
#include "itype.h"
#include "iuse_actor.h"
#include "map/field_type.h"
#include "map/map.h"
#include "map_helpers.h"
#include "mcp/lua_use_copy.h"
#include "mcp/lua_use_support.h"
#include "monster.h"
#include "mtype.h"
#include "player_activity.h"
#include "state_helpers.h"
#include "type_id.h"

#include <string>
#include <utility>
#include <vector>

/// A copied use keeps the target and age the C++ item menu reads. Neither a tick nor an
/// early attempt changes the lamp. At the deadline the countdown itself activates it.
TEST_CASE("a delayed transform waits for manual activation", "[iuse][lua][lua_transform]") {
    auto& you = lua_use_test::start_state();
    const auto cleanup = on_out_of_scope([] { clear_all_state(); });
    auto& lamp = lua_use_test::give(you, "test_delayed_lamp");
    const auto use = *lamp.get_use("delayed_transform");
    const auto* actor = dynamic_cast<const delayed_transform_iuse*>(use.get_actor_ptr());
    REQUIRE(actor);
    CHECK(actor->target == itype_id("test_lamp_on"));
    const auto turn = restore_on_out_of_scope(calendar::turn);
    calendar::turn += 6_turns;
    CHECK(actor->time_to_do(lamp) == 1);
    const auto moves = you.get_moves();
    CHECK(use.call(you, lamp, false, you.bub_pos()) == 0);
    CHECK(lamp.typeId() == itype_id("test_delayed_lamp"));
    calendar::turn += 1_turns;
    lamp.type->tick(you, lamp, you.bub_pos());
    CHECK_FALSE(lamp.is_active());
    auto lines = std::vector<iteminfo>{};
    use.dump_info(lamp, lines);
    REQUIRE(lines.size() == 2);
    CHECK(lines.back().dValue == 5);
    CHECK(lua_use_test::use({.who = you, .it = lamp, .name = "delayed_transform"}) == 0);
    CHECK(lamp.typeId() == itype_id("test_lamp_on"));
    CHECK(lamp.is_active());
    CHECK(lamp.charges == 4);
    CHECK(lamp.get_counter() == 5);
    CHECK(you.get_moves() == moves - 25);
}

/// Unpacking the LAW must attach its strap after loading the rocket. An active item with a
/// nonzero counter shows whether finish_transform ran after both sets of gun mods.
TEST_CASE("unpacking the LAW finishes the gun transform", "[iuse][lua][lua_transform]") {
    auto& you = lua_use_test::start_state();
    const auto cleanup = on_out_of_scope([] { clear_all_state(); });
    auto& launcher = lua_use_test::give(you, "LAW_Packed");
    launcher.activate();
    launcher.set_counter(5);
    CHECK(lua_use_test::use({.who = you, .it = launcher, .name = "transform"}) == 0);
    REQUIRE(launcher.typeId() == itype_id("LAW"));
    CHECK(launcher.ammo_current() == itype_id("66mm_HEAT"));
    CHECK(launcher.ammo_remaining() == 1);
    CHECK(launcher.gunmod_find(itype_id("shoulder_strap")));
    CHECK_FALSE(launcher.is_active());
    CHECK(launcher.get_counter() == 0);
}

/// A restricted piece refuses manual activation, follows the control and switches off on removal.
TEST_CASE("a set transforms a worn piece", "[iuse][lua][lua_transform]") {
    auto& you = lua_use_test::start_state();
    const auto cleanup = on_out_of_scope([] { clear_all_state(); });
    auto& control = lua_use_test::give(you, "test_lamp_control");
    auto shirt = item::spawn("test_lamp_shirt");
    auto& piece = *shirt;
    REQUIRE_FALSE(you.wear_item(std::move(shirt), false));
    REQUIRE_FALSE(
        piece.get_use("set_transformed")->can_call(you, piece, false, you.bub_pos()).success());
    CHECK(lua_use_test::use({.who = you, .it = control, .name = "set_transform"}) == 0);
    CHECK(control.is_active());
    CHECK(piece.typeId() == itype_id("test_lamp_shirt_on"));
    CHECK(piece.is_active());
    REQUIRE(you.takeoff(piece));
    CHECK(piece.typeId() == itype_id("test_lamp_shirt"));
    CHECK_FALSE(piece.is_active());
}

/// A saved monster type can disappear with a mod. Invoke the item through the character so
/// an erroneous charge cost would remove the artificial womb and its saved specimen.
TEST_CASE("an invalid deployment preserves the saved specimen", "[iuse][lua][lua_transform]") {
    auto& you = lua_use_test::start_state();
    const auto cleanup = on_out_of_scope([] { clear_all_state(); });
    auto& device = lua_use_test::give(you, "embryo");
    device.activate();
    device.set_var("place_monster_override", "mon_test_missing_specimen");
    device.set_var("place_monster_override_name", "Lookout");
    const auto moves = you.get_moves();
    REQUIRE_FALSE(you.invoke_item(&device, "place_monster"));
    REQUIRE(you.has_item(device));
    CHECK(device.is_active());
    CHECK(device.typeId() == itype_id("embryo"));
    CHECK(device.get_var("place_monster_override") == "mon_test_missing_specimen");
    CHECK(device.get_var("place_monster_override_name") == "Lookout");
    CHECK(you.get_moves() == moves);

    // Mods can also call the binding directly, without the actor's validation.
    auto& lua = DynamicDataLoader::get_instance().lua->lua;
    const auto script = lua.load(R"(
        local item = ...
        local id = MonsterTypeId.new(item:get_var_str("place_monster_override", ""))
        return item:deploy_monster({ type = id, no_drops = true, around = true, choose = error })
    )");
    REQUIRE(script.valid());
    const auto result = sol::protected_function(script)(&device);
    REQUIRE(result.valid());
    CHECK(result.get_type() == sol::type::lua_nil);
    CHECK(device.is_active());
}

/// A script can keep a round after dropping the temporary slots. Collect both tables before
/// reading the id so the script has to own the value.
TEST_CASE("a round outlives its monster ammo slot", "[iuse][lua][lua_transform]") {
    auto turret = monster(mtype_id("mon_test_ammo_variants"));
    REQUIRE(turret.type->starting_ammo.size() == 1);
    auto& lua = DynamicDataLoader::get_instance().lua->lua;
    const auto script = lua.load(R"(
        local monster = ...
        local id = monster:ammo_slots()[1].rounds[1]
        collectgarbage("collect")
        collectgarbage("collect")
        return id:str(), type(monster:ammo_slots()[1].rounds)
    )");
    REQUIRE(script.valid());
    const auto result = sol::protected_function(script)(&turret);
    REQUIRE(result.valid());
    CHECK(result.get<std::string>(0) == turret.type->starting_ammo.begin()->first.str());
    CHECK(result.get<std::string>(1) == "table");
}

/// The same deployment loads both compatible rounds in slot order, up to capacity.
/// An active device deploys at its landing site without a second move cost.
TEST_CASE("a deployed turret takes its ammunition and label", "[iuse][lua][lua_transform]") {
    auto& you = lua_use_test::start_state();
    const auto cleanup = on_out_of_scope([] { clear_all_state(); });
    auto& device = lua_use_test::give(you, "test_deploy_turret");
    device.set_var("item_label", "Lookout");
    const auto* actor = dynamic_cast<const place_monster_iuse*>(
        device.get_use("place_monster")->get_actor_ptr());
    REQUIRE(actor);
    REQUIRE(actor->mtypeid == mtype_id("mon_test_ammo_variants"));
    REQUIRE(actor->mtypeid->starting_ammo.size() == 1);
    const auto first = actor->mtypeid->starting_ammo.begin()->first;
    const auto rounds = monster(actor->mtypeid).ammo_slot_items(first);
    REQUIRE(rounds.size() == 2);
    const auto second = rounds.back();
    you.i_add(item::spawn(first, calendar::turn, 3));
    you.i_add(item::spawn(second, calendar::turn, 9));
    const auto moves = you.get_moves();
    const auto remote = GENERATE(false, true);
    const auto tile = you.bub_pos() + point_east * (remote ? 3 : 1);
    if (remote) {
        device.activate();
        device.type->tick(you, device, tile);
    } else {
        CHECK(lua_use_test::use({.who = you, .it = device, .name = "place_monster"}) == 0);
        CHECK(
            lua_use_test::use(
                {.who = you,
                 .it = device,
                 .name = "place_monster",
                 .answers = {lua_use_test::act("RIGHT")}})
            == 1);
    }
    auto* turret = g->critter_at<monster>(tile);
    REQUIRE(turret);
    CHECK(you.get_moves() == moves - (remote ? 0 : 65));
    CHECK(turret->friendly == -1);
    CHECK(turret->has_effect(efftype_id("pet")));
    CHECK(turret->unique_name == "Lookout");
    CHECK(turret->ammo.at(first) == 3);
    CHECK(turret->ammo.at(second) == 7);
    CHECK(you.charges_of(first) == 0);
    CHECK(you.charges_of(second) == 2);
}

/// An attempt on bare ground remembers the tool, tile, light and practice for ACT_START_FIRE.
TEST_CASE("a firestarter records work for the fire activity", "[iuse][lua][lua_transform]") {
    auto& you = lua_use_test::start_state();
    const auto cleanup = on_out_of_scope([] { clear_all_state(); });
    auto& tool = lua_use_test::give(you, "test_igniter");
    const auto pos = you.bub_pos() + point_east;
    get_map().ter_set(pos, ter_id("t_dirt"));
    get_map().i_clear(pos);
    CHECK(tool.type->invoke(you, tool, pos, "firestarter") == 0);
    REQUIRE(you.has_activity(activity_id("ACT_START_FIRE")));
    CHECK(you.activity->placement == bub_to_abs(pos));
    REQUIRE(you.activity->get_tools().size() == 1);
    CHECK(&*you.activity->get_tools().front() == &tool);
    CHECK(you.activity->moves_total == 500);
    CHECK(you.activity->index == 3);
    REQUIRE(you.activity->values.size() == 1);
    CHECK(you.activity->values.front() == static_cast<int>(g->natural_light_level(pos.z())));
}

/// Cancelling the timer preserves the original item. Explicit target charges override the timer.
TEST_CASE("a timer asks before transforming a bomb", "[iuse][lua][lua_transform]") {
    auto& you = lua_use_test::start_state();
    const auto cleanup = on_out_of_scope([] { clear_all_state(); });
    auto& bomb = lua_use_test::give(you, "test_timed_bomb");
    const auto* change = dynamic_cast<const iuse_transform*>(
        bomb.get_use("transform")->get_actor_ptr());
    REQUIRE(change);
    REQUIRE(change->set_timer);
    CHECK(lua_use_test::use({.who = you, .it = bomb, .name = "transform"}) == 0);
    CHECK_FALSE(bomb.is_active());
    CHECK(bomb.typeId() == itype_id("test_timed_bomb"));
    CHECK(
        lua_use_test::use(
            {.who = you, .it = bomb, .name = "transform", .answers = {lua_use_test::type_in("12")}})
        == 0);
    CHECK(bomb.typeId() == change->target);
    CHECK(bomb.charges == 7);
    CHECK(bomb.is_active());
}

/// A nearby tool requirement stops a bow adjustment and explains which quality is missing.
TEST_CASE("a transform checks adjacent tools", "[iuse][lua][lua_transform]") {
    auto& you = lua_use_test::start_state();
    const auto cleanup = on_out_of_scope([] { clear_all_state(); });
    auto& bow = lua_use_test::give(you, "test_compbow");
    const auto result = bow.get_use("transform")->can_call(you, bow, false, you.bub_pos());
    CHECK_FALSE(result.success());
    CHECK(result.str().contains("You need a tool with"));
    get_map().add_item(you.bub_pos() + point_east, item::spawn("test_sonic_screwdriver"));
    CHECK(bow.get_use("transform")->can_call(you, bow, false, you.bub_pos()).success());
}

/// A quick fire on flammable ground spends moves at once and leaves no pending work.
TEST_CASE("a fast firestarter lights the tile immediately", "[iuse][lua][lua_transform]") {
    auto& you = lua_use_test::start_state();
    const auto cleanup = on_out_of_scope([] { clear_all_state(); });
    auto& tool = lua_use_test::give(you, "test_igniter");
    const auto quick = lua_use_test::
        load_copy("test_igniter", "firestarter", R"({"type":"firestarter","moves":10})");
    const auto pos = you.bub_pos() + point_east;
    get_map().ter_set(pos, ter_id("t_test_flammable_bool"));
    get_map().i_clear(pos);
    const auto moves = you.get_moves();
    CHECK(quick->use(you, tool, false, pos) == tool.type->charges_to_use());
    CHECK(get_map().get_field(pos, fd_fire));
    CHECK(you.get_moves() == moves - 100);
    CHECK(you.activity->is_null());
}

/// A mod can open an item into a container of charges. Conflicting quantities must fail at load.
TEST_CASE("a transform reads container and charge options", "[iuse][lua][lua_transform]") {
    auto& you = lua_use_test::start_state();
    const auto cleanup = on_out_of_scope([] { clear_all_state(); });
    auto& pack = lua_use_test::give(you, "test_lamp");
    const auto open = lua_use_test::load_copy(
        "test_lamp", "transform",
        R"({"type":"transform","target":"test_item_group_water","container":"test_waterskin","target_charges":3})");
    CHECK(open->use(you, pack, false, you.bub_pos()) == 0);
    REQUIRE(pack.typeId() == itype_id("test_waterskin"));
    REQUIRE_FALSE(pack.contents.empty());
    CHECK(pack.contents.front().typeId() == itype_id("test_item_group_water"));
    CHECK(pack.contents.front().charges == 3);
    CHECK_THROWS_WITH(
        lua_use_test::load_use(
            "test_lamp", "transform",
            R"({"type":"transform","target":"test_lamp_on","target_charges":2,"rand_target_charges":[1,2]})"),
        Catch::Contains("both fixed and random target charges"));
}
