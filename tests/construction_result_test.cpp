#include "../src/map/map.h"
#include "avatar.h"
#include "catch/catch.hpp"
#include "construction.h"
#include "construction_partial.h"
#include "coordinates.h"
#include "map_helpers.h"
#include "player_helpers.h"
#include "type_id.h"

#include <memory>

namespace {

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
