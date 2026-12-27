#include "avatar.h"
#include "cata_utility.h"
#include "catch/catch.hpp"
#include "coordinates.h"
#include "item.h"
#include "map_helpers.h"
#include "math/rng_scope.h"
#include "monattack.h"
#include "monster.h"
#include "monstergenerator.h"
#include "mtype.h"
#include "player_helpers.h"
#include "state_helpers.h"
#include "type_id.h"
#include "units.h"

/// NONE succeeds even without moves. Give it a live target so an unintended attack is visible.
TEST_CASE("NONE leaves the attacker and its target alone", "[mcp][lua_mattack][smash]") {
    clear_all_state();
    const auto cleanup = on_out_of_scope([] { clear_all_state(); });
    auto& you = get_avatar();
    const auto pos = you.bub_pos();
    auto& hulk = spawn_test_monster("mon_zombie_hulk", pos + point_east);
    hulk.set_dest(pos);
    const auto moves = GENERATE(0, 100);
    hulk.set_moves(moves);
    const auto avatar_hp = you.get_hp();
    const auto avatar_moves = you.get_moves();
    const auto dodges = you.dodges_left;
    const auto hulk_hp = hulk.get_hp();

    REQUIRE(MonsterGenerator::generator().run_attack("NONE", hulk));
    CHECK(hulk.get_moves() == moves);
    CHECK(hulk.get_hp() == hulk_hp);
    CHECK(hulk.bub_pos() == pos + point_east);
    CHECK(hulk.move_target() == pos);
    CHECK(you.bub_pos() == pos);
    CHECK(you.get_hp() == avatar_hp);
    CHECK(you.get_moves() == avatar_moves);
    CHECK(you.dodges_left == dodges);
}

/// A refused swing is free. An ordinary dodge spends one dodge, while a bionic dodge uses power.
TEST_CASE("SMASH charges for a swing even when dodged", "[mcp][lua_mattack][smash]") {
    clear_all_state();
    const auto cleanup = on_out_of_scope([] { clear_all_state(); });
    auto& you = get_avatar();
    const auto pos = you.bub_pos();
    auto& hulk = spawn_test_monster("mon_zombie_hulk", pos + point_east);
    hulk.set_dest(pos);
    hulk.set_moves(100);
    const auto smash = [&] {
        const auto rolls = rng_scope(424242);
        return MonsterGenerator::generator().run_attack("SMASH", hulk);
    };

    SECTION("no moves") {
        hulk.set_moves(0);
        CHECK_FALSE(smash());
        CHECK(hulk.get_moves() == 0);
    }
    SECTION("empty destination") {
        hulk.set_dest(hulk.bub_pos() + point_east);
        CHECK_FALSE(smash());
        CHECK(hulk.get_moves() == 100);
    }
    SECTION("out of reach") {
        auto& target = spawn_test_monster("mon_test_attackmon", pos + point_west);
        hulk.set_dest(target.bub_pos());
        REQUIRE(hulk.attack_target() == &target);
        CHECK_FALSE(smash());
        CHECK(hulk.get_moves() == 100);
    }
    SECTION("immobile target") {
        auto& target = spawn_test_monster("mon_test_searchlight", hulk.bub_pos() + point_east);
        hulk.set_dest(target.bub_pos());
        REQUIRE(hulk.attack_target() == &target);
        CHECK_FALSE(smash());
        CHECK(hulk.get_moves() == 100);
    }
    SECTION("dodge") {
        const auto bionic = GENERATE(false, true);
        CAPTURE(bionic);
        if (bionic) {
            you.set_max_power_level(100_kJ);
            you.set_power_level(100_kJ);
            give_and_activate_bionic(you, bionic_id("bio_uncanny_dodge"));
        }
        const auto power = you.get_power_level();
        const auto hp = you.get_hp();
        // Activating the bionic resets bonuses.
        you.set_dodge_bonus(100);
        you.dodges_left = 1;
        REQUIRE(smash());
        CHECK(hulk.get_moves() == -300);
        CHECK(you.bub_pos() == pos);
        CHECK(you.get_hp() == hp);
        CHECK(you.dodges_left == (bionic ? 1 : 0));
        if (bionic) { CHECK(you.get_power_level() < power); }
    }
}

/// With the avatar to the west, fling the selected monster east. A second monster in its
/// path should take damage and stop it short of the range set by the hulk's melee dice.
TEST_CASE("SMASH flings only the selected target", "[mcp][lua_mattack][smash]") {
    clear_all_state();
    const auto cleanup = on_out_of_scope([] { clear_all_state(); });
    const auto avatar_pos = get_avatar().bub_pos();
    auto& hulk = spawn_test_monster("mon_zombie_hulk", avatar_pos + point_east);
    const auto start = hulk.bub_pos() + point_east;
    auto& target = spawn_test_monster("mon_test_attackmon", start);
    hulk.set_dest(start);
    hulk.set_moves(100);
    REQUIRE(hulk.attack_target() == &target);
    const auto collision = GENERATE(false, true);
    auto* const blocker =
        collision ? &spawn_test_monster("debug_mon", start + point_rel_ms(3, 0)) : nullptr;
    const auto hp = blocker ? blocker->get_hp() : 0;
    const auto rolls = rng_scope(424242);
    REQUIRE(MonsterGenerator::generator().run_attack("SMASH", hulk));
    CHECK(hulk.get_moves() == -300);
    CHECK(get_avatar().bub_pos() == avatar_pos);
    if (blocker) {
        CHECK(blocker->get_hp() < hp);
        CHECK(target.bub_pos() == start + point_rel_ms(2, 0));
    } else {
        const auto distance = hulk.type->melee_dice * hulk.type->melee_sides * 3 / 10;
        CHECK(target.bub_pos() == start + point_rel_ms(distance, 0));
    }
}

/// The rider chooses the target. Only a reachable one changes the mech's goal and drains power.
TEST_CASE("a mounted mech directs SMASH at the rider's target", "[mcp][lua_mattack][smash]") {
    clear_all_state();
    const auto cleanup = on_out_of_scope([] { clear_all_state(); });
    auto& you = get_avatar();
    auto& mech = spawn_test_monster("mon_test_mech_lifter", you.bub_pos() + point_east);
    mech.friendly = -1;
    mech.set_battery_item(item::spawn(mech.type->mech_battery));
    REQUIRE(mech.get_battery_item() != nullptr);
    auto& battery = *mech.get_battery_item();
    battery.ammo_set(itype_id("battery"), 100);
    you.mount_creature(mech);
    REQUIRE(you.is_mounted());
    mech.set_moves(100);
    mech.unset_dest();
    const auto start = mech.bub_pos() + point_east;
    auto& target = spawn_test_monster("mon_test_attackmon", start);
    auto& distant = spawn_test_monster("mon_test_zombie", mech.bub_pos() + point_rel_ms(0, 2));
    mattack::smash_specific(&mech, &distant);
    CHECK(mech.move_target() == mech.bub_pos());
    CHECK(mech.get_moves() == 100);
    CHECK(battery.ammo_remaining() == 100);

    const auto rolls = rng_scope(424242);
    mattack::smash_specific(&mech, &target);
    CHECK(mech.move_target() == start);
    CHECK(mech.get_moves() == -300);
    CHECK(battery.ammo_remaining() == 95);
    CHECK(target.bub_pos().x() > start.x());
}
