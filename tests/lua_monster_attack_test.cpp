#include "avatar.h"
#include "calendar.h"
#include "catalua/catalua_icallback_actor.h"
#include "catalua/catalua_impl.h"
#include "catalua/lua_attack_conditions.h"
#include "catalua_sol.h"
#include "catch/catch.hpp"
#include "coordinates.h"
#include "debug.h"
#include "game.h"
#include "init.h"
#include "item.h"
#include "map/map.h"
#include "map_helpers.h"
#include "monster.h"
#include "monstergenerator.h"
#include "state_helpers.h"
#include "timed_event.h"
#include "type_id.h"

#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

namespace {
auto spawn_attacker(const std::string& attack) -> monster& {
    clear_all_state();
    auto& mon = spawn_test_monster(
        "mon_test_lua_attacker", get_avatar().bub_pos() + tripoint_rel_ms(2, 0, 0));
    mon.set_dest(get_avatar().bub_pos());
    mon.set_special_attack_cooldown(attack, 0);
    return mon;
}

struct attack_options {
    std::string attack;
    std::string type;
    int distance = 1;
    int friendly = 0;
};

/// A monster of the game on lit ground east of the avatar, ready to attack them.
auto spawn_native_attacker(const attack_options& opts) -> monster& {
    clear_all_state();
    calendar::turn = calendar::turn_zero + 12_hours;
    auto& you = get_avatar();
    auto& mon = spawn_test_monster(opts.type, you.bub_pos() + tripoint_rel_ms(opts.distance, 0, 0));
    mon.friendly = opts.friendly;
    mon.anger = 100;
    mon.morale = 100;
    mon.set_dest(you.bub_pos());
    mon.set_special_attack_cooldown(opts.attack, 0);
    g->reset_light_level();
    auto& here = get_map();
    here.invalidate_map_cache(0);
    here.build_map_cache(0);
    here.update_visibility_cache(0);
    return mon;
}
} // namespace

TEST_CASE("a mod defines a monster attack in Lua", "[monster][lua][mattack]") {
    auto& mon = spawn_attacker("test_lua_attack");
    CHECK(mon.use_special_attack("test_lua_attack"));
    CHECK(mon.get_value("test_lua_attack") == "ran");
    CHECK(mon.get_special_attack_cooldown("test_lua_attack") == 5);
}

TEST_CASE("a Lua monster attack that did not happen stays ready", "[monster][lua][mattack]") {
    auto& mon = spawn_attacker("test_lua_attack_refuses");
    CHECK_FALSE(mon.use_special_attack("test_lua_attack_refuses"));
    CHECK(mon.get_special_attack_cooldown("test_lua_attack_refuses") == 0);
}

TEST_CASE(
    "a failing Lua monster attack is reported and waits out its cooldown",
    "[monster][lua][mattack]") {
    auto& mon = spawn_attacker("test_lua_attack_fails");
    auto used = false;
    const auto message = capture_debugmsg_during([&]() {
        used = mon.use_special_attack("test_lua_attack_fails");
    });
    CHECK_THAT(message,
               Catch::Contains("test_lua_attack_fails") && Catch::Contains("broken test attack"));
    CHECK(used);
    CHECK(mon.get_special_attack_cooldown("test_lua_attack_fails") == 7);
}

/// The function would mark the monster, so an unmarked one shows that Lua did not run.
TEST_CASE("the engine checks the conditions of a Lua monster attack", "[monster][lua][mattack]") {
    const auto attack = std::string("test_lua_attack_when");
    auto& mon = spawn_attacker(attack);
    SECTION("the target is too far away") {
        CHECK_FALSE(mon.use_special_attack(attack));
        CHECK(mon.get_value(attack).empty());
        CHECK(mon.get_special_attack_cooldown(attack) == 0);
    }
    SECTION("the target is next to it") {
        mon.setpos(get_avatar().bub_pos() + tripoint_rel_ms(1, 0, 0));
        CHECK(mon.use_special_attack(attack));
        CHECK(mon.get_value(attack) == "ran");
        CHECK(mon.get_special_attack_cooldown(attack) == 5);
    }
    SECTION("an effect prevents it") {
        mon.setpos(get_avatar().bub_pos() + tripoint_rel_ms(1, 0, 0));
        mon.add_effect(efftype_id("downed"), 1_hours);
        CHECK_FALSE(mon.use_special_attack(attack));
        CHECK(mon.get_value(attack).empty());
    }
}

