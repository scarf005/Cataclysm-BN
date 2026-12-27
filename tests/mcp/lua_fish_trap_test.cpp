#include "avatar.h"
#include "calendar.h"
#include "cata_utility.h"
#include "catch/catch.hpp"
#include "game.h"
#include "game/map_constants.h"
#include "item.h"
#include "itype.h"
#include "iuse.h"
#include "map/map.h"
#include "map_helpers.h"
#include "math/rng_scope.h"
#include "mcp/fresh_world.h"
#include "mcp/lua_use_support.h"
#include "mongroup.h"
#include "options_helpers.h"
#include "skill.h"
#include "type_id.h"
#include "world.h"

#include <algorithm>
#include <string>

using lua_use_test::act;
using lua_use_test::give;
using lua_use_test::said;
using lua_use_test::start_state;
using lua_use_test::use;

namespace {

const auto survival = skill_id("survival");

auto survival_xp() -> int { return get_avatar().get_skill_level_object(survival).exercise(true); }

/// Leave the avatar on dry land and give the tile to the east a known fishing rank.
auto pond(const int rank) -> tripoint_bub_ms {
    auto& here = get_map();
    const auto shore = get_avatar().bub_pos();
    const auto east = shore + point_east;
    const auto water = ter_id("t_water_sh");
    // 89 by 89 tiles give rank 4, and 103 by 103 give rank 5.
    for (const auto& p : here.points_in_radius(east, rank == 4 ? 44 : 51)) {
        if (p != shore) { here.ter_set(p, water); }
    }
    REQUIRE(iuse::good_fishing_spot(east) == rank);
    return east;
}

} // namespace

/// An empty trap refuses placement. Cancelling or choosing dry land keeps the trap and its bait.
TEST_CASE("a fish trap stays with its owner until placed", "[mcp][lua_iuse][fish_trap]") {
    auto& you = start_state();
    auto& trap = give(you, "test_fish_trap");
    REQUIRE(trap.type->use_methods.size() == 1);
    const auto& name = trap.type->use_methods.begin()->first;
    trap.charges = 0;
    CHECK(use({.who = you, .it = trap, .name = name}) == 0);
    CHECK(said("without bait"));
    CHECK_FALSE(trap.is_active());
    CHECK(you.has_item(trap));

    trap.ammo_set(trap.ammo_default(), 20);
    SECTION("cancel the direction prompt") {
        CHECK(use({.who = you, .it = trap, .name = name, .answers = {act("QUIT")}}) == 0);
        CHECK(said("Never mind."));
    }
    SECTION("dry land") {
        CHECK(use({.who = you, .it = trap, .name = name, .answers = {act("RIGHT")}}) == 0);
        CHECK(said("You can't fish there!"));
    }
    SECTION("using an active trap turns it off") {
        trap.activate();
        CHECK(use({.who = you, .it = trap, .name = name}) == 0);
    }
    CHECK_FALSE(trap.is_active());
    CHECK(trap.charges == 20);
    CHECK(you.has_item(trap));
    CHECK(get_map().i_at(you.bub_pos() + point_east).empty());
}

/// At rank 4, a full trap and no skill score -30. The player can still set the trap and learn
/// from an empty catch. Two levels of survival raise the score to 10 and skip the warning.
TEST_CASE("a hopeless fish trap asks before using the bait", "[mcp][lua_iuse][fish_trap]") {
    auto& you = start_state();
    const auto east = pond(4);
    auto& trap = give(you, "test_clay_fish_trap");
    REQUIRE(trap.type->use_methods.size() == 1);
    const auto& name = trap.type->use_methods.begin()->first;
    trap.ammo_set(trap.ammo_default(), 20);
    CHECK(use({.who = you, .it = trap, .name = name, .answers = {act("RIGHT"), lua_use_test::no()}})
          == 0);
    REQUIRE(you.has_item(trap));
    CHECK_FALSE(trap.is_active());
    CHECK(trap.charges == 20);
    CHECK(get_map().i_at(east).empty());

    SECTION("accept the warning") {
        CHECK(
            use({.who = you,
                 .it = trap,
                 .name = name,
                 .answers = {act("RIGHT"), lua_use_test::yes()}})
            == 0);
        REQUIRE(trap.is_active());
        set_time(calendar::turn + 3_hours + 1_turns);
        you.focus_pool = 100;
        get_map().process_items();
        CHECK_FALSE(trap.is_active());
        CHECK(trap.charges == 0);
        CHECK(survival_xp() >= 10);
        CHECK(survival_xp() <= 25);
        CHECK(get_map().i_at(east).size() == 1);
    }
    SECTION("more skill makes a catch possible") {
        // At rank 4 and survival 2, 19 bait scores exactly zero and 20 scores ten.
        const auto bait = GENERATE(19, 20);
        CAPTURE(bait);
        trap.ammo_set(trap.ammo_default(), bait);
        you.set_skill_level(survival, 2);
        CHECK(use({.who = you, .it = trap, .name = name, .answers = {act("RIGHT")}}) == 0);
        CHECK(trap.is_active());
        CHECK_FALSE(you.has_item(trap));
    }
}

