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
const auto constr_batch9_open_roof = construction_str_id("constr_batch9_open_roof");
const auto t_batch9_bedrock = ter_str_id("t_batch9_bedrock");

/// Finishes @p id one tile east of the avatar over test bedrock and returns the tile below.
auto finish_over_bedrock(const construction_str_id& id) -> tripoint_bub_ms {
    clear_map();
    clear_avatar();
    auto& here = get_map();
    const auto site = get_avatar().bub_pos() + tripoint_rel_ms(1, 0, 0);
    here.ter_set(site + tripoint_rel_ms::below(), t_batch9_bedrock);
    auto pc = std::make_unique<partial_con>(site, here.get_bound_dimension());
    pc->id = id.id();
    here.partial_con_set(site, std::move(pc));
    auto where = bub_to_abs(site);
    complete_construction(get_avatar(), where);
    REQUIRE(here.ter(site) == ter_str_id("t_batch9_quarry_hole"));
    return site + tripoint_rel_ms::below();
}

} // namespace

/// Checks that the tile below a finished quarry hole is a passable floor.
/// The quarry construction makes a tile without a floor. If the rock below stays solid, the player
/// stands in the air over a wall. See https://github.com/cataclysmbn/Cataclysm-BN/issues/10634
/// How: put test bedrock at z -1 under the site, finish the test quarry, and expect the quarry
/// hole to stay at the site and a passable floor at z -1.
TEST_CASE("digs_out_solid_rock_below_quarry_hole", "[construction][map]") {
    const auto below = finish_over_bedrock(constr_batch9_quarry);
    CHECK_FALSE(get_map().impassable(below));
    CHECK(get_map().has_floor(below));
}

/// Checks that roof removal does not dig out the tile below. Roof removal also leaves a tile
/// without a floor, but the wall below it must stay. How: finish a test roof removal over test
/// bedrock and expect the bedrock to stay.
TEST_CASE("keeps_solid_terrain_below_removed_roof", "[construction][map]") {
    const auto below = finish_over_bedrock(constr_batch9_open_roof);
    CHECK(get_map().ter(below) == t_batch9_bedrock);
}

/// Checks that the construction menu lists the stages of a group in build order (#7027).
/// The menu lists stages in the order of `constructions::get_all_sorted()`. If only the ids set
/// that order, the chainlink fence shows step 2 as stage 1. Other code reads that list in id order
/// across groups, so only the places of one group may change.
/// How: the test fence group has step 2 `_fence`, whose id sorts before step 1 `_fence_posts` and
/// before the quarry of another group. The test branch group has step 1 `_z`, step 2 `_y`, step 3
/// `_b`, and an undo step `_a` that makes the terrain step 2 needs, so taking the first match as
/// the previous step puts step 2 last. Expect each group in build order and the fence step before
/// the quarry.
TEST_CASE("lists_construction_stages_in_build_order", "[construction]") {
    const auto& sorted = constructions::get_all_sorted();
    const auto at = [&](const construction_str_id& id) {
        return std::ranges::find(sorted, id.id()) - sorted.begin();
    };
    CHECK(at(constr_batch9_fence_posts) < at(constr_batch9_fence));
    CHECK(at(constr_batch9_fence) < at(constr_batch9_quarry));
    const auto branch_step_2 = at(construction_str_id("constr_batch9_branch_y"));
    CHECK(at(construction_str_id("constr_batch9_branch_z")) < branch_step_2);
    CHECK(branch_step_2 < at(construction_str_id("constr_batch9_branch_b")));
    CHECK(branch_step_2 < at(construction_str_id("constr_batch9_branch_a")));
}
