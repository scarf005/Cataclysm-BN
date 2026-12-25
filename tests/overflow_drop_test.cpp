#include "avatar.h"
#include "catch/catch.hpp"
#include "item.h"
#include "item_handling_util.h"
#include "map/map.h"
#include "npc.h"
#include "player_helpers.h"
#include "state_helpers.h"
#include "type_id.h"

namespace {

const auto battery = itype_id("battery");
const auto file = itype_id("test_digital_file");
const auto rock = itype_id("test_rock");

/// Enough that a random pick of the items hardly ever misses them all.
constexpr auto files = 30;

/// A bag with rocks, loose charge and files. Loose charge and files cannot lie on the ground.
auto fill_bag(player& who) -> void {
    clear_character(who, false);
    REQUIRE_FALSE(who.wear_item(item::spawn("test_backpack"), false));
    who.i_add(item::spawn(battery, calendar::turn, 7));
    for (auto i = 0; i < files; ++i) { who.i_add(item::spawn(file)); }
    who.i_add(item::spawn(rock));
    who.i_add(item::spawn(rock));
    REQUIRE(who.volume_carried() <= who.volume_capacity());
}

auto rocks_at(const tripoint_bub_ms& where) -> int {
    // Rocks lie in one pile, whose charges count them.
    auto count = 0;
    for (const auto* const it : get_map().i_at(where)) {
        if (it->typeId() == rock) { count += it->count(); }
    }
    return count;
}

} // namespace

/// Take away the bag, and everything has to go. The ground refuses loose charge and files, and
/// they were gone. They stay with the character, who then has a quiet next turn.
TEST_CASE("an overflow keeps what the ground does not take", "[inventory][drop]") {
    clear_all_state();
    auto& you = get_avatar();
    fill_bag(you);
    you.worn.clear();
    REQUIRE(you.volume_carried() > you.volume_capacity());

    you.process_turn();
    you.process_turn();

    CHECK(rocks_at(you.bub_pos()) == 2);
    CHECK(you.amount_of(rock) == 0);
    CHECK(you.charges_of(battery) == 7);
    CHECK(you.amount_of(file) == files);
}

/// Dropping such an item on purpose destroyed it too. The rock beside it goes down as before.
TEST_CASE("a dropped item that the ground does not take comes back", "[inventory][drop]") {
    clear_all_state();
    auto& you = get_avatar();
    fill_bag(you);
    auto what = drop_locations{};
    for (auto* const it : you.inv_dump()) { what.emplace_back(*it, it->count()); }

    you.drop(what, you.bub_pos());
    process_activity(you);

    CHECK(rocks_at(you.bub_pos()) == 2);
    CHECK(you.amount_of(rock) == 0);
    CHECK(you.charges_of(battery) == 7);
    CHECK(you.amount_of(file) == files);
}

/// An NPC also drops what is too heavy. A random pick took files, which weigh nothing.
TEST_CASE("an overloaded NPC keeps what the ground does not take", "[inventory][drop][npc]") {
    clear_all_state();
    auto& who = spawn_npc(get_avatar().bub_pos() + point_east, "test_talker");
    fill_bag(who);
    for (auto* const it : who.inv_dump()) {
        if (it->typeId() == rock) { it->set_var("weight", 500'000'000); }
    }
    REQUIRE(who.weight_carried() > who.weight_capacity());

    who.drop_invalid_inventory();

    CHECK(rocks_at(who.bub_pos()) == 2);
    CHECK(who.charges_of(battery) == 7);
    CHECK(who.amount_of(file) == files);
}
