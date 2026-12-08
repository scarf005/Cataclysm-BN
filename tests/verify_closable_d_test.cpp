#include "../src/map/map.h"
#include "../src/vehicle/vpart_position.h"
#include "avatar.h"
#include "catch/catch.hpp"
#include "coordinates.h"
#include "flag.h"
#include "game.h"
#include "item.h"
#include "map/utils/map_functions.h"
#include "map_helpers.h"
#include "map_item_stack.h"
#include "monattack.h"
#include "monster.h"
#include "newcharacter.h"
#include "output.h"
#include "profession.h"
#include "scenario.h"
#include "state_helpers.h"
#include "type_id.h"
#include "vehicle/vehicle.h"

#include <string>
#include <vector>

// Defined in newcharacter.cpp. The scenario tab calls it when the player picks a scenario.
auto reset_scenario(avatar& u, const scenario* scen) -> void;

/// Issue 8246: Creature of the Lagoon starts with Sensory Disintegration (PER_SLIME, -8 Per).
/// Picking another scenario afterwards gave base Per 16 instead of 8: reset_scenario sets Per to 8
/// before it removes the old traits, and removing PER_SLIME added the 8 points back.
/// The test picks Pond Scum, then the Creature of the Lagoon profession as the profession tab
/// does, then Evacuee through reset_scenario. Base Per must stay 8 at each step.
TEST_CASE(
    "issue_8246_switching_scenario_after_sensory_disintegration_keeps_base_perception",
    "[verify_closable][issue_8246]") {
    clear_all_state();
    const auto per_slime = trait_id("PER_SLIME");
    auto u = avatar();
    u.set_body();
    u.recalc_hp();
    g->scen = scenario::generic();

    reset_scenario(u, &string_id<scenario>("lakesurface").obj());
    REQUIRE(u.per_max == 8);

    // Same steps as the CONFIRM action of the profession tab in newcharacter.cpp.
    for (const auto& old_trait : u.prof->get_locked_traits()) { u.toggle_trait(old_trait); }
    u.prof = profession_id("lagoon_creature");
    newcharacter::add_traits(u);
    u.recalculate_enchantment_cache();
    REQUIRE(u.has_trait(per_slime));
    CHECK(u.per_max == 8);
    CHECK(u.get_per_base() == 0);

    reset_scenario(u, &string_id<scenario>("evacuee").obj());
    u.recalculate_enchantment_cache();
    CHECK_FALSE(u.has_trait(per_slime));
    CHECK(u.per_max == 8);
    CHECK(u.get_per_base() == 8);

    g->scen = scenario::generic();
}

/// Issue 8501: a zombie technician at the bottom of a staircase pulled the metal weapon of a
/// player near the top, one z-level up, while the player could not see it. The down stair tile and
/// the ground around it have floors. The test puts the technician on the up stair at z -1 and the
/// player 0 to 4 tiles east of the down stair at z 0, wielding a pipe with Str 4, so a pull that
/// gets through always succeeds. At each position the player must not see the technician, the
/// floor check used by the pull must block the path, the pull must fail, and the player must keep
/// the pipe.
TEST_CASE(
    "issue_8501_technician_below_stairs_cannot_pull_unseen_weapon",
    "[verify_closable][issue_8501]") {
    clear_all_state();
    clear_map();
    auto& here = get_map();
    auto& you = get_avatar();
    const auto stair = point_bub_ms(60, 60);
    for (auto x = 50; x <= 70; ++x) {
        for (auto y = 50; y <= 70; ++y) {
            here.ter_set(tripoint_bub_ms(x, y, -1), ter_id("t_floor"));
        }
    }
    here.ter_set(tripoint_bub_ms(stair, -1), ter_id("t_stairs_up"));
    here.ter_set(tripoint_bub_ms(stair, 0), ter_id("t_stairs_down"));
    const auto pipe_id = itype_id("pipe");
    auto& technician = spawn_test_monster("mon_zombie_technician", tripoint_bub_ms(stair, -1));

    for (auto dx = 0; dx <= 4; ++dx) {
        CAPTURE(dx);
        you.setpos(tripoint_bub_ms(stair + point_rel_ms(dx, 0), 0));
        you.str_cur = 4;
        you.remove_primary_weapon();
        you.wield(item::spawn(pipe_id));
        REQUIRE(you.primary_weapon().typeId() == pipe_id);
        for (const auto z : {-1, 0}) {
            here.invalidate_map_cache(z);
            here.build_map_cache(z);
        }
        technician.set_goal(you.bub_pos());

        REQUIRE_FALSE(you.sees(technician));
        // The floor check blocks the pull even when the technician sees the player.
        INFO("technician sees player: " << technician.sees(you));
        CHECK_FALSE(map_funcs::physical_clear_path({
            .m = here,
            .from = technician.bub_pos(),
            .to = you.bub_pos(),
            .range = 12,
        }));
        CHECK_FALSE(mattack::pull_metal_weapon(&technician));
        CHECK(you.primary_weapon().typeId() == pipe_id);
    }
}

