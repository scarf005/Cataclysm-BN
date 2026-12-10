#include "activity_actor_definitions.h"
#include "avatar.h"
#include "catch/catch.hpp"
#include "game.h"
#include "item.h"
#include "map_helpers.h"
#include "player_activity.h"
#include "player_helpers.h"
#include "ranged.h"
#include "state_helpers.h"

#include <memory>

/// Precise practice aim must not steady the gun past the limit that normal aiming can reach.
TEST_CASE( "practice_precise_aim_respects_sight_limit", "[pr_review_practice_aim]" )
{
    clear_all_state();
    const tripoint_bub_ms pos( 60, 60, 0 );
    g->place_player( pos );
    avatar &you = get_avatar();
    arm_character( you, "glock_19" );
    item &gun = you.primary_weapon();

    // Lowest recoil normal aiming can reach.
    double floor = MAX_RECOIL;
    for( int i = 0; i < 100000; ++i ) {
        const double step = ranged::aim_per_move( you, gun, floor );
        if( step <= 0 ) {
            break;
        }
        floor = std::max( 0.0, floor - step );
    }
    REQUIRE( floor > 1.0 );

    auto actor = aim_activity_actor::use_wielded();
    aim_activity_actor &aim = *actor;
    aim.practice_shots_remaining = 5;
    aim.practice_target = pos + point( 5, 0 );
    aim.practice_aim_mode = 2;
    player_activity act( std::move( actor ) );
    aim.start( act, you );

    you.recoil = MAX_RECOIL;
    for( int i = 0; i < 1000 && aim.fin_trajectory.empty(); ++i ) {
        you.moves = 100;
        aim.do_turn( act, you );
    }
    REQUIRE( !aim.fin_trajectory.empty() );
    CHECK( you.recoil >= floor - 0.01 );
}
