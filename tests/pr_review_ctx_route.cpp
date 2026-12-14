#include "catch/catch.hpp"

#include <string>
#include <vector>

#define private public
#include "game.h"
#undef private

#include "action.h"
#include "avatar.h"
#include "map/map.h"
#include "map_helpers.h"
#include "player_helpers.h"
#include "type_id.h"

static void check_walk_to( const std::string &door, action_id act )
{
    clear_map();
    clear_avatar();
    map &here = get_map();
    avatar &u = get_avatar();
    const tripoint_bub_ms start( 60, 60, 0 );
    const tripoint_bub_ms target( 65, 60, 0 );
    u.setpos( start );
    here.ter_set( target, ter_id( door ) );
    g->destination_preview.clear();

    action_id out = ACTION_NULL;
    g->try_get_right_click_action( out, target );
    REQUIRE( !g->destination_preview.empty() );
    CHECK( contextual_action_is_valid_from( act, target, g->destination_preview.back() ) );
    g->destination_preview.clear();
}

TEST_CASE( "right_click_walk_to_reaches_adjacent_actions", "[pr_review_ctx_route]" )
{
    SECTION( "close open door" ) {
        check_walk_to( "t_door_o", ACTION_CLOSE );
    }
    SECTION( "open closed door" ) {
        check_walk_to( "t_door_c", ACTION_OPEN );
    }
}