/// Issue 9416: after a foldable vehicle with cloth walls was folded, the tiles it stood on still
/// blocked sight. The test builds a 3-tile foldable frame with a cloth board on each tile across
/// the line from (60,57) to (60,63) and checks that the wall blocks that line. Then it folds the
/// vehicle through vehicle::fold_up, as the vehicle menu does. After the next map cache build the
/// board tiles must be transparent and the line must be clear.
TEST_CASE("issue_9416_folding_opaque_vehicle_clears_occlusion", "[verify_closable][issue_9416]") {
    clear_all_state();
    auto& here = get_map();
    build_test_map(ter_id("t_pavement"));
    const auto from = tripoint_bub_ms(60, 57, 0);
    const auto to = tripoint_bub_ms(60, 63, 0);

    auto* veh = here.add_vehicle(vproto_id("none"), tripoint_bub_ms(60, 60, 0), 0_degrees, 0, 0);
    REQUIRE(veh != nullptr);
    auto board_positions = std::vector<tripoint_bub_ms>{};
    for (auto dx = -1; dx <= 1; ++dx) {
        const auto mount = tripoint_mnt_veh(dx, 0, 0);
        REQUIRE(veh->install_part(mount, vpart_id("folding_frame"), true) >= 0);
        const auto board = veh->install_part(mount, vpart_id("clothboard_horizontal"), true);
        REQUIRE(board >= 0);
        board_positions.push_back(veh->bub_part_location(board));
    }
    REQUIRE(veh->is_foldable());
    here.add_vehicle_to_cache(veh);
    here.build_map_cache(0, true);
    for (const auto& p : board_positions) { REQUIRE_FALSE(here.is_transparent(p)); }
    REQUIRE_FALSE(here.sees(from, to, -1));

    REQUIRE(veh->fold_up());
    here.build_map_cache(0, true);

    for (const auto& p : board_positions) {
        CAPTURE(p);
        CHECK_FALSE(here.veh_at(p));
        CHECK(here.is_transparent(p));
    }
    CHECK(here.sees(from, to, -1));
}

/// Issue 9900: two scanned corpses of the same monster with different bionics share one row in
/// the item list (V), grouped by name. Moving between them with left/right showed the bionics of
/// the closest corpse for both. The list shows the info of vIG[page].example. The test groups two
/// scanned bio-operator corpses at different tiles the way game::find_nearby_items does. Then it
/// checks that each page's example shows its own bionic and not the other one.
TEST_CASE("issue_9900_item_list_pages_show_each_corpse_bionics", "[verify_closable][issue_9900]") {
    clear_all_state();
    const auto scanner_id = get_avatar().getID().get_value();
    const auto make_scanned_corpse = [&](const char* bionic) -> detached_ptr<item> {
        auto corpse = item::make_corpse(mtype_id("mon_zombie_bio_op"), calendar::turn, "");
        corpse->add_component(item::spawn(itype_id(bionic)));
        // Same state as a bionic scan of the corpse (iuse.cpp, bionics.cpp).
        corpse->set_var("bionics_scanned_by", scanner_id);
        corpse->set_flag(flag_CBM_SCANNED);
        return corpse;
    };
    const auto near_corpse = make_scanned_corpse("bio_power_storage");
    const auto far_corpse = make_scanned_corpse("bio_ads");
    // find_nearby_items puts items with the same tname in one map_item_stack.
    REQUIRE(near_corpse->tname() == far_corpse->tname());

    auto stack = map_item_stack(near_corpse.get(), tripoint_rel_ms(1, 0, 0));
    stack.add_at_pos(far_corpse.get(), tripoint_rel_ms(5, 0, 0));
    REQUIRE(stack.vIG.size() == 2);

    const auto page_text = [&](const int page) {
        return format_item_info(stack.vIG[page].example->info(), {});
    };
    const auto near_text = page_text(0);
    const auto far_text = page_text(1);
    CAPTURE(near_text, far_text);
    CHECK(near_text.find("Power Storage CBM") != std::string::npos);
    CHECK(near_text.find("Active Defense System CBM") == std::string::npos);
    CHECK(far_text.find("Active Defense System CBM") != std::string::npos);
    CHECK(far_text.find("Power Storage CBM") == std::string::npos);
}