TEST_CASE("each condition of a monster attack is checked", "[monster][lua][mattack]") {
    auto& lua = DynamicDataLoader::get_instance().lua->lua;
    auto& mon = spawn_attacker("test_lua_attack");
    const auto met = [&](const std::string& when) {
        return cata::read_attack_conditions("test", lua.script("return " + when)).met_by(mon);
    };
    // The avatar stands two tiles away, in the light.
    CHECK(met("{}"));
    CHECK(met("{ friendly = false }"));
    CHECK_FALSE(met("{ friendly = true }"));
    CHECK(met("{ has_target = true, target_within = 2, clear_shot = 2 }"));
    CHECK_FALSE(met("{ target_within = 1 }"));
    CHECK_FALSE(met("{ clear_shot = 1 }"));
    CHECK_FALSE(met("{ target_adjacent = true }"));
    CHECK_FALSE(met("{ target_in_reach = true }"));
    CHECK(met("{ avatar_within = 2, sees_avatar = true }"));
    CHECK_FALSE(met("{ avatar_within = 1 }"));
    CHECK(met("{ can_act = true, armed = true, one_in = 1 }"));
    CHECK_FALSE(met("{ with_effect = 'downed' }"));
    CHECK(met("{ without_effect = 'downed' }"));
    mon.add_effect(efftype_id("downed"), 1_hours);
    CHECK(met("{ with_effect = 'downed' }"));
    CHECK_FALSE(met("{ without_effect = 'downed' }"));
    mon.friendly = -1;
    CHECK(met("{ friendly = true }"));
    // A friendly monster has no hostile target, even if one stands where it is going.
    CHECK_FALSE(met("{ has_target = true }"));

    // One in two comes up about half of the time.
    const auto half = cata::read_attack_conditions("test", lua.script("return { one_in = 2 }"));
    auto count = 0;
    for (auto i = 0; i < 1000; ++i) { count += half.met_by(mon); }
    CHECK(count > 400);
    CHECK(count < 600);
}

TEST_CASE("a mistake in a monster attack table is an error", "[lua][mattack]") {
    auto& lua = DynamicDataLoader::get_instance().lua->lua;
    const auto read = [&](const std::string& entry) {
        lua_mattack_actor::read("test", lua.script("return " + entry));
    };
    CHECK_NOTHROW(read("function() end"));
    CHECK_NOTHROW(read("{ attack = function() end }"));
    CHECK_THROWS_WITH(read("7"), Catch::Contains("must be a function or a table"));
    CHECK_THROWS_WITH(read("{ when = {} }"), Catch::Contains("`attack`"));
    CHECK_THROWS_WITH(read("{ attack = function() end, wen = {} }"), Catch::Contains("'wen'"));
    CHECK_THROWS_WITH(read("{ attack = function() end, when = { target_witin = 4 } }"),
                      Catch::Contains("unknown option 'target_witin'"));
    CHECK_THROWS_WITH(read("{ attack = function() end, when = { target_within = 1.5 } }"),
                      Catch::Contains("a whole number above 0"));
    CHECK_THROWS_WITH(read("{ attack = function() end, when = { can_act = false } }"),
                      Catch::Contains("must be true"));
}

/// A monster that leads others counts itself among its friends. The dead do not follow.
TEST_CASE("Lua gets the living friends of a monster near a place", "[monster][lua][mattack]") {
    clear_all_state();
    const auto pos = get_avatar().bub_pos() + tripoint_rel_ms(10, 0, 0);
    auto& leader = spawn_test_monster("mon_zombie", pos);
    auto& twin = spawn_test_monster("mon_zombie", pos + tripoint_rel_ms(3, 0, 0));
    auto& other_twin = spawn_test_monster("mon_zombie", pos + tripoint_rel_ms(-3, 0, 0));
    spawn_test_monster("mon_zombie", pos + tripoint_rel_ms(0, 9, 0));
    auto& dead = spawn_test_monster("mon_zombie", pos + tripoint_rel_ms(0, 3, 0));
    const auto keep = g->shared_from(dead);
    dead.die(nullptr);

    auto& lua = DynamicDataLoader::get_instance().lua->lua;
    const auto find =
        lua.script("return function(z) return gapi.get_monsters_if({ "
                   "within = { pos = z:get_pos_ms(), range = 4 }, "
                   "friendly_to = { z } }) end")
            .get<sol::protected_function>();
    const auto result = find(&leader);
    REQUIRE(result.valid());
    const auto found = result.get<std::vector<monster*>>();
    CHECK(found.size() == 3);
    CHECK(std::ranges::contains(found, &leader));
    CHECK(std::ranges::contains(found, &twin));
    CHECK(std::ranges::contains(found, &other_twin));
}

TEST_CASE("a mod replaces a monster attack that Lua defines", "[monster][lua][mattack]") {
    auto& mon = spawn_attacker("DANCE");
    CHECK(mon.use_special_attack("DANCE"));
    CHECK(mon.get_value("test_dance") == "replaced");
}

