#include "../src/map/map.h"
#include "activity_handlers.h"
#include "avatar.h"
#include "catch/catch.hpp"
#include "item.h"
#include "player_activity.h"
#include "state_helpers.h"
#include "type_id.h"

/// Checks that a tree cut down by the Chop Trees zone falls as far as a tree cut down by hand,
/// on open ground and not on the player or a wall (#4541).
/// The zone does not ask for a fall direction. If it picks no direction, or counts bashable grass
/// as blocked, the tree falls on at most 1 tile and gives fewer trunks.
/// How: put test grass around a tree, the avatar west of it and test bedrock north of it. Finish
/// 20 zone tree chops. Expect each tree on 2 or more grass tiles, with the avatar tile and the
/// bedrock unchanged.
TEST_CASE("chop_trees_zone_fells_trees_on_open_ground", "[activity][map]") {
    clear_all_state();
    auto& here = get_map();
    auto& you = get_avatar();
    const auto grass = ter_str_id("t_batch9_grass");
    const auto bedrock = ter_str_id("t_batch9_bedrock");
    const auto tree = you.bub_pos() + tripoint_east;
    const auto wall = tree + tripoint_north;
    auto& axe = you.i_add(item::spawn("test_fire_ax"));

    for (auto i = 0; i < 20; i++) {
        for (const auto& p : here.points_in_radius(tree, 5)) { here.ter_set(p, grass); }
        here.ter_set(wall, bedrock);
        you.backlog.clear();
        you.backlog.push_front(
            std::make_unique<player_activity>(activity_id("ACT_MULTIPLE_CHOP_TREES")));
        auto act = player_activity(activity_id("ACT_CHOP_TREE"));
        act.placement = bub_to_abs(tree);
        act.add_tool(&axe);

        activity_handlers::chop_tree_finish(&act, &you);

        const auto trunk_tiles =
            std::ranges::count_if(here.points_in_radius(tree, 5), [&](const auto& p) {
                return p != tree && p != wall && here.ter(p) != grass;
            });
        CAPTURE(i);
        CHECK(trunk_tiles >= 2);
        CHECK(here.ter(you.bub_pos()) == grass);
        CHECK(here.ter(wall) == bedrock);
    }
    you.backlog.clear();
}
