#include "calendar.h"
#include "catch/catch.hpp"
#include "item.h"
#include "item_contents.h"
#include "state_helpers.h"
#include "type_id.h"

TEST_CASE( "fill_with_food_container_mixed_types", "[pr_review_fill_food_container_mixed]" )
{
    clear_all_state();
    item &bottle = *item::spawn_temporary( "bottle_plastic", calendar::turn );
    bottle.put_in( item::spawn( "sugar", calendar::turn, 2 ) );
    REQUIRE( bottle.is_food_container() );

    auto rest = bottle.fill_with( item::spawn( "9mm", calendar::turn, 5 ) );

    int sugar = 0;
    int ammo = 0;
    for( const item *it : bottle.contents.all_items_top() ) {
        if( it->typeId() == itype_id( "sugar" ) ) {
            sugar += it->charges;
        } else if( it->typeId() == itype_id( "9mm" ) ) {
            ammo += it->charges;
        }
    }
    CHECK( sugar == 2 );
    CHECK( ammo + ( rest ? rest->charges : 0 ) == 5 );
}
