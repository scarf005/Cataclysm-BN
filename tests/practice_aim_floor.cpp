#include "activity_actor_definitions.h"
#include "avatar.h"
#include "catch/catch.hpp"
#include "game.h"
#include "item.h"
#include "player_activity.h"
#include "player_helpers.h"
#include "ranged.h"
#include "state_helpers.h"

#include <memory>

/// Precise practice aim must stop at the sight-dispersion floor, like normal aiming does.
TEST_CASE("practice_precise_aim_respects_sight_floor", "[pr_review_practice_aim_floor]") {
    clear_all_state();
    constexpr auto pos = tripoint_bub_ms(60, 60, 0);
    g->place_player(pos);
    auto& you = get_avatar();
    arm_character(you, "glock_19");
    auto& gun = you.primary_weapon();
    REQUIRE(gun.ammo_sufficient());
    const double sight_floor = ranged::get_most_accurate_sight(you, gun);
    REQUIRE(sight_floor > 0);

    auto actor = aim_activity_actor::use_wielded();
    auto& aim = *actor;
    aim.practice_shots_remaining = 1;
    aim.practice_aim_mode = 2;
    aim.practice_target = pos + point(5, 0);
    auto act = player_activity(std::move(actor));
    aim.start(act, you);
    you.recoil = MAX_RECOIL;

    for (int i = 0; i < 1000 && aim.fin_trajectory.empty(); ++i) {
        you.moves = 100;
        aim.do_turn(act, you);
    }
    REQUIRE_FALSE(aim.fin_trajectory.empty());
    CHECK(you.recoil >= sight_floor);
}
