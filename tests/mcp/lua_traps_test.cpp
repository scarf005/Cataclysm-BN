#include "avatar.h"
#include "calendar.h"
#include "cata_utility.h"
#include "catalua/catalua_impl.h"
#include "catch/catch.hpp"
#include "coordinates.h"
#include "explosion_queue.h"
#include "game.h"
#include "init.h"
#include "item.h"
#include "map/map.h"
#include "map/mapdata.h"
#include "map_helpers.h"
#include "mcp/client_screen_support.h"
#include "monster.h"
#include "mtype.h"
#include "npc.h"
#include "overmap/overmapbuffer.h"
#include "player_helpers.h"
#include "rng.h"
#include "sounds.h"
#include "state_helpers.h"
#include "timed_event.h"
#include "trap.h"
#include "type_id.h"

#include <algorithm>
#include <string>

namespace {

auto east_of_avatar() -> tripoint_bub_ms { return get_avatar().bub_pos() + point_east; }

/// Sets a trap on a tile and lets `who` set it off, or a thrown rock if there is nobody.
auto set_off(const std::string& id, const tripoint_bub_ms& pos, Creature* const who) -> void {
    get_map().trap_set(pos, trap_id(id));
    auto rock = item::spawn("rock");
    get_map().tr_at(pos).trigger(pos, who, who ? nullptr : &*rock);
}

auto has_trap(const std::string& id, const tripoint_bub_ms& pos) -> bool {
    return get_map().tr_at(pos).id == trap_str_id(id);
}

auto count_at(const tripoint_bub_ms& pos, const std::string& id) -> int {
    return std::ranges::count_if(get_map().i_at(pos), [&](const item* const it) {
        return it->typeId() == itype_id(id);
    });
}

} // namespace

/// Avatar, NPC and monster all go through the same Lua function. Each must lose hit points, and a
/// tiny monster must pass without setting off the trap.
TEST_CASE("caltrops hurt whoever is big enough to step on them", "[trap][lua]") {
    clear_all_state();
    auto& you = get_avatar();
    const auto pos = east_of_avatar();
    set_off("tr_caltrops", you.bub_pos(), &you);
    // A foot has no hit points of its own, so the leg loses them.
    CHECK(you.get_part_hp_cur(bodypart_id("leg_l")) < you.get_part_hp_max(bodypart_id("leg_l")));
    CHECK(you.knows_trap(you.bub_pos()));

    auto& person = spawn_npc(pos, "test_talker");
    set_off("tr_caltrops", pos, &person);
    CHECK(person.get_part_hp_cur(bodypart_id("leg_l"))
          < person.get_part_hp_max(bodypart_id("leg_l")));

    auto& zombie = spawn_test_monster("mon_zombie", pos + point_south);
    const auto moves = zombie.get_moves();
    set_off("tr_caltrops", zombie.bub_pos(), &zombie);
    CHECK(zombie.get_hp() < zombie.get_hp_max());
    CHECK(zombie.get_moves() == moves - 80);

    auto& tiny = spawn_test_monster("mon_test_tiny", pos + point_north);
    REQUIRE(tiny.get_size() == creature_size::tiny);
    set_off("tr_caltrops", tiny.bub_pos(), &tiny);
    CHECK(tiny.get_hp() == tiny.get_hp_max());
}

/// A thrown item sets off a trap without a creature. A bear trap then drops itself, a crossbow
/// goes off, and a trap that needs a victim stays.
TEST_CASE("a thrown item sets off a trap that needs no victim", "[trap][lua]") {
    clear_all_state();
    const auto pos = east_of_avatar();
    set_off("tr_beartrap", pos, nullptr);
    CHECK(count_at(pos, "beartrap") == 1);
    CHECK(has_trap("tr_null", pos));
    set_off("tr_crossbow", pos, nullptr);
    CHECK(has_trap("tr_null", pos));
    set_off("tr_blade", pos, nullptr);
    CHECK(has_trap("tr_blade", pos));
}

/// The victim can die or change its type while the trap still works on it.
TEST_CASE("traps finish when they kill or change the victim", "[trap][lua]") {
    clear_all_state();
    const auto pos = east_of_avatar();
    auto& zombie = spawn_test_monster("mon_zombie", pos);
    const auto keep = g->shared_from(zombie);
    zombie.set_hp(1);
    set_off("tr_test_shotgun", pos, &zombie);
    CHECK(zombie.is_dead());
    CHECK(has_trap("tr_null", pos));
    CHECK(count_at(pos, "test_rock") == 1);

    auto& dog = spawn_test_monster("mon_dog", pos + point_south);
    set_off("tr_goo", dog.bub_pos(), &dog);
    CHECK(dog.type->id == mtype_id("mon_blob"));
    auto& robot = spawn_test_monster("mon_copbot", pos + point_north);
    set_off("tr_goo", robot.bub_pos(), &robot);
    CHECK(robot.type->id == mtype_id("mon_copbot"));
    CHECK(robot.get_speed_base() == robot.type->speed - 15);
}

