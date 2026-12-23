#include "avatar.h"
#include "catch/catch.hpp"
#include "coordinates.h"
#include "debug.h"
#include "map/map.h"
#include "map_helpers.h"
#include "monster.h"
#include "state_helpers.h"
#include "type_id.h"

#include <string>

namespace {
auto spawn_attacker(const std::string& attack) -> monster& {
    clear_all_state();
    auto& mon = spawn_test_monster(
        "mon_test_lua_attacker", get_avatar().bub_pos() + tripoint_rel_ms(2, 0, 0));
    mon.set_dest(get_avatar().bub_pos());
    mon.set_special_attack_cooldown(attack, 0);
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
