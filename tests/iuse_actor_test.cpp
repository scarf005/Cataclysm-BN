#include "avatar.h"
#include "cata_utility.h"
#include "catch/catch.hpp"
#include "coordinates.h"
#include "game.h"
#include "item.h"
#include "itype.h"
#include "iuse.h"
#include "map/map.h"
#include "mcp/lua_use_copy.h"
#include "monster.h"
#include "mtype.h"
#include "player.h"
#include "player_helpers.h"
#include "state_helpers.h"
#include "type_id.h"
#include "utils/string_id.h"
#include "world.h"

#include <climits>
#include <memory>
#include <optional>

static auto find_adjacent_monster(const tripoint_bub_ms& pos) -> monster* {
    tripoint_bub_ms target = pos;
    for (target.x() = pos.x() - 1; target.x() <= pos.x() + 1; target.x()++) {
        for (target.y() = pos.y() - 1; target.y() <= pos.y() + 1; target.y()++) {
            if (target == pos) { continue; }
            if (monster* const candidate = g->critter_at<monster>(target)) { return candidate; }
        }
    }
    return nullptr;
}

TEST_CASE("manhack", "[iuse_actor][manhack]") {
    clear_all_state();
    player& dummy = get_avatar();

    g->clear_zombies();
    detached_ptr<item> det =
        item::spawn("bot_manhack", calendar::start_of_cataclysm, item::default_charges_tag{});
    item& test_item = *det;
    dummy.i_add(std::move(det));

    int test_item_pos = dummy.inv_position_by_item(&test_item);
    REQUIRE(test_item_pos != INT_MIN);

    monster* new_manhack = find_adjacent_monster(dummy.bub_pos());
    REQUIRE(new_manhack == nullptr);

    dummy.invoke_item(&test_item);

    test_item_pos = dummy.inv_position_by_item(&test_item);
    REQUIRE(test_item_pos == INT_MIN);

    new_manhack = find_adjacent_monster(dummy.bub_pos());
    REQUIRE(new_manhack != nullptr);
    REQUIRE(new_manhack->type->id == mtype_id("mon_manhack"));
    g->clear_zombies();
}

/// Checks that a tool with contents is not deployed as furniture. Deploying uses up the tool, so a
/// metal charcoal kiln holding 10 units of water would lose the water. The filled kiln fails
/// can_use, the empty kiln passes.
TEST_CASE("deploying_a_filled_kiln_is_refused", "[iuse_actor]") {
    clear_avatar();
    auto& you = get_avatar();
    auto& held = you.i_add(item::spawn("metal_charcoal_kiln"));
    const auto* deploy = held.type->get_use("deploy_furn")->get_actor_ptr();
    CHECK(deploy->can_use(you, held, false, you.bub_pos()).success());
    held.put_in(item::spawn("water", calendar::turn, 10));
    CHECK_FALSE(deploy->can_use(you, held, false, you.bub_pos()).success());
}

/// An item that takes the avatar to another dimension uses its charges only for a journey. The test
/// uses one that leads nowhere, one that is too far away, both kinds in a world saved in the format
/// that has no dimensions, one that works, and that one again in the dimension it leads to.
TEST_CASE("dimension_travel_uses_charges_only_for_a_journey", "[iuse_actor]") {
    clear_all_state();
    auto& you = get_avatar();
    auto& device = you.i_add(item::spawn("test_rock"));
    const auto origin = player_reality_bubble_origin();
    const auto cleanup = on_out_of_scope([&]() {
        g->travel_to_dimension(dimension_id(), world_type_id(), std::nullopt, origin);
        g->delete_dimension(dimension_id("pocket_dimension"));
        clear_all_state();
    });
    const auto& unset = lua_use_test::only_use("test_portal_unset");
    CHECK(unset.use(you, device, false, you.bub_pos()) == 0);
    const auto& actor = lua_use_test::only_use("test_portal");
    CHECK_FALSE(actor.can_use(you, device, false, you.bub_pos()).success());
    CHECK(actor.use(you, device, false, you.bub_pos() + tripoint(5, 0, 0)) == 0);
    {
        auto& format = g->get_active_world()->info->world_save_format;
        const auto restore = restore_on_out_of_scope<save_format>(format);
        format = save_format::V1;
        CHECK(actor.use(you, device, false, you.bub_pos()) == 0);
        const auto& key = lua_use_test::only_use("test_pocket_key");
        CHECK(key.use(you, device, false, you.bub_pos()) == 0);
    }
    REQUIRE(g->get_current_dimension_id() == dimension_id());
    CHECK(actor.use(you, device, false, you.bub_pos()) == 3);
    REQUIRE(g->get_current_dimension_id() == dimension_id("pocket_dimension"));
    CHECK(actor.use(you, device, false, you.bub_pos()) == 0);
}
