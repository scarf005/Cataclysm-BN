#include "avatar.h"
#include "calendar.h"
#include "cata_utility.h"
#include "catalua/catalua_icallback_actor.h"
#include "catalua/catalua_impl.h"
#include "catalua/lua_attack_conditions.h"
#include "catalua/lua_tiles.h"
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
#include "mtype.h"
#include "state_helpers.h"
#include "timed_event.h"
#include "type_id.h"

#include <algorithm>
#include <functional>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>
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

/// A tireless monster that sees the avatar, at this distance east of them.
auto spawn_striker(const int distance, const std::string& type = "mon_test_lua_attacker")
    -> monster& {
    clear_all_state();
    clear_map();
    auto& mon = spawn_test_monster(type, get_avatar().bub_pos() + tripoint_rel_ms(distance, 0, 0));
    mon.set_dest(get_avatar().bub_pos());
    mon.set_moves(1000);
    return mon;
}

auto run_attack(const std::string& attack, monster& mon) -> bool {
    return MonsterGenerator::generator().run_attack(attack, mon);
}

auto count_fields(const tripoint_bub_ms& center, const int radius, const std::string& field)
    -> int {
    auto& here = get_map();
    const auto tiles = here.points_in_radius(center, radius);
    return std::ranges::count_if(tiles, [&](const tripoint_bub_ms& p) -> bool {
        return here.get_field_intensity(p, field_type_id(field)) > 0;
    });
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
        return cata::
            any_met_by(cata::read_attack_conditions("test", lua.script("return " + when)), mon);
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

    // Of a list, one is enough.
    CHECK(met("{ { friendly = false }, { with_effect = 'downed' } }"));
    CHECK_FALSE(met("{ { friendly = false }, { without_effect = 'downed' } }"));

    // One in two comes up about half of the time.
    const auto half = cata::read_attack_conditions("test", lua.script("return { one_in = 2 }"));
    auto count = 0;
    for (auto i = 0; i < 1000; ++i) { count += cata::any_met_by(half, mon); }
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
    CHECK_THROWS_WITH(read("{ attack = function() end, when = { {}, can_act = true } }"),
                      Catch::Contains("must hold only tables"));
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

/// Each of these spends moves even if the avatar dodges. None reaches over a tile.
TEST_CASE("Lua strikes need a target next to the monster", "[monster][lua][mattack]") {
    const auto attack =
        GENERATE(as<std::string>{}, "ACID_BARF", "EVOLVE_KILL_STRIKE", "BIO_OP_BIOJUTSU",
                 "BIO_OP_TAKEDOWN", "BIO_OP_IMPALE");
    CAPTURE(attack);
    SECTION("adjacent") {
        auto& mon = spawn_striker(1);
        CHECK(run_attack(attack, mon));
        CHECK(mon.get_moves() < 1000);
    }
    SECTION("too far away") {
        auto& mon = spawn_striker(2);
        CHECK_FALSE(run_attack(attack, mon));
        CHECK(mon.get_moves() == 1000);
    }
    SECTION("the target is gone") {
        auto& mon = spawn_striker(1);
        g->place_player(get_avatar().bub_pos() + tripoint_rel_ms(-20, 0, 0));
        CHECK_FALSE(run_attack(attack, mon));
        CHECK(mon.get_moves() == 1000);
    }
}

/// The attacks are those of the test monster.
TEST_CASE("Lua strikes hurt the avatar", "[monster][lua][mattack]") {
    const auto attacks = mtype_id("mon_test_striker")->special_attacks_names;
    REQUIRE(attacks.size() == 4);
    for (const auto& attack : attacks) {
        CAPTURE(attack);
        auto& mon = spawn_striker(1);
        auto& you = get_avatar();
        const auto healthy = you.get_hp();
        for (auto i = 0; i < 100 && you.get_hp() == healthy; ++i) {
            mon.set_moves(1000);
            mon.remove_effect(efftype_id("stunned"));
            run_attack(attack, mon);
        }
        CHECK(you.get_hp() < healthy);
    }
}

/// One can see through glass, but a stretched limb does not pass it.
TEST_CASE("glass stops a stretched Lua attack", "[monster][lua][mattack]") {
    const auto attack = GENERATE(as<std::string>{}, "STRETCH_ATTACK", "STRETCH_BITE");
    CAPTURE(attack);
    auto& mon = spawn_striker(2);
    auto& you = get_avatar();
    get_map().ter_set(you.bub_pos() + tripoint_rel_ms(1, 0, 0), ter_id("t_wall_glass"));
    const auto healthy = you.get_hp();
    CHECK(run_attack(attack, mon));
    CHECK(you.get_hp() == healthy);
    CHECK(mon.has_effect(efftype_id("stunned")) == (attack == "STRETCH_BITE"));
}

TEST_CASE("a Lua disarm takes only a weapon that can be dropped", "[monster][lua][mattack]") {
    auto& mon = spawn_striker(1, "mon_test_lua_grabber");
    auto& you = get_avatar();
    const auto try_often = [&]() {
        for (auto i = 0; i < 200 && you.is_armed(); ++i) {
            mon.set_moves(1000);
            CHECK(run_attack("BIO_OP_DISARM", mon));
        }
    };
    CHECK_FALSE(run_attack("BIO_OP_DISARM", mon));
    you.set_primary_weapon(item::spawn("test_rock"));
    SECTION("free") {
        try_often();
        CHECK_FALSE(you.is_armed());
    }
    SECTION("fixed") {
        you.primary_weapon().set_flag(flag_id("NO_UNWIELD"));
        try_often();
        CHECK(you.is_armed());
    }
}

TEST_CASE("a Lua boomer sprays bile up to its target", "[monster][lua][mattack]") {
    const auto attack = GENERATE(as<std::string>{}, "BOOMER", "BOOMER_GLOW");
    CAPTURE(attack);
    SECTION("in range") {
        auto& mon = spawn_striker(3);
        CHECK(run_attack(attack, mon));
        CHECK(mon.get_moves() == 750);
        CHECK(count_fields(mon.bub_pos(), 3, "fd_bile") == 3);
    }
    SECTION("too far away") {
        auto& mon = spawn_striker(4);
        CHECK_FALSE(run_attack(attack, mon));
        CHECK(count_fields(mon.bub_pos(), 4, "fd_bile") == 0);
    }
}

TEST_CASE("Lua shots leave their fields", "[monster][lua][mattack]") {
    auto& mon = spawn_striker(4);
    const auto you_at = get_avatar().bub_pos();
    SECTION("acid") {
        CHECK(run_attack("ACID", mon));
        CHECK(mon.get_moves() == 700);
        CHECK(count_fields(you_at, 15, "fd_acid") > 0);
    }
    SECTION("electricity") {
        CHECK(run_attack("SHOCKSTORM", mon));
        CHECK(count_fields(you_at, 4, "fd_electricity") > 0);
    }
    SECTION("fire") {
        CHECK(run_attack("FLAMETHROWER", mon));
        CHECK(count_fields(you_at, 4, "fd_fire") > 0);
        mon.friendly = -1;
        CHECK_FALSE(run_attack("FLAMETHROWER", mon));
    }
}

/// It counts as done without a target too, unlike the storm itself.
TEST_CASE("a Lua shocking reveal always counts as done", "[monster][lua][mattack]") {
    auto& mon = spawn_striker(4);
    g->place_player(get_avatar().bub_pos() + tripoint_rel_ms(-30, 0, 0));
    CHECK_FALSE(run_attack("SHOCKSTORM", mon));
    CHECK(run_attack("SHOCKING_REVEAL", mon));
    CHECK(mon.get_moves() == 1000);
    CHECK(count_fields(mon.bub_pos(), 6, "fd_electricity") == 0);
}

TEST_CASE("a Lua dart poisons whom it wounds", "[monster][lua][mattack]") {
    auto& mon = spawn_striker(3);
    auto& you = get_avatar();
    const auto poison = efftype_id("paralyzepoison");
    for (auto i = 0; i < 200 && !you.has_effect(poison); ++i) { run_attack("PARA_STING", mon); }
    CHECK(you.has_effect(poison));
}

TEST_CASE("a Lua parrot wails while it shrieks", "[monster][lua][mattack][sound]") {
    auto& mon = spawn_striker(3);
    mon.add_effect(efftype_id("shrieking"), 1_hours);
    CHECK_FALSE(run_attack("PARROT", mon));
    CHECK(mon.get_moves() == 960);
}

TEST_CASE("a Lua riotbot only arrests those who agree", "[monster][lua][mattack]") {
    auto& bot = spawn_native_attacker({.attack = "RIOTBOT", .type = "mon_test_riotbot"});
    auto& you = get_avatar();
    SECTION("the avatar wears handcuffs already") {
        you.set_primary_weapon(item::spawn("e_handcuffs"));
        CHECK(run_attack("RIOTBOT", bot));
        CHECK(bot.anger == 0);
    }
    SECTION("the bot gets angry first") {
        bot.anger = 10;
        CHECK(run_attack("RIOTBOT", bot));
        CHECK(bot.anger == 10 + bot.type->agro / 20);
    }
    SECTION("the menu gives no answer, as in tests") {
        const auto message = capture_debugmsg_during([&]() {
            for (auto i = 0; i < 100; ++i) {
                bot.anger = 100;
                CHECK(run_attack("RIOTBOT", bot));
            }
        });
        CHECK_THAT(message, Catch::Contains("Tried to open UI in test mode"));
        CHECK_FALSE(you.is_armed());
        CHECK(count_fields(bot.bub_pos(), 2, "fd_tear_gas") == 0);
    }
}

/// Of two equal plants the first becomes the queen, and the other then stays as it is.
TEST_CASE("a Lua leech plant becomes the queen if there is none", "[monster][lua][mattack]") {
    clear_all_state();
    const auto pos = get_avatar().bub_pos() + tripoint_rel_ms(10, 0, 0);
    auto& first = spawn_test_monster("mon_test_leech_plant", pos);
    auto& second = spawn_test_monster("mon_test_leech_plant", pos + tripoint_rel_ms(5, 0, 0));
    CHECK(run_attack("MON_LEECH_EVOLUTION", first));
    CHECK(first.has_flag(MF_QUEEN));
    CHECK(run_attack("MON_LEECH_EVOLUTION", second));
    CHECK_FALSE(second.has_flag(MF_QUEEN));
}

TEST_CASE("a Lua egg pod dies when it hatches, a queen does not", "[monster][lua][mattack]") {
    clear_all_state();
    clear_map();
    const auto pos = get_avatar().bub_pos() + tripoint_rel_ms(10, 0, 0);
    SECTION("queen") {
        auto& queen = spawn_test_monster("mon_test_leech_queen", pos);
        CHECK(run_attack("LEECH_SPAWNER", queen));
        CHECK(queen.get_hp() > 0);
        CHECK(g->num_creatures() > 2);
    }
    SECTION("pod without a target") {
        auto& pod = spawn_test_monster("mon_test_leech_plant", pos);
        pod.friendly = -1;
        CHECK_FALSE(run_attack("LEECH_SPAWNER", pod));
        CHECK(pod.get_hp() > 0);
    }
}

TEST_CASE("a Lua trumpet raises one to five skeletons", "[monster][lua][mattack]") {
    auto& mon = spawn_striker(3);
    const auto before = g->num_creatures();
    CHECK(run_attack("DOOT", mon));
    CHECK(g->num_creatures() > before);
    CHECK(g->num_creatures() <= before + 5);
}

TEST_CASE("Map:spread_field fills only what one can walk to", "[lua][mattack]") {
    clear_all_state();
    clear_map();
    auto& here = get_map();
    const auto center = get_avatar().bub_pos() + tripoint_rel_ms(10, 0, 0);
    for (auto y = -3; y <= 3; ++y) {
        here.ter_set(center + tripoint_rel_ms(1, y, 0), ter_id("t_wall"));
    }
    auto& lua = DynamicDataLoader::get_instance().lua->lua;
    const auto spread = [&](const std::string& extra) {
        const auto run =
            lua.script("return function(pos) gapi.get_map():spread_field({ pos = pos, radius = 2, "
                       "field = FieldTypeId.new('fd_tear_gas'):int_id(), min = 1, max = 3"
                       + extra + " }) end")
                .get<sol::protected_function>();
        return sol::protected_function_result(run(center));
    };
    REQUIRE(spread(", walkable_within = 3").valid());
    CHECK(count_fields(center, 2, "fd_tear_gas") == 15);
    REQUIRE(spread("").valid());
    CHECK(count_fields(center, 2, "fd_tear_gas") == 25);
    const auto mistake = spread(", raduis = 3");
    REQUIRE_FALSE(mistake.valid());
    CHECK_THAT(mistake.get<sol::error>().what(),
               Catch::Contains("Map:spread_field: unknown option 'raduis'"));
}

TEST_CASE("Lua gets monsters by friendliness, flags and number", "[monster][lua][mattack]") {
    clear_all_state();
    const auto pos = get_avatar().bub_pos() + tripoint_rel_ms(10, 0, 0);
    auto& queen = spawn_test_monster("mon_test_leech_queen", pos);
    auto& pet_queen = spawn_test_monster("mon_test_leech_queen", pos + tripoint_rel_ms(3, 0, 0));
    auto& pet_plant = spawn_test_monster("mon_test_leech_plant", pos + tripoint_rel_ms(6, 0, 0));
    pet_queen.friendly = -1;
    pet_plant.friendly = -1;
    auto& lua = DynamicDataLoader::get_instance().lua->lua;
    const auto find = [&](const std::string& filters) -> std::vector<monster*> {
        return lua.script("return gapi.get_monsters_if(" + filters + ")")
            .get<std::vector<monster*>>();
    };
    CHECK(find("{ friendly = true, flags = { MonsterFlag.QUEEN } }") == std::vector{&pet_queen});
    CHECK(find("{ friendly = false }") == std::vector{&queen});
    CHECK(find("{ friendly = true }").size() == 2);
    CHECK(find("{ friendly = true, limit = 1 }").size() == 1);
    CHECK(find("{ limit = 2 }").size() == 2);
    CHECK(find("{ limit = 3 }").size() == 3);
    CHECK(find("{ limit = 0 }").empty());
}

namespace {
/// A monster in the open, away from the avatar and without a target.
auto spawn_apart(const std::string& type) -> monster& {
    clear_all_state();
    clear_map();
    return spawn_test_monster(type, get_avatar().bub_pos() + tripoint_rel_ms(20, 0, 0));
}

auto count_monsters(const std::string& type) -> int {
    return std::ranges::count_if(g->all_monsters(), [&](const monster& mon) -> bool {
        return !mon.is_dead() && mon.type->id == mtype_id(type);
    });
}

const auto grabbed = efftype_id("grabbed");
const auto grabbing = efftype_id("grabbing");
} // namespace

TEST_CASE("a Lua grab holds only a target next to the monster", "[monster][lua][mattack]") {
    SECTION("next to it") {
        auto& mon = spawn_striker(1);
        auto& you = get_avatar();
        for (auto i = 0; i < 200 && !you.has_effect(grabbed); ++i) { run_attack("GRAB", mon); }
        CHECK(you.has_effect(grabbed));
        CHECK(mon.has_effect(grabbing));
        CHECK_FALSE(run_attack("GRAB", mon));
    }
    SECTION("too far away") {
        auto& mon = spawn_striker(2);
        CHECK_FALSE(run_attack("GRAB", mon));
        CHECK_FALSE(get_avatar().has_effect(grabbed));
    }
    SECTION("without a target") {
        auto& mon = spawn_striker(1);
        mon.unset_dest();
        CHECK_FALSE(run_attack("GRAB", mon));
        CHECK_FALSE(run_attack("GRAB_DRAG", mon));
        CHECK_FALSE(run_attack("RANGED_PULL", mon));
        CHECK_FALSE(run_attack("SUICIDE", mon));
    }
}

TEST_CASE(
    "Lua arms pull a target close unless something is in the way", "[monster][lua][mattack]") {
    auto& mon = spawn_striker(3);
    auto& you = get_avatar();
    const auto start = you.bub_pos();
    SECTION("free way") {
        for (auto i = 0; i < 200 && !you.has_effect(grabbed); ++i) {
            run_attack("RANGED_PULL", mon);
        }
        CHECK(you.has_effect(grabbed));
        CHECK(you.bub_pos() != start);
        CHECK_FALSE(run_attack("RANGED_PULL", mon));
    }
    SECTION("a creature between them") {
        spawn_test_monster("mon_test_striker", start + tripoint_rel_ms(1, 0, 0));
        spawn_test_monster("mon_test_striker", start + tripoint_rel_ms(2, 0, 0));
        CHECK_FALSE(run_attack("RANGED_PULL", mon));
        CHECK(you.bub_pos() == start);
    }
}

TEST_CASE("a Lua dragger takes its victim along", "[monster][lua][mattack]") {
    clear_all_state();
    clear_map();
    auto& you = get_avatar();
    const auto start = you.bub_pos();
    auto& mon = spawn_test_monster("mon_test_dragger", start + tripoint_rel_ms(1, 0, 0));
    const auto cleanup = on_out_of_scope([]() { clear_all_state(); });
    const auto drag_until_moved = [&]() -> void {
        for (auto i = 0; i < 300 && you.bub_pos() == start; ++i) {
            mon.set_dest(you.bub_pos());
            mon.remove_effect(grabbing);
            mon.set_moves(1000);
            you.set_all_parts_hp_to_max();
            run_attack("GRAB_DRAG", mon);
        }
    };
    // The monster rolls 4d3 against the stability of its victim.
    SECTION("a weak victim") {
        you.str_max = 1;
        you.dex_max = 1;
        you.per_max = 1;
        you.reset_stats();
        REQUIRE(you.stability_roll() < 4);
        drag_until_moved();
        CHECK(you.bub_pos() == start + tripoint_rel_ms(1, 0, 0));
        CHECK(mon.bub_pos() == start + tripoint_rel_ms(2, 0, 0));
    }
    SECTION("a victim who stands too firmly") {
        REQUIRE(you.stability_roll() > 12);
        drag_until_moved();
        CHECK(you.bub_pos() == start);
        CHECK(mon.bub_pos() == start + tripoint_rel_ms(1, 0, 0));
        CHECK(you.has_effect(efftype_id("grabbed")));
    }
}

TEST_CASE("a Lua nurse robot calms down without a patient", "[monster][lua][mattack]") {
    auto& bot = spawn_apart("mon_test_nursebot");
    bot.anger = 50;
    CHECK_FALSE(run_attack("OPERATE", bot));
    CHECK(bot.anger == 0);
}

TEST_CASE("Map:fungalize spreads through the air only where it is open", "[lua][mattack][fungus]") {
    clear_all_state();
    clear_map();
    auto& here = get_map();
    const auto center = get_avatar().bub_pos() + tripoint_rel_ms(20, 0, 0);
    const auto wall = ter_id("t_wall");
    const auto count_fungus = [&]() -> int {
        const auto tiles = here.points_in_radius(center, 2);
        return std::ranges::count_if(tiles, [&](const tripoint_bub_ms& p) -> bool {
            return here.has_flag_ter("FUNGUS", p);
        });
    };
    auto& lua = DynamicDataLoader::get_instance().lua->lua;
    const auto run =
        lua.script("return function(pos) gapi.get_map():fungalize({ pos = pos, radius = 2, "
                   "airborne = true }) end")
            .get<sol::protected_function>();
    SECTION("behind walls") {
        for (const auto& p : here.points_in_radius(center, 1)) {
            if (p != center) { here.ter_set(p, wall); }
        }
        for (auto i = 0; i < 50; ++i) { REQUIRE(run(center).valid()); }
        CHECK(count_fungus() == 0);
    }
    SECTION("in the open") {
        // Fungus from an earlier puff may grow back over the center, so each puff gets clean
        // ground.
        auto grown = 0;
        for (auto i = 0; i < 50; ++i) {
            for (const auto& p : here.points_in_radius(center, 2)) { here.ter_set(p, t_dirt); }
            REQUIRE(run(center).valid());
            CHECK_FALSE(here.has_flag_ter("FUNGUS", center));
            grown += count_fungus();
        }
        CHECK(grown > 0);
    }
}

TEST_CASE("a Lua spore bursts on plain ground", "[monster][lua][mattack][fungus]") {
    auto& spore = spawn_apart("mon_test_spore");
    CHECK(run_attack("PLANT", spore));
    CHECK(spore.get_hp() == 0);
}

TEST_CASE("a Lua fungus takes its time to puff", "[monster][lua][mattack][fungus]") {
    const auto attack = GENERATE("FUNGUS", "FUNGUS_ADVANCED", "FUNGUS_CORPORATE");
    CAPTURE(attack);
    auto& mon = spawn_striker(10);
    CHECK(run_attack(attack, mon));
    CHECK(mon.get_moves() == 800);
}

TEST_CASE("a Lua ant queen lays, hatches and feeds", "[monster][lua][mattack]") {
    auto& queen = spawn_apart("mon_test_ant_queen");
    auto& here = get_map();
    const auto egg = itype_id("ant_egg");
    CHECK(run_attack("ANTQUEEN", queen));
    REQUIRE(here.i_at(queen.bub_pos()).size() == 1);

    SECTION("two tiles with eggs hatch one larva each") {
        const auto first = queen.bub_pos() + tripoint_rel_ms(1, 0, 0);
        const auto second = queen.bub_pos() + tripoint_rel_ms(0, 2, 0);
        here.add_item(first, item::spawn(egg));
        here.add_item(first, item::spawn(egg));
        here.add_item(second, item::spawn(egg));
        const auto before = g->num_creatures();
        CHECK(run_attack("ANTQUEEN", queen));
        CHECK(g->num_creatures() == before + 2);
        CHECK(here.i_at(first).size() == 1);
        CHECK(here.i_at(second).empty());
        CHECK(here.i_at(queen.bub_pos()).size() == 1);
    }
    SECTION("only one of two larvae grows") {
        for (const auto y : {-1, 1}) {
            spawn_test_monster("mon_test_ant_larva", queen.bub_pos() + tripoint_rel_ms(0, y, 0));
        }
        CHECK(run_attack("ANTQUEEN", queen));
        CHECK(count_monsters("mon_test_ant_larva") == 1);
    }
}

TEST_CASE("a Lua zombie fuses with one ally of two", "[monster][lua][mattack]") {
    auto& mon = spawn_striker(3);
    const auto pos = mon.bub_pos();
    SECTION("two equal allies") {
        auto& first = spawn_test_monster("mon_test_striker", pos + tripoint_rel_ms(1, 0, 0));
        auto& second = spawn_test_monster("mon_test_striker", pos + tripoint_rel_ms(1, 1, 0));
        first.faction = mon.faction;
        second.faction = mon.faction;
        CHECK(run_attack("ZOMBIE_FUSE", mon));
        CHECK(first.is_dead() != second.is_dead());
        CHECK(mon.has_effect(efftype_id("grown_of_fuse")));
    }
    SECTION("a stranger in the last tile that it looks at") {
        auto& stranger = spawn_test_monster("mon_test_ant_queen", pos + tripoint_rel_ms(1, 1, 0));
        CHECK_FALSE(run_attack("ZOMBIE_FUSE", mon));
        CHECK_FALSE(stranger.is_dead());
    }
}

TEST_CASE("a Lua necromancer charges before it raises a corpse", "[monster][lua][mattack]") {
    const auto raising = efftype_id("raising");
    auto& mon = spawn_apart("mon_test_necromancer");
    auto& here = get_map();
    SECTION("nobody to raise") {
        CHECK_FALSE(run_attack("RESURRECT", mon));
        CHECK(mon.anger == 100);
        CHECK_FALSE(mon.has_effect(raising));
    }
    SECTION("one of two corpses") {
        // No corpse rises while a game is being set up, as in tests.
        const auto restore = on_out_of_scope([was_new = g->new_game]() { g->new_game = was_new; });
        g->new_game = false;
        for (const auto x : {2, 3}) {
            auto corpse = item::make_corpse(mtype_id("mon_test_zombie"), calendar::turn, "");
            corpse->activate();
            here.add_item(mon.bub_pos() + tripoint_rel_ms(x, 0, 0), std::move(corpse));
        }
        mon.set_moves(100);
        CHECK_FALSE(run_attack("RESURRECT", mon));
        CHECK(mon.has_effect(raising));
        CHECK(mon.get_moves() < 0);
        for (auto i = 0; i < 100 && count_monsters("mon_test_zombie") == 0; ++i) {
            mon.set_moves(100);
            run_attack("RESURRECT", mon);
        }
        CHECK(count_monsters("mon_test_zombie") == 1);
        CHECK_FALSE(mon.has_effect(raising));
        CHECK(mon.anger == 5);
        CHECK(mon.get_speed_base() < mon.type->speed);
    }
}

TEST_CASE("a Lua bomb drone lights its bomb near the target", "[monster][lua][mattack]") {
    const auto countdown = efftype_id("countdown");
    const auto kamikaze = std::string("KAMIKAZE");
    auto& drone = spawn_native_attacker({.attack = kamikaze, .type = "mon_test_bomb_drone"});
    SECTION("counts down and goes off") {
        CHECK(run_attack(kamikaze, drone));
        REQUIRE(drone.has_effect(countdown));
        CHECK_FALSE(run_attack(kamikaze, drone));
        CHECK_FALSE(drone.is_dead());
        drone.remove_effect(countdown);
        drone.add_effect(countdown, 1_turns);
        CHECK_FALSE(run_attack(kamikaze, drone));
        CHECK(drone.is_dead());
    }
    SECTION("without a bomb") {
        drone.ammo.clear();
        CHECK(run_attack(kamikaze, drone));
        CHECK_FALSE(drone.special_attack_enabled(kamikaze));
        CHECK_FALSE(drone.has_effect(countdown));
    }
}

TEST_CASE("a Lua drone carrier sends out one hack at a time", "[monster][lua][mattack]") {
    const auto attack = std::string("GRENADIER_ELITE");
    auto& mon = spawn_native_attacker(
        {.attack = attack, .type = "mon_test_drone_carrier", .distance = 5});
    const auto ammo_left = [&]() -> int {
        return std::ranges::fold_left(mon.ammo | std::views::values, 0, std::plus{});
    };
    mon.set_moves(100);
    const auto before = g->num_creatures();
    const auto full = ammo_left();
    SECTION("hostile") {
        CHECK(run_attack(attack, mon));
        CHECK(g->num_creatures() == before + 1);
        CHECK(ammo_left() == full - 1);
        // C-4 and mininukes wait until a quarter of all is gone.
        CHECK(mon.ammo.at(itype_id("bot_mininuke_hack")) == 1);
    }
    SECTION("friendly") {
        mon.friendly = -1;
        CHECK_FALSE(run_attack(attack, mon));
        CHECK(ammo_left() == full);
    }
    SECTION("out of ammo") {
        for (auto& [type, count] : mon.ammo) { count = 0; }
        CHECK(run_attack(attack, mon));
        CHECK(g->num_creatures() == before);
        CHECK_FALSE(mon.special_attack_enabled(attack));
    }
}

TEST_CASE("Lua searchlights have a lamp less when damaged", "[monster][lua][mattack]") {
    auto& mon = spawn_native_attacker(
        {.attack = "SEARCHLIGHT", .type = "mon_test_searchlight", .distance = 5});
    SECTION("whole") {
        CHECK(run_attack("SEARCHLIGHT", mon));
        CHECK(mon.get_items().size() == 3);
    }
    SECTION("damaged") {
        mon.set_hp(mon.get_hp_max() - 1);
        CHECK(run_attack("SEARCHLIGHT", mon));
        CHECK(mon.get_items().size() == 2);
    }
    SECTION("off") {
        run_attack("SEARCHLIGHT", mon);
        clear_fields(mon.bub_pos().z());
        for (auto* const lamp : mon.get_items()) { lamp->set_var("SL_POWER", "OFF"); }
        CHECK(run_attack("SEARCHLIGHT", mon));
        CHECK(count_fields(mon.bub_pos(), 10, "fd_spotlight") == 0);
    }
}

TEST_CASE("a Lua grocery robot leaves when it is no longer paid", "[monster][lua][mattack]") {
    auto& bot = spawn_apart("mon_test_grocerybot");
    const auto pet = efftype_id("pet");
    bot.friendly = -1;
    bot.add_effect(pet, 1_hours);
    SECTION("paid") {
        bot.add_effect(efftype_id("paid"), 1_hours);
        CHECK_FALSE(run_attack("PAID_BOT", bot));
        CHECK(bot.friendly == -1);
    }
    SECTION("not paid") {
        CHECK(run_attack("PAID_BOT", bot));
        CHECK(bot.friendly == 0);
        CHECK_FALSE(bot.has_effect(pet));
    }
}

TEST_CASE("Lua monsters eat what lies next to them", "[monster][lua][mattack]") {
    auto& mon = spawn_striker(10);
    auto& here = get_map();
    const auto near = mon.bub_pos() + tripoint_rel_ms(1, 0, 0);
    const auto far = mon.bub_pos() + tripoint_rel_ms(2, 0, 0);
    here.add_item(near, item::spawn("test_rot_food"));
    here.add_item(near, item::spawn("test_rot_food"));
    here.add_item(far, item::spawn("test_rot_food"));
    CHECK(run_attack("EAT_FOOD", mon));
    CHECK(here.i_at(near).size() == 1);
    CHECK(run_attack("EAT_FOOD", mon));
    CHECK(run_attack("EAT_FOOD", mon));
    CHECK(here.i_at(near).empty());
    CHECK(here.i_at(far).size() == 1);
    CHECK_FALSE(run_attack("ABSORB_MEAT", mon));
}

TEST_CASE("a Lua hound stays where it is without a corner", "[monster][lua][mattack]") {
    auto& mon = spawn_native_attacker(
        {.attack = "TINDALOS_TELEPORT", .type = "mon_test_time_hound", .distance = 8});
    const auto start = mon.bub_pos();
    CHECK(run_attack("TINDALOS_TELEPORT", mon));
    CHECK(mon.bub_pos() == start);
}

TEST_CASE("Lua monsters burst or vanish", "[monster][lua][mattack]") {
    auto& mon = spawn_striker(2);
    SECTION("vanish") {
        const auto pos = mon.bub_pos();
        CHECK(run_attack("DISAPPEAR", mon));
        CHECK(mon.is_dead());
        CHECK(get_map().i_at(pos).empty());
    }
    SECTION("burst") {
        CHECK_FALSE(run_attack("SUICIDE", mon));
        CHECK(mon.is_dead());
    }
}

TEST_CASE("Map:get_cone is the same to both sides in every direction", "[lua][mattack]") {
    clear_all_state();
    auto& lua = DynamicDataLoader::get_instance().lua->lua;
    const auto run =
        lua.script("return function(from, to) return gapi.get_map():get_cone({ from = from, "
                   "to = to, range = 4, half_angle = Angle.from_degrees(20) }) end")
            .get<sol::protected_function>();
    const auto from = tripoint_bub_ms(60, 60, 0);
    const auto step =
        GENERATE(tripoint_rel_ms(3, 0, 0), tripoint_rel_ms(-3, 0, 0), tripoint_rel_ms(0, 3, 0),
                 tripoint_rel_ms(0, -3, 0));
    CAPTURE(step);
    const auto result = run(from, from + step);
    REQUIRE(result.valid());
    const auto cone = cata::read_tiles(result.get<sol::object>());
    CHECK(cone.size() == 8);
    CHECK_FALSE(std::ranges::contains(cone, from));
    CHECK(std::ranges::contains(cone, from + step));
}

TEST_CASE("Map:find_tiles matches every option", "[lua][mattack]") {
    clear_all_state();
    clear_map();
    auto& here = get_map();
    const auto center = get_avatar().bub_pos();
    here.ter_set(center + tripoint_rel_ms(1, 0, 0), ter_id("t_wall"));
    auto& lua = DynamicDataLoader::get_instance().lua->lua;
    const auto run = [&](const std::string& extra) -> sol::protected_function_result {
        // The result of the script leaves the stack before the call puts its own result there.
        const auto find =
            lua.script(
                   "return function(pos) return gapi.get_map():find_tiles({ pos = pos, radius = 1"
                   + extra + " }) end")
                .get<sol::protected_function>();
        return find(center);
    };
    const auto find = [&](const std::string& extra) -> std::vector<tripoint_bub_ms> {
        const auto result = run(extra);
        REQUIRE(result.valid());
        return cata::read_tiles(result.get<sol::object>());
    };
    CHECK(find("").size() == 9);
    // Neither the wall nor the tile of the avatar is free.
    CHECK(find(", empty = true").size() == 7);
    CHECK(find(", terrain = TerId.new('t_wall')").size() == 1);
    CHECK(find(", terrain = TerId.new('t_wall'), empty = true").empty());
    const auto mistake = run(", emtpy = true");
    REQUIRE_FALSE(mistake.valid());
    CHECK_THAT(mistake.get<sol::error>().what(),
               Catch::Contains("Map:find_tiles: unknown option 'emtpy'"));
}

/// A list that `Map:bash_tiles` cannot read once counted as empty, so nothing happened.
TEST_CASE("Map:bash_tiles reads every list of tiles and refuses others", "[lua][mattack]") {
    clear_all_state();
    clear_map();
    auto& here = get_map();
    const auto from = tripoint_bub_ms(60, 60, 0);
    const auto target = from + tripoint_rel_ms(3, 0, 0);
    here.ter_set(target, ter_id("test_t_window"));
    auto& lua = DynamicDataLoader::get_instance().lua->lua;
    const auto bash = [&](const std::string& tiles) -> sol::protected_function_result {
        const auto run =
            lua.script(
                   "return function(from, to) gapi.get_map():bash_tiles({ strength = 100, tiles = "
                   + tiles + " }) end")
                .get<sol::protected_function>();
        return run(from, target);
    };
    SECTION("a list from the engine") {
        REQUIRE(
            bash("gapi.get_map():get_cone({ from = from, to = to, range = 4, "
                 "half_angle = Angle.from_degrees(20) })")
                .valid());
        CHECK(here.ter(target) == ter_id("test_t_window_frame"));
    }
    SECTION("a list of the script") {
        REQUIRE(bash("{ to }").valid());
        CHECK(here.ter(target) == ter_id("test_t_window_frame"));
    }
    SECTION("no list of tiles") {
        const auto tiles = GENERATE("nil", "to", "{ 1 }", "{ Point.new(1, 1) }", "{ pos = to }");
        CAPTURE(tiles);
        const auto result = bash(tiles);
        REQUIRE_FALSE(result.valid());
        CHECK_THAT(result.get<sol::error>().what(),
                   Catch::Contains("expected a list of TripointBubMs"));
        CHECK(here.ter(target) == ter_id("test_t_window"));
    }
}