TEST_CASE("a ported shriek is a sound of the monster", "[monster][lua][mattack][sound]") {
    auto& mon = spawn_attacker("SHRIEK");
    REQUIRE(mon.use_special_attack("SHRIEK"));
    auto& here = get_map();
    here.batch_flood_fill_sounds();
    REQUIRE(here.m_sound_cache.sound_instances.size() == 1);
    const auto& sound = here.m_sound_cache.sound_instances.front().sound;
    CHECK(sound.volume == 120);
    CHECK(sound.from_monster);
    CHECK(sound.monfaction == mon.faction.id());
}

TEST_CASE("a ported stare marks the avatar", "[monster][lua][mattack]") {
    auto& mon = spawn_attacker("STARE");
    REQUIRE(mon.use_special_attack("STARE"));
    CHECK(get_avatar().has_effect(efftype_id("attention")));
}

/// A robot warns the avatar and gives them time to hide before it shoots.
TEST_CASE("a Lua robot takes aim at the avatar before it fires", "[monster][lua][mattack]") {
    auto& bot = spawn_native_attacker(
        {.attack = "MULTI_ROBOT", .type = "mon_test_gun_robot", .distance = 8});
    const auto rounds = bot.ammo.at(itype_id("556"));
    REQUIRE(bot.use_special_attack("MULTI_ROBOT"));
    CHECK(bot.has_effect(efftype_id("targeted")));
    CHECK(bot.ammo.at(itype_id("556")) == rounds);

    bot.set_special_attack_cooldown("MULTI_ROBOT", 0);
    bot.clear_special_attack_budget();
    REQUIRE(bot.use_special_attack("MULTI_ROBOT"));
    CHECK(bot.ammo.at(itype_id("556")) < rounds);
}

/// Of two equal targets a friendly robot shoots one, and it never needs to warn it.
TEST_CASE("a Lua friendly robot fires at monsters at once", "[monster][lua][mattack]") {
    auto& bot = spawn_native_attacker(
        {.attack = "MULTI_ROBOT", .type = "mon_test_gun_robot", .distance = 3, .friendly = -1});
    spawn_test_monster("mon_zombie_hulk", bot.bub_pos() + tripoint_rel_ms(6, 2, 0));
    spawn_test_monster("mon_zombie_hulk", bot.bub_pos() + tripoint_rel_ms(6, -2, 0));
    const auto rounds = bot.ammo.at(itype_id("556"));
    REQUIRE(bot.use_special_attack("MULTI_ROBOT"));
    CHECK(bot.ammo.at(itype_id("556")) < rounds);
    CHECK_FALSE(bot.has_effect(efftype_id("targeted")));
}

/// Without a target or without its weapon, the attack does not happen and stays ready.
TEST_CASE("a Lua tazer needs a target and a weapon", "[monster][lua][mattack]") {
    auto& guard = spawn_native_attacker({.attack = "TAZER", .type = "mon_test_tazer_guard"});
    SECTION("disarmed") {
        guard.add_effect(efftype_id("monster_disarmed"), 1_hours);
        CHECK_FALSE(guard.use_special_attack("TAZER"));
    }
    SECTION("the target is gone") {
        g->place_player(get_avatar().bub_pos() + tripoint_rel_ms(-10, 0, 0));
        CHECK_FALSE(guard.use_special_attack("TAZER"));
    }
    SECTION("armed and next to the avatar") {
        const auto moves = guard.get_moves();
        CHECK(guard.use_special_attack("TAZER"));
        CHECK(guard.get_moves() == moves - 200);
    }
}

/// A suspect in handcuffs is ignored.
TEST_CASE("a Lua eyebot reports the avatar unless they are arrested", "[monster][lua][mattack]") {
    auto& bot = spawn_native_attacker(
        {.attack = "PHOTOGRAPH", .type = "mon_eyebot", .distance = 4});
    auto& you = get_avatar();
    g->timed_events = timed_event_manager{};
    SECTION("stranger") {
        CHECK(bot.use_special_attack("PHOTOGRAPH"));
        CHECK(g->timed_events.queued(TIMED_EVENT_ROBOT_ATTACK));
        // It cannot call for backup again right away.
        bot.set_special_attack_cooldown("PHOTOGRAPH", 0);
        bot.clear_special_attack_budget();
        CHECK_FALSE(bot.use_special_attack("PHOTOGRAPH"));
    }
    SECTION("handcuffs") {
        you.set_primary_weapon(item::spawn("e_handcuffs"));
        CHECK_FALSE(bot.use_special_attack("PHOTOGRAPH"));
        CHECK_FALSE(g->timed_events.queued(TIMED_EVENT_ROBOT_ATTACK));
    }
    g->timed_events = timed_event_manager{};
}

