#include "catch/catch.hpp"

#include "avatar.h"
#include "item.h"
#include "itype.h"

TEST_CASE( "lajatang_reach_attack_is_usable", "[pr_review_lajatang_reach]" )
{
    avatar &you = get_avatar();
    item &laj = *item::spawn_temporary( itype_id( "lajatang" ) );
    const auto &attacks = laj.type->attacks;
    REQUIRE( attacks.contains( "CUT_REACH" ) );
    const int min_range = attacks.at( "CUT_REACH" ).min_range;
    REQUIRE( min_range >= 2 );
    CHECK( laj.reach_range( you ) >= min_range );
}