/// The bodies of ten zombies fill a pit. With fewer, a fall hurts as much as in an empty pit.
TEST_CASE("a pit hurts whoever falls until corpses fill it", "[trap][lua]") {
    const auto damage_with = [](const int corpses) {
        clear_all_state();
        auto& you = get_avatar();
        const auto pos = you.bub_pos();
        get_map().ter_set(pos, ter_id("t_pit"));
        REQUIRE(has_trap("tr_pit", pos));
        for (auto i = 0; i < corpses; ++i) {
            get_map().add_item(pos, item::make_corpse(mtype_id("mon_zombie"), calendar::turn, ""));
        }
        rng_set_engine_seed(1);
        auto lost = 0;
        for (auto i = 0; i < 20; ++i) {
            const auto before = you.get_hp();
            get_map().tr_at(pos).trigger(pos, &you, nullptr);
            lost += before - you.get_hp();
            you.set_all_parts_hp_to_max();
        }
        return lost;
    };
    const auto empty = damage_with(0);
    CHECK(empty > 0);
    CHECK(damage_with(9) == empty);
    CHECK(damage_with(10) == 0);
}

/// A grappling hook can save the avatar, which leaves the sinkhole there. Without one the tile
/// becomes a pit that holds the avatar.
TEST_CASE("a sinkhole becomes a pit unless the avatar pulls themselves out", "[trap][lua]") {
    clear_all_state();
    auto& you = get_avatar();
    const auto start = you.abs_pos();
    const auto hook = GENERATE(true, false);
    if (hook) {
        you.i_add(item::spawn("grapnel"));
        // More than the difficulty of the roll, whatever it is.
        you.set_skill_level(skill_id("throw"), 10);
    }
    const auto screen = client_screen_test::screen_guard{};
    client_screen_test::open_screen(
        [&] { set_off("tr_sinkhole", you.bub_pos(), &you); },
        [](const auto&) { return client_screen_test::run_action("YES"); });
    // The avatar moves, which can shift the map.
    const auto pos = abs_to_bub(start);
    CHECK(has_trap("tr_sinkhole", pos) == hook);
    CHECK((get_map().ter(pos) == ter_id("t_pit")) == !hook);
    CHECK(you.has_effect(efftype_id("in_pit")) == !hook);
}

/// A trap under a mount also cuts the rider.
TEST_CASE("a dissector cuts the rider with the mount", "[trap][lua]") {
    clear_all_state();
    auto& you = get_avatar();
    auto& horse = spawn_test_monster("mon_horse", east_of_avatar());
    horse.friendly = -1;
    horse.add_effect(efftype_id("monster_saddled"), 1_hours);
    you.mount_creature(horse);
    REQUIRE(you.is_mounted());
    set_off("tr_dissector", horse.bub_pos(), &horse);
    CHECK(horse.get_hp() < horse.get_hp_max());
    CHECK(you.get_part_hp_cur(bodypart_id("torso")) < you.get_part_hp_max(bodypart_id("torso")));
}

/// Both temple traps work on the whole map, and only for the avatar.
TEST_CASE("temple traps change tiles far away", "[trap][lua]") {
    clear_all_state();
    auto& you = get_avatar();
    auto& here = get_map();
    const auto pos = you.bub_pos();
    const auto far = pos + point(40, 0);
    here.ter_set(pos, ter_id("t_floor_red"));
    here.ter_set(far, ter_id("t_rock_green"));
    here.ter_set(far + point_south, ter_id("t_floor_green"));
    here.ter_set(far + point_north, ter_id("t_rock_blue"));
    auto& zombie = spawn_test_monster("mon_zombie", pos + point_east);
    set_off("tr_test_temple_toggle", pos, &zombie);
    CHECK(here.ter(far) == ter_id("t_rock_green"));
    set_off("tr_test_temple_toggle", pos, &you);
    CHECK(here.ter(far) == ter_id("t_floor_green"));
    CHECK(here.ter(far + point_south) == ter_id("t_rock_green"));
    CHECK(here.ter(far + point_north) == ter_id("t_rock_blue"));

    here.trap_set(far, trap_id("tr_temple_flood"));
    set_off("tr_temple_flood", pos, &you);
    CHECK(has_trap("tr_null", far));
    CHECK(g->timed_events.queued(TIMED_EVENT_TEMPLE_FLOOD));
    g->timed_events = timed_event_manager{};
}