/// A blob that shrinks must not regain the speed of its new type, or blobs multiply without end.
TEST_CASE("a Lua blob keeps its speed when it changes size", "[monster][lua][mattack]") {
    auto& blob = spawn_native_attacker({.attack = "FORMBLOB", .type = "mon_blob", .distance = 5});
    blob.set_speed_base(54);
    auto& small = spawn_test_monster("mon_blob_small", blob.bub_pos() + tripoint_rel_ms(1, 0, 0));
    small.set_speed_base(57);
    REQUIRE(blob.use_special_attack("FORMBLOB"));
    CHECK(blob.type->id == mtype_id("mon_blob_small"));
    CHECK(blob.get_speed_base() == 49);
    CHECK(small.type->id == mtype_id("mon_blob"));
    CHECK(small.get_speed_base() == 62);
    CHECK(blob.get_moves() == 0);
}

/// The avatar who declines the offer of the tower keeps their traits.
TEST_CASE("a Lua fungal tower asks before it changes the avatar", "[monster][lua][mattack]") {
    auto& tower = spawn_native_attacker(
        {.attack = "FUNGUS_FORTIFY", .type = "mon_test_fungal_tower", .distance = 2});
    auto& you = get_avatar();
    you.set_mutation(trait_id("MARLOSS"));
    you.set_mutation(trait_id("MARLOSS_BLUE"));
    REQUIRE(tower.use_special_attack("FUNGUS_FORTIFY"));
    CHECK(you.has_trait(trait_id("MARLOSS")));
    CHECK_FALSE(you.has_trait(trait_id("THRESH_MARLOSS")));
}

/// A hedgerow lets an avatar pass whom the Mycus awaits. It leaves nothing behind.
TEST_CASE("a Lua hedgerow vanishes for an awaited avatar", "[monster][lua][mattack]") {
    auto& hedge = spawn_native_attacker(
        {.attack = "FUNGUS_BRISTLE", .type = "mon_test_fungal_hedgerow"});
    const auto keep = g->shared_from(hedge);
    auto& you = get_avatar();
    you.set_mutation(trait_id("MARLOSS"));
    you.set_mutation(trait_id("MARLOSS_BLUE"));
    REQUIRE(hedge.use_special_attack("FUNGUS_BRISTLE"));
    CHECK(hedge.is_dead());
    CHECK(hedge.no_corpse_quiet);
}

/// Artifacts make plants grow with a monster of no type, which no attack list names.
TEST_CASE("plants grow around a monster of no type", "[monster][lua][mattack]") {
    clear_all_state();
    auto& here = get_map();
    const auto center = get_avatar().bub_pos();
    for (const auto& p : here.points_in_radius(center, 3)) { here.ter_set(p, ter_id("t_dirt")); }
    auto artifact = monster(mtype_id::NULL_ID(), center);
    CHECK(MonsterGenerator::generator().run_attack("GROWPLANTS", artifact));
    auto grown = 0;
    for (const auto& p : here.points_in_radius(center, 3)) {
        grown += here.ter(p) != ter_id("t_dirt");
    }
    CHECK(grown > 0);
    CHECK_THAT(capture_debugmsg_during([&]() {
                   CHECK_FALSE(MonsterGenerator::generator().run_attack("no_such", artifact));
               }),
               Catch::Contains("no_such"));
}

/// A typo in an options table fails instead of being ignored.
TEST_CASE("bindings for monster attacks refuse unknown options", "[lua][mattack]") {
    clear_all_state();
    auto& lua = DynamicDataLoader::get_instance().lua->lua;
    const auto run = [&](const std::string_view script) -> std::string {
        const auto result = lua.safe_script(script, sol::script_pass_on_error);
        return result.valid() ? std::string{} : result.get<sol::error>().what();
    };
    CHECK_THAT(run(R"(gapi.get_avatar():add_msg({ player = "a", npv = "b" }))"),
               Catch::Contains("Creature:add_msg: unknown option 'npv'"));
    CHECK_THAT(run("local p = gapi.get_avatar():get_pos_ms() "
                   "gapi.get_map():route({ from = p, to = p, max_dist = 1, max_len = 2 })"),
               Catch::Contains("Map:route: unknown option 'max_len'"));
    CHECK_THAT(run("local p = gapi.get_avatar():get_pos_ms() "
                   "gapi.get_map():clear_path({ from = p, to = p, reach = 2 })"),
               Catch::Contains("Map:clear_path: unknown option 'reach'"));
}
