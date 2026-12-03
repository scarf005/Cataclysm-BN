#include "../src/map/map.h"
#include "avatar.h"
#include "catch/catch.hpp"
#include "debug.h"
#include "game.h"
#include "map_helpers.h"
#include "monster.h"
#include "rng.h"
#include "state_helpers.h"
#include "type_id.h"

/// Checks that the avatar can climb into a mech that stands over a pit without a debug message.
/// The avatar has empty hands, and a mon_mech_recon stands on t_pit next to the avatar. The
/// avatar climbs in. The mech falls into the pit, and the avatar lands outside the mech.
/// Expected: the avatar is not mounted, holds no weapon, and the game shows no debug message.
/// The test sets a fixed RNG seed, so the mech does not avoid the pit.
/// https://github.com/cataclysmbn/Cataclysm-BN/issues/8123
TEST_CASE("ejects_pilot_without_error_from_mech_over_pit", "[mech]") {
    clear_all_state();
    rng_set_engine_seed(1);
    auto& u = get_avatar();
    const auto pit = u.bub_pos() + tripoint_rel_ms::east();
    auto& mech = spawn_test_monster("mon_mech_recon", pit);
    get_map().ter_set(pit, ter_id("t_pit"));
    REQUIRE_FALSE(u.is_armed());

    const auto debug = capture_debugmsg_during([&]() { u.mount_creature(mech); });
    CHECK(debug.empty());
    CHECK_FALSE(u.is_mounted());
    CHECK_FALSE(u.is_armed());
}

/// Checks that the avatar leaves the mech weapon behind with the mech after a teleport.
/// The avatar climbs into a mon_mech_combat and holds its gatling_mech_laser. Then the test calls
/// place_player_overmap, which the long-range debug teleport uses, with the overmap tile of the
/// avatar. Expected: the avatar is not mounted and holds no weapon.
/// https://github.com/cataclysmbn/Cataclysm-BN/issues/3717
TEST_CASE("drops_mech_weapon_when_pilot_teleports_away", "[mech]") {
    clear_all_state();
    auto& u = get_avatar();
    auto& mech = spawn_test_monster("mon_mech_combat", u.bub_pos() + tripoint_rel_ms::east());
    u.mount_creature(mech);
    REQUIRE(u.primary_weapon().typeId() == itype_id("gatling_mech_laser"));

    g->place_player_overmap(u.abs_omt_pos());
    CHECK_FALSE(u.is_mounted());
    CHECK_FALSE(u.is_armed());
}