/// The telepad must clean up its own tile, although the victim leaves it, and explosives must
/// remove themselves.
TEST_CASE("traps that move the victim or explode", "[trap][lua]") {
    clear_all_state();
    const auto pos = east_of_avatar() + point(20, 0);
    auto& zombie = spawn_test_monster("mon_zombie", pos);
    set_off("tr_telepad", pos, &zombie);
    CHECK(zombie.bub_pos() != pos);
    auto& hulk = spawn_test_monster("mon_zombie_hulk", pos);
    const auto keep = g->shared_from(hulk);
    set_off("tr_landmine", pos, &hulk);
    explosion_handler::get_explosion_queue().execute();
    CHECK(hulk.get_hp() < hulk.get_hp_max());
    CHECK(has_trap("tr_null", pos));
}

/// A trap with a table of callbacks used to read through a null pointer when an item set it off.
/// All three callbacks must run without a target then, and with one for a creature.
TEST_CASE("an item sets off a trap with a table of Lua callbacks", "[trap][lua]") {
    clear_all_state();
    auto& lua = DynamicDataLoader::get_instance().lua->lua;
    const auto pos = east_of_avatar();
    const auto calls = [&](Creature* const who) {
        lua["test_trap_calls"] = sol::lua_nil;
        set_off("tr_test_lua_table", pos, who);
        CHECK(has_trap("tr_null", pos));
        return lua["test_trap_calls"].get<std::string>();
    };
    CHECK(calls(nullptr) == "can:nobody on:nobody after:nobody ");
    CHECK(calls(&spawn_test_monster("mon_zombie", pos)) == "can:someone on:someone after:someone ");
}

/// Open air is a ledge. A walking monster falls to the floor and a flier stays above it.
TEST_CASE("ledge traps drop walkers but spare fliers", "[trap][lua][lua_ledge]") {
    clear_all_state();
    auto& here = get_map();
    const auto floor = east_of_avatar();
    const auto top = floor + tripoint_above;
    here.ter_set(floor, ter_id("t_floor"));
    here.ter_set(top, ter_id("t_open_air"));
    REQUIRE(has_trap("tr_ledge", top));
    const auto flying = GENERATE(false, true);
    auto& mon = spawn_test_monster(flying ? "mon_mothman" : "mon_zombie", top);
    REQUIRE(mon.flies() == flying);
    here.tr_at(top).trigger(top, &mon);
    CHECK(mon.bub_pos() == (flying ? top : floor));
}

/// A thrown rock leaves the alarm set. The spell fires for a creature and returns the cans once.
TEST_CASE("a spell trap waits for a creature", "[trap][lua][lua_spell_trap]") {
    clear_all_state();
    const auto cleanup = on_out_of_scope([] { sounds::reset_sounds(); });
    const auto& heard = get_map().m_sound_cache.sound_instances;
    const auto pos = east_of_avatar();
    set_off("tr_can_alarm", pos, nullptr);
    REQUIRE(has_trap("tr_can_alarm", pos));
    get_map().batch_flood_fill_sounds();
    CHECK(heard.empty());
    auto& mon = spawn_test_monster("mon_zombie", pos);
    get_map().tr_at(pos).trigger(pos, &mon);
    CHECK(has_trap("tr_null", pos));
    CHECK(count_at(pos, "can_alarm_trap") == 1);
    get_map().batch_flood_fill_sounds();
    REQUIRE(heard.size() == 1);
    CHECK(heard.front().sound.description == "empty cans clattering!");
    CHECK(heard.front().sound.volume == 25);
}

/// The shifting hall reacts only to people and consumes the trap before updating the map.
TEST_CASE("the shifting hall waits for a person", "[trap][lua][lua_regen]") {
    clear_all_state();
    const auto omt = get_avatar().abs_omt_pos();
    const auto previous = ACTIVE_OVERMAP_BUFFER.ter(omt);
    const auto restore = on_out_of_scope([&] { ACTIVE_OVERMAP_BUFFER.ter_set(omt, previous); });
    ACTIVE_OVERMAP_BUFFER.ter_set(omt, oter_id("field"));
    // The north-facing layout places its next trigger at (11, 11) and the floor at (13, 11).
    // Moving the avatar can shift the loaded map, so take the local position afterwards.
    get_avatar().setpos(project_combine(omt, point_omt_ms(11, 11)));
    const auto pos = get_avatar().bub_pos();
    const auto floor = pos + tripoint_rel_ms(2, 0, 0);
    get_map().ter_set(floor, ter_id("t_dirt"));
    set_off("tr_microlab_shifting_hall", pos, nullptr);
    REQUIRE(has_trap("tr_microlab_shifting_hall", pos));
    CHECK(get_map().ter(floor) == ter_id("t_dirt"));
    get_map().tr_at(pos).trigger(pos, &get_avatar());
    CHECK(get_map().ter(floor) == ter_id("t_strconc_floor"));
    CHECK(get_map().tr_at(pos).map_regen_target() == "microlab_shifting_hall_2");
}
