#include "avatar.h"
#include "cata_utility.h"
#include "catch/catch.hpp"
#include "item.h"
#include "map_helpers.h"
#include "monster.h"
#include "monstergenerator.h"
#include "player_activity.h"
#include "state_helpers.h"
#include "type_id.h"

/// At close range a weak target loses the actual steel weapon and stops reloading.
/// An irremovable weapon still spends the attack cooldown, but costs the attacker no moves.
TEST_CASE(
    "a magnetic pull respects the weapon and interrupts reloading", "[lua_mattack][lua_pull]") {
    clear_all_state();
    const auto cleanup = on_out_of_scope([] { clear_all_state(); });
    auto& you = get_avatar();
    const auto fixed = GENERATE(false, true);
    you.str_cur = 4;
    you.wield(item::spawn(fixed ? "test_no_unwield" : "test_pipe"));
    auto* weapon = &you.primary_weapon();
    REQUIRE_FALSE(weapon->is_null());
    you.assign_activity(activity_id("ACT_RELOAD"), 100);
    auto& mon = spawn_test_monster("mon_test_attackmon", you.bub_pos() + point_east);
    mon.set_goal(you.bub_pos());
    mon.set_moves(200);
    REQUIRE(mon.attack_target() == &you);
    REQUIRE(MonsterGenerator::generator().run_attack("PULL_METAL_WEAPON", mon));
    CHECK(mon.get_moves() == (fixed ? 200 : 50));
    CHECK(you.has_activity(activity_id("ACT_RELOAD")) == fixed);
    CHECK(you.primary_weapon().is_null() != fixed);
    if (!fixed) {
        REQUIRE_FALSE(mon.get_items().empty());
        CHECK(mon.get_items().back() == weapon);
    }
}
