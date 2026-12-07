#include "../src/map/map.h"
#include "avatar.h"
#include "catch/catch.hpp"
#include "construction.h"
#include "construction_partial.h"
#include "coordinates.h"
#include "map_helpers.h"
#include "player_helpers.h"
#include "type_id.h"

#include <algorithm>
#include <memory>

namespace {

const auto constr_batch9_fence = construction_str_id("constr_batch9_fence");
const auto constr_batch9_fence_posts = construction_str_id("constr_batch9_fence_posts");
const auto constr_batch9_quarry = construction_str_id("constr_batch9_quarry");
const auto t_batch9_bedrock = ter_str_id("t_batch9_bedrock");

/// Put a partial construction of `id` at `p` and finish it as the avatar.
auto finish_construction(const construction_str_id& id, const tripoint_bub_ms& p) -> void {
    auto& here = get_map();
    auto pc = std::make_unique<partial_con>(p, here.get_bound_dimension());
    pc->id = id.id();
    here.partial_con_set(p, std::move(pc));
    auto where = bub_to_abs(p);
    complete_construction(get_avatar(), where);
}

} // namespace

/// Checks that the tile below a finished quarry hole is a passable floor.
/// The quarry construction makes a tile without a floor. If the rock below stays solid, the player
/// stands in the air over a wall. See https://github.com/cataclysmbn/Cataclysm-BN/issues/10634
/// How: put test bedrock at z -1 under the site, finish the test quarry, and expect the quarry
/// hole to stay at the site and a passable floor at z -1.
TEST_CASE("digs_out_solid_rock_below_quarry_hole", "[construction][map]") {
    clear_map();
    clear_avatar();
    auto& here = get_map();
    const auto site = get_avatar().bub_pos() + tripoint_rel_ms(1, 0, 0);
    const auto below = site + tripoint_rel_ms::below();
    here.ter_set(below, t_batch9_bedrock);
    REQUIRE(here.impassable(below));

    finish_construction(constr_batch9_quarry, site);

    CHECK(here.ter(site) == ter_str_id("t_batch9_quarry_hole"));
    CHECK_FALSE(here.impassable(below));
    CHECK(here.has_floor(below));
}

/// Checks that the construction menu lists the stages of a group in build order.
/// The menu lists the stages of a group in the order of `constructions::get_all_sorted()`. If only
/// the ids set that order, the chainlink fence shows step 2 as stage 1.
/// See https://github.com/cataclysmbn/Cataclysm-BN/issues/7027
/// How: the test group has step 2 `constr_batch9_fence`, which needs the result of step 1
/// `constr_batch9_fence_posts`. The id of step 2 sorts first. Expect step 1 before step 2.
TEST_CASE("lists_construction_stages_in_build_order", "[construction]") {
    const auto& sorted = constructions::get_all_sorted();
    const auto first = std::ranges::find(sorted, constr_batch9_fence_posts.id());
    const auto second = std::ranges::find(sorted, constr_batch9_fence.id());
    REQUIRE(first != sorted.end());
    REQUIRE(second != sorted.end());
    CHECK(first < second);
}

/// Checks that the stage order follows the shortest build path in a group with a branch.
/// Step 2 needs terrain that step 1 makes, and an undo step makes that terrain again. If the order
/// takes the first construction that makes the terrain, step 2 and the undo step form a loop, and
/// step 2 sorts after the later steps. See https://github.com/cataclysmbn/Cataclysm-BN/issues/7027
/// How: the test group has step 1 `_z`, step 2 `_y`, step 3 `_b` and the undo step `_a`, which
/// loads first. Expect step 1, then step 2, then step 3 and the undo step.
TEST_CASE("lists_branching_construction_stages_in_build_order", "[construction]") {
    const auto& sorted = constructions::get_all_sorted();
    const auto at = [&](const char* id) {
        return std::ranges::find(sorted, construction_str_id(id).id()) - sorted.begin();
    };
    const auto step_1 = at("constr_batch9_branch_z");
    const auto step_2 = at("constr_batch9_branch_y");
    CHECK(step_1 < step_2);
    CHECK(step_2 < at("constr_batch9_branch_b"));
    CHECK(step_2 < at("constr_batch9_branch_a"));
}

/// Checks that the stage order only moves constructions inside their own group.
/// Other code reads `constructions::get_all_sorted()` in id order across groups.
/// See https://github.com/cataclysmbn/Cataclysm-BN/issues/7027
/// How: step 2 `constr_batch9_fence` of the test fence group has an id before the test quarry
/// `constr_batch9_quarry` of another group. Expect the fence step before the quarry.
TEST_CASE("keeps_construction_id_order_across_groups", "[construction]") {
    const auto& sorted = constructions::get_all_sorted();
    const auto fence = std::ranges::find(sorted, constr_batch9_fence.id());
    const auto quarry = std::ranges::find(sorted, constr_batch9_quarry.id());
    REQUIRE(fence != sorted.end());
    REQUIRE(quarry != sorted.end());
    CHECK(fence < quarry);
}