/// Losing bait stops the trap immediately. A trap on dry land stops after the wait and keeps
/// its bait. Neither case awards survival practice.
TEST_CASE("a fish trap needs bait and water to finish", "[mcp][lua_iuse][fish_trap]") {
    auto& you = start_state();
    auto& trap = give(you, "test_fish_trap");
    REQUIRE(trap.type->use_methods.size() == 1);
    const auto& action = trap.type->use_methods.begin()->second;
    trap.activate();
    SECTION("empty during the wait") {
        trap.charges = 0;
        CHECK(action.call(you, trap, true, you.bub_pos()) == 0);
    }
    SECTION("out of water after the wait") {
        trap.ammo_set(trap.ammo_default(), 20);
        set_time(calendar::turn + 3_hours + 1_turns);
        CHECK(action.call(you, trap, true, you.bub_pos()) == 0);
        CHECK(trap.charges == 20);
    }
    CHECK_FALSE(trap.is_active());
    CHECK(survival_xp() == 0);
}

/// A rank 5 spot needs no warning even at survival 0. After placement, raise survival to 9
/// to guarantee two to four fish. Even a delayed tick dates them to the original three hours.
TEST_CASE("a deployed fish trap keeps its fishing window", "[mcp][lua_iuse][fish_trap]") {
    const auto world = format_world(save_format::V2_COMPRESSED_SQLITE3);
    auto& you = start_state();
    const auto east = pond(5);
    auto& trap = give(you, "test_fish_trap");
    REQUIRE(trap.type->use_methods.size() == 1);
    const auto& name = trap.type->use_methods.begin()->first;
    trap.ammo_set(trap.ammo_default(), 20);
    const auto placed = calendar::turn_zero + 12_hours;
    set_time(placed);
    CHECK(use({.who = you, .it = trap, .name = name, .answers = {act("RIGHT")}}) == 0);
    CHECK(said("You place the fish trap"));
    CHECK_FALSE(you.has_item(trap));
    REQUIRE(get_map().i_at(east).size() == 1);
    REQUIRE(&get_map().i_at(east).only_item() == &trap);
    REQUIRE(trap.is_active());
    CHECK(trap.age() == 0_turns);
    you.set_skill_level(survival, 9);

    SECTION("reopen an active trap and process the first turn after three hours") {
        const auto size =
            override_option("REALITY_BUBBLE_SIZE", std::to_string(g_reality_bubble_size));
        set_time(placed + 1_hours);
        // The test harness disables mapgen, which also omits map squares from saves.
        const auto restore_mapgen = restore_on_out_of_scope(disable_mapgen);
        disable_mapgen = false;
        see_own_land();
        const auto id = you.get_save_id();
        REQUIRE(g->save(false));
        g->setup(false);
        REQUIRE(g->load(save_t::from_save_id(id)));
        const auto pos = get_avatar().bub_pos() + point_east;
        REQUIRE(get_map().i_at(pos).size() == 1);
        const auto& loaded = get_map().i_at(pos).only_item();
        REQUIRE(loaded.typeId() == itype_id("test_fish_trap"));
        REQUIRE(loaded.is_active());
        CHECK(loaded.age() == 1_hours);
        CHECK(loaded.charges == 20);

        set_time(placed + 3_hours);
        get_map().process_items();
        REQUIRE(loaded.is_active());
        CHECK(loaded.charges == 20);
        CHECK(get_map().i_at(pos).size() == 1);
        CHECK(survival_xp() == 0);
        set_time(placed + 3_hours + 1_turns);
    }
    SECTION("first processed long after the trap finished") { set_time(placed + 8_hours); }

    const auto pos = get_avatar().bub_pos() + point_east;
    const auto& finished = get_map().i_at(pos).only_item();
    // Focus falls after each fish, so keep the rounding of practice repeatable.
    const auto rolls = rng_scope(424242);
    get_avatar().focus_pool = 100;
    get_map().process_items();
    CHECK_FALSE(finished.is_active());
    CHECK(finished.charges == 0);
    const auto fish = MonsterGroupManager::GetMonstersFromGroup(mongroup_id("GROUP_FISH"));
    auto caught = 0;
    for (const auto* const it : get_map().i_at(pos)) {
        if (it == &finished) { continue; }
        REQUIRE(it->is_corpse());
        CHECK(std::ranges::contains(fish, it->get_mtype(), [](const auto& id) {
            return &id.obj();
        }));
        CHECK(it->birthday() >= placed);
        CHECK(it->birthday() <= placed + 3_hours);
        ++caught;
    }
    CHECK(caught >= 2);
    CHECK(caught <= 4);
    CHECK(survival_xp() >= 4 * caught);
    CHECK(survival_xp() <= 8 * caught);
}
