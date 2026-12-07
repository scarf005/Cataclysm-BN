#include "avatar.h"
#include "calendar.h"
#include "catch/catch.hpp"
#include "item.h"
#include "player_activity.h"
#include "player_helpers.h"
#include "state_helpers.h"

/// Checks that a drink with a `cast_spell` use action gives its quench and calories and uses one
/// charge. A player who drank a mana potion got the spell but no quench or calories. The test
/// drinks 1 of 2 charges of `test_spell_drink` (quench 10, 75 kcal) and runs the spell activity to
/// the end. It expects thirst to go down by 10, the stomach to get 75 kcal and 1 charge to stay.
/// https://github.com/cataclysmbn/Cataclysm-BN/issues/5578
TEST_CASE(
    "gives quench and calories and uses one charge for a drink that casts a spell",
    "[comestible][magic]") {
    clear_all_state();
    auto& you = get_avatar();
    you.set_stored_kcal(you.max_stored_kcal() / 2);
    you.set_thirst(100);
    const auto stomach_kcal = you.stomach.get_calories();
    auto& drink = you.i_add(item::spawn("test_spell_drink", calendar::turn, 2));
    REQUIRE(drink.charges == 2);

    you.consume(drink);
    CHECK(you.get_thirst() == 90);
    CHECK(you.stomach.get_calories() == stomach_kcal + 75);

    REQUIRE(you.activity);
    CHECK(you.activity->id() == activity_id("ACT_SPELLCASTING"));
    process_activity(you);
    CHECK(drink.charges == 1);
}
