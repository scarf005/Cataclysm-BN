#include "activity_handlers.h"
#include "avatar.h"
#include "cata_utility.h"
#include "catch/catch.hpp"
#include "flag.h"
#include "item.h"
#include "item/fault.h"
#include "player_activity.h"
#include "state_helpers.h"
#include "type_id.h"

#include <set>
#include <utility>

/// Checks that cleaning a fouled gun adds the unlubricated fault only to a gun that needs lube.
/// The avatar holds a Glock 19 with the "fault_gun_dirt" fault, a screwdriver, a pipe cleaner,
/// vinegar and a rag, and finishes the "Clean gun" mending method. A gun with the NEEDS_NO_LUBE
/// flag ends with no faults. A gun without it ends with "fault_gun_unlubricated".
/// The mend menu reads the same result from fault_left_on for its "Turns into" line.
TEST_CASE("cleaning_a_gun_that_needs_no_lube_leaves_it_lubricated", "[mending]") {
    const auto needs_no_lube = GENERATE(true, false);
    CAPTURE(needs_no_lube);
    clear_all_state();
    auto& you = get_avatar();
    you.i_add(item::spawn("screwdriver"));
    you.i_add(item::spawn("pipe_cleaner"));
    you.i_add(item::spawn("vinegar", calendar::turn, 4));
    you.i_add(item::spawn("rag"));

    auto gun = item::spawn("glock_19");
    if (needs_no_lube) { gun->set_flag(flag_NEEDS_NO_LUBE); }
    gun->faults.emplace("fault_gun_dirt");
    auto& target = you.i_add(std::move(gun));
    const auto* clean =
        fault_id("fault_gun_dirt")->find_mending_method("mend_fault_gun_dirt_clean");
    CHECK(clean->fault_left_on(target).has_value() == !needs_no_lube);

    auto act = player_activity(activity_id("ACT_MEND_ITEM"));
    act.name = "fault_gun_dirt";
    act.str_values.emplace_back("mend_fault_gun_dirt_clean");
    act.targets.emplace_back(target);
    activity_handlers::mend_item_finish(&act, &you);

    CHECK_FALSE(target.has_fault(fault_id("fault_gun_dirt")));
    CHECK(target.has_fault(fault_id("fault_gun_unlubricated")) == !needs_no_lube);
}

/// Finishes mending a fault that needs a plank and a panel, with both and with only the plank, as
/// when the panel is lost during the work. Without the panel the fault and the plank stay.
TEST_CASE("mending_without_all_materials_changes_nothing", "[mending]") {
    const auto has_all = GENERATE(true, false);
    CAPTURE(has_all);
    clear_all_state();
    const auto cleanup = on_out_of_scope([] { clear_all_state(); });
    auto& you = get_avatar();
    you.i_add(item::spawn("test_plank"));
    if (has_all) { you.i_add(item::spawn("test_panel")); }
    auto& target = you.i_add(item::spawn("test_rock"));
    target.faults.emplace("test_fault_loose_plank");

    auto act = player_activity(activity_id("ACT_MEND_ITEM"));
    act.name = "test_fault_loose_plank";
    act.str_values.emplace_back("test_mend_loose_plank");
    act.targets.emplace_back(target);
    activity_handlers::mend_item_finish(&act, &you);

    CHECK(act.is_null());
    CHECK(target.has_fault(fault_id("test_fault_loose_plank")) == !has_all);
    CHECK(you.has_amount(itype_id("test_plank"), 1) == !has_all);
}

/// Mends a fault that a bow and its attached mod both have, with a method that leaves another
/// fault. Both must lose the first fault: the mod is mended after the fault of the bow is gone.
TEST_CASE("mending_changes_the_same_fault_of_an_attached_mod", "[mending]") {
    clear_all_state();
    const auto cleanup = on_out_of_scope([] { clear_all_state(); });
    auto& you = get_avatar();
    you.i_add(item::spawn("test_plank"));
    auto bow = item::spawn("test_compbow");
    auto mod = item::spawn("test_mod_mult");
    bow->faults.emplace("test_fault_loose_plank");
    mod->faults.emplace("test_fault_loose_plank");
    bow->put_in(std::move(mod));
    auto& target = you.i_add(std::move(bow));

    auto act = player_activity(activity_id("ACT_MEND_ITEM"));
    act.name = "test_fault_loose_plank";
    act.str_values.emplace_back("test_mend_loose_plank_badly");
    act.targets.emplace_back(target);
    activity_handlers::mend_item_finish(&act, &you);

    REQUIRE(target.gunmods().size() == 1);
    const auto left = std::set<fault_id>{fault_id("test_fault_bent_plank")};
    CHECK((target.faults == left));
    CHECK((target.gunmods().front()->faults == left));
}
