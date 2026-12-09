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

/// Precise practice aim at an empty tile 5 tiles away must not go below the normal aim cap.
TEST_CASE( "practice_precise_aim_respects_aim_cap", "[pr_review_practice_aim_cap]" )
{
    clear_all_state();
    const tripoint_bub_ms shooter_pos( 60, 60, 0 );
    g->place_player( shooter_pos );
    avatar &you = get_avatar();
    arm_character( you, "glock_19" );
    REQUIRE( you.primary_weapon().ammo_sufficient() );

    const tripoint_bub_ms target = shooter_pos + point( 5, 0 );
    const double cap = ranged::calculate_aim_cap( you, target );
    REQUIRE( cap > 100.0 );

    auto actor = aim_activity_actor::use_wielded();
    actor->practice_shots_remaining = 5;
    actor->practice_target = target;
    actor->practice_aim_mode = 2;
    auto &aim = *actor;
    player_activity act( std::move( actor ) );

    aim.start( act, you );
    you.recoil = cap + 20.0;
    for( int i = 0; i < 50 && aim.fin_trajectory.empty(); i++ ) {
        you.set_moves( 100 );
        aim.do_turn( act, you );
    }

    CHECK( you.recoil >= cap - 0.01 );
}
