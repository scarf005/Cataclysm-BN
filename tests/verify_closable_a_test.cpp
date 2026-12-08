#include "../src/map/map.h"
#include "../src/overmap/overmap.h"
#include "../src/overmap/overmapbuffer.h"
#include "../src/vehicle/vehicle_part.h"
#include "../src/vehicle/vpart_position.h"
#include "active_tile_data_def.h"
#include "avatar.h"
#include "avatar_functions.h"
#include "calendar.h"
#include "catch/catch.hpp"
#include "character_turn.h"
#include "construction.h"
#include "construction_partial.h"
#include "coordinates.h"
#include "distribution_grid.h"
#include "faction.h"
#include "game.h"
#include "inventory.h"
#include "item.h"
#include "map_helpers.h"
#include "monster.h"
#include "npc.h"
#include "player_helpers.h"
#include "recipe.h"
#include "requirements.h"
#include "state_helpers.h"
#include "type_id.h"
#include "vehicle/veh_type.h"
#include "vehicle/vehicle.h"

#include <algorithm>
#include <memory>
#include <optional>
#include <ranges>
#include <string>
#include <vector>

namespace {

const auto itype_battery = itype_id("battery");
const auto itype_plut_cell = itype_id("plut_cell");
const auto effect_bleed = efftype_id("bleed");
const auto skill_firstaid = skill_id("firstaid");
const auto f_battery = furn_str_id("f_battery");
const auto f_cable_connector = furn_str_id("f_cable_connector");

auto clear_grid_connections(map& m) -> void {
    auto om = ACTIVE_OVERMAP_BUFFER.get_om_global(project_to<coords::omt>(m.get_abs_sub()));
    om.om->set_electric_grid_connections(om.local, {});
}

/// Adds a reactor_test vehicle with a loaded, enabled minireactor and a full battery.
auto add_reactor_vehicle(map& here, const tripoint_bub_ms& pos) -> vehicle& {
    auto* const veh = here.add_vehicle(vproto_id("reactor_test"), pos, 0_degrees, 0, 0);
    REQUIRE(veh != nullptr);
    REQUIRE_FALSE(veh->reactors.empty());
    auto& reactor = veh->part(veh->reactors.front());
    reactor.ammo_set(itype_plut_cell, reactor.ammo_capacity());
    reactor.enabled = true;
    veh->charge_battery(veh->fuel_capacity(itype_battery), false);
    REQUIRE(veh->fuel_left(itype_battery) == veh->fuel_capacity(itype_battery));
    return *veh;
}

/// True while the vehicle obstacle at pos stands at full hp.
auto vehicle_obstacle_intact(const tripoint_bub_ms& pos) -> bool {
    const auto obstacle = get_map().veh_at(pos).obstacle_at_part();
    if (!obstacle) { return false; }
    const auto& part = obstacle->part();
    return !part.is_broken() && part.hp() == part.info().durability;
}

} // namespace

/// Issue 867: a vehicle with a running minireactor and a full battery stopped at its own battery.
/// It did not charge a vehicle or a grid on its jumper cable. The test fills the reactor vehicle's
/// battery, links it with jumper cable parts (as the cable item use does), and runs one
/// vehicle::power_parts turn. The empty battery on the other side must gain charge.
TEST_CASE(
    "issue_867_minireactor_charges_cable_connected_vehicle_and_grid",
    "[verify_closable][issue_867]") {
    clear_all_state();
    build_test_map(ter_id("t_pavement"));
    auto& here = get_map();

    SECTION("connected vehicle") {
        auto& source = add_reactor_vehicle(here, tripoint_bub_ms(10, 10, 0));
        auto* const target = here.add_vehicle(
            vproto_id("reactor_test"), tripoint_bub_ms(16, 10, 0), 0_degrees, 0, 0);
        REQUIRE(target != nullptr);
        auto& target_reactor = target->part(target->reactors.front());
        target_reactor.ammo_unset();
        target_reactor.enabled = false;
        target->discharge_battery(target->fuel_left(itype_battery), false);
        REQUIRE(target->fuel_left(itype_battery) == 0);

        // Same part setup as the cable item when it links two vehicles (iuse.cpp).
        const auto cable_id = vpart_id("jumper_cable");
        const auto source_mount = tripoint_mnt_veh();
        const auto target_mount = tripoint_mnt_veh();
        auto source_cable =
            vehicle_part(cable_id, source_mount, item::spawn("jumper_cable"), &source);
        source_cable.target.first = target->abs_ms_location();
        source_cable.target.second = target->abs_ms_location();
        REQUIRE(source.install_part(source_mount, std::move(source_cable)) >= 0);
        auto target_cable =
            vehicle_part(cable_id, target_mount, item::spawn("jumper_cable"), target);
        target_cable.target.first = source.abs_ms_location();
        target_cable.target.second = source.abs_ms_location();
        REQUIRE(target->install_part(target_mount, std::move(target_cable)) >= 0);

        source.power_parts();

        CHECK(source.fuel_left(itype_battery) == source.fuel_capacity(itype_battery));
        CHECK(target->fuel_left(itype_battery) > 0);
    }

    SECTION("connected grid battery") {
        clear_grid_connections(here);
        auto& source = add_reactor_vehicle(here, tripoint_bub_ms(10, 10, 0));
        const auto connector_pos = tripoint_bub_ms(13, 10, 0);
        const auto battery_pos = tripoint_bub_ms(14, 10, 0);
        const auto connector_abs = map_local_to_abs(here, connector_pos);
        const auto battery_abs = map_local_to_abs(here, battery_pos);
        here.furn_set(connector_pos, f_cable_connector);
        here.furn_set(battery_pos, f_battery);
        auto* const connector = active_tiles::furn_at<vehicle_connector_tile>(connector_abs);
        auto* const battery = active_tiles::furn_at<battery_tile>(battery_abs);
        REQUIRE(connector != nullptr);
        REQUIRE(battery != nullptr);
        REQUIRE(battery->get_resource() == 0);

        // Same part setup as the cable item when it links a vehicle to a grid connector.
        const auto mount = tripoint_mnt_veh();
        auto cable =
            vehicle_part(vpart_id("jumper_cable"), mount, item::spawn("jumper_cable"), &source);
        cable.target.first = connector_abs;
        cable.target.second = connector_abs;
        cable.set_flag(vehicle_part::targets_grid);
        connector->connected_vehicles.clear();
        connector->connected_vehicles.emplace_back(source.abs_ms_location());
        REQUIRE(source.install_part(mount, std::move(cable)) >= 0);
        auto& grid = get_distribution_grid_tracker().grid_at(connector_abs);
        REQUIRE(&grid == &get_distribution_grid_tracker().grid_at(battery_abs));

        source.power_parts();

        CHECK(source.fuel_left(itype_battery) == source.fuel_capacity(itype_battery));
        CHECK(battery->get_resource() > 0);
    }
}

/// Issue 1249: unloading a container that a faction owns was not theft.
/// The player unloads a plastic bag of chips owned by the Free Merchants while a Free Merchant NPC
/// watches from 3 tiles away. THIEF_MODE is set to steal without asking, as after the player
/// answers "Always" in the theft prompt. The faction must lose 1 likes_u, the same penalty as
/// eating owned food.
TEST_CASE(
    "issue_1249_unloading_faction_container_counts_as_theft", "[verify_closable][issue_1249]") {
    clear_all_state();
    build_test_map(ter_id("t_pavement"));
    set_time(calendar::turn_zero + 12_hours);
    auto& here = get_map();
    auto& you = get_avatar();
    g->place_player(tripoint_bub_ms(60, 60, 0));
    you.recalc_sight_limits();
    const auto owners = faction_id("free_merchants");
    auto& guard = spawn_npc(you.bub_pos() + point(3, 0), "test_talker");
    guard.set_fac(owners);
    REQUIRE(guard.sees(you.bub_pos()));

    auto bag = item::spawn("bag_plastic");
    bag->put_in(item::spawn("chips"));
    bag->set_owner(owners);
    auto* const bag_ptr = bag.get();
    here.add_item(you.bub_pos() + point_south, std::move(bag));
    REQUIRE_FALSE(bag_ptr->contents.empty());

    you.set_value("THIEF_MODE", "THIEF_STEAL");
    you.set_value("THIEF_MODE_KEEP", "YES");
    auto* const fac = g->faction_manager_ptr->get(owners);
    REQUIRE(fac != nullptr);
    const auto likes_before = fac->likes_u;

    REQUIRE(avatar_funcs::unload_item(you, *bag_ptr));

    CHECK(bag_ptr->contents.empty());
    CHECK(fac->likes_u == likes_before - 1);
}

/// Issue 1249 asks that the guards accost the player after an unload, as they do after a pickup.
/// Picking up an owned item makes one witness chase the player for the goods
/// (NPCATT_RECOVER_GOODS). Same setup as the test above. After the unload, a Free Merchant
/// witness must have that attitude.
TEST_CASE(
    "issue_1249_unloading_faction_container_makes_witness_recover_goods",
    "[verify_closable][issue_1249]") {
    clear_all_state();
    build_test_map(ter_id("t_pavement"));
    set_time(calendar::turn_zero + 12_hours);
    auto& here = get_map();
    auto& you = get_avatar();
    g->place_player(tripoint_bub_ms(60, 60, 0));
    you.recalc_sight_limits();
    const auto owners = faction_id("free_merchants");
    auto& guard = spawn_npc(you.bub_pos() + point(3, 0), "test_talker");
    guard.set_fac(owners);
    REQUIRE(guard.sees(you.bub_pos()));

    auto bag = item::spawn("bag_plastic");
    bag->put_in(item::spawn("chips"));
    bag->set_owner(owners);
    auto* const bag_ptr = bag.get();
    here.add_item(you.bub_pos() + point_south, std::move(bag));

    you.set_value("THIEF_MODE", "THIEF_STEAL");
    you.set_value("THIEF_MODE_KEEP", "YES");

    REQUIRE(avatar_funcs::unload_item(you, *bag_ptr));

    CHECK(guard.get_attitude() == NPCATT_RECOVER_GOODS);
}

/// Issue 1340: monsters did not bash vehicles. A player hid behind a closed vehicle door and a
/// zombie never smashed it. The player stands in a ring of walls whose only gap holds a one-tile
/// vehicle (door, windshield, or metal board). A zombie two tiles east gets the player as its goal
/// and takes its normal turns (monster::move) for up to 300 turns. The vehicle obstacle must lose
/// hp, which shows that the zombie bashes it.
TEST_CASE("issue_1340_zombie_bashes_vehicle_obstacle", "[verify_closable][issue_1340]") {
    const auto [vehicle_proto, obstacle_name] = GENERATE(table<std::string, std::string>({
        {"test_vc_door_tile", "door"},
        {"test_vc_windshield_tile", "windshield"},
        {"test_vc_board_tile", "board"},
    }));
    CAPTURE(obstacle_name);
    clear_all_state();
    build_test_map(ter_id("t_pavement"));
    auto& here = get_map();
    auto& you = get_avatar();
    const auto player_pos = tripoint_bub_ms(60, 60, 0);
    g->place_player(player_pos);
    for (const auto& p : here.points_in_radius(player_pos, 1)) {
        if (p != player_pos && p != player_pos + point_east) { here.ter_set(p, ter_id("t_wall")); }
    }
    const auto obstacle_pos = player_pos + point_east;
    REQUIRE(here.add_vehicle(vproto_id(vehicle_proto), obstacle_pos, 0_degrees, 0, 0) != nullptr);
    REQUIRE(vehicle_obstacle_intact(obstacle_pos));

    auto& zombie = spawn_test_monster("mon_zombie", player_pos + point(2, 0));
    zombie.anger = 100;
    zombie.set_moves(0);
    for (auto turn = 0; turn < 300 && vehicle_obstacle_intact(obstacle_pos); ++turn) {
        zombie.mod_moves(zombie.get_speed());
        for (auto step = 0; step < 10 && zombie.moves > 0; ++step) {
            zombie.anger = 100;
            zombie.set_dest(you.bub_pos());
            zombie.move();
        }
    }

    CHECK_FALSE(vehicle_obstacle_intact(obstacle_pos));
}

/// Issue 1545: there was no way to stop bleeding without bandages. The pause action ('.') now
/// presses on bleeding wounds. The player bleeds on the left arm and pauses with empty hands.
/// Each pause removes 5 turns plus 10 turns per first aid level from the bleed. Enough pauses end
/// the bleed.
TEST_CASE("issue_1545_pausing_applies_pressure_to_bleeding", "[verify_closable][issue_1545]") {
    clear_all_state();
    build_test_map(ter_id("t_pavement"));
    auto& you = get_avatar();
    g->place_player(tripoint_bub_ms(60, 60, 0));
    const auto arm = bodypart_str_id("arm_l");
    REQUIRE_FALSE(you.is_armed());

    SECTION("one pause shortens the bleed by the first aid amount") {
        for (const auto firstaid : {0, 2}) {
            CAPTURE(firstaid);
            you.remove_effect(effect_bleed);
            you.set_skill_level(skill_firstaid, firstaid);
            you.add_effect(effect_bleed, 10_minutes, arm);
            REQUIRE(you.get_effect(effect_bleed, arm).get_duration() == 10_minutes);

            character_funcs::do_pause(you);

            CHECK(you.get_effect(effect_bleed, arm).get_duration()
                  == 10_minutes - 5_turns - 10_turns * firstaid);
        }
    }

    SECTION("repeated pauses stop the bleed") {
        you.set_skill_level(skill_firstaid, 0);
        you.add_effect(effect_bleed, 20_turns, arm);
        for (auto i = 0; i < 4; ++i) { character_funcs::do_pause(you); }
        you.process_effects();

        CHECK_FALSE(you.has_effect(effect_bleed, arm));
    }
}

/// Issue 1562: microwaves could only be scrapped. The player now plugs a microwave into a grid
/// with the "Plug In Microwave" construction. The test runs that construction on a tile next to the
/// player, with a grid battery 10 tiles away charged to 500. The finished furniture must be the
/// grid microwave, the crafting inventory must hold its plugged-in microwave tool with the grid
/// charge, and cooked meat (surface heat, which a multi-cooker satisfies) must become craftable
/// from a pot and raw meat. Without the microwave the same pot and meat cannot be cooked.
TEST_CASE("issue_1562_plugged_microwave_cooks_food", "[verify_closable][issue_1562]") {
    clear_all_state();
    build_test_map(ter_id("t_floor"));
    auto& here = get_map();
    auto& you = get_avatar();
    const auto start_pos = tripoint_bub_ms(60, 60, 0);
    you.setpos(start_pos);
    clear_avatar();
    clear_grid_connections(here);
    here.furn_set(start_pos + point(10, 0), f_battery);
    auto& grid = get_distribution_grid_tracker().grid_at(
        map_local_to_abs(here, start_pos + point(10, 0)));
    REQUIRE_FALSE(grid.empty());
    const auto microwave_pos = start_pos + point_east;
    auto microwave_abs = map_local_to_abs(here, microwave_pos);
    REQUIRE(&grid == &get_distribution_grid_tracker().grid_at(microwave_abs));
    grid.mod_resource(500);
    REQUIRE(grid.get_resource() == 500);

    here.add_item(start_pos, item::spawn("pot"));
    here.add_item(start_pos, item::spawn("meat"));
    const auto& cooked_meat = *recipe_id("meat_cooked");
    const auto can_cook = [&]() {
        you.invalidate_crafting_inventory();
        return cooked_meat.deduped_requirements()
            .can_make_with_inventory(you.crafting_inventory(), cooked_meat.get_component_filter());
    };
    REQUIRE_FALSE(can_cook());

    // Same steps as place_construction once the player picks the tile.
    const auto& con = construction_str_id("constr_gridmicrowave").obj();
    REQUIRE(con.post_furniture == furn_str_id("f_gridmicrowave"));
    you.i_add(item::spawn("microwave"));
    you.invalidate_crafting_inventory();
    REQUIRE(player_can_build(you, you.crafting_inventory(), con));
    REQUIRE(can_construct(con, microwave_pos));
    auto pc = std::make_unique<partial_con>(microwave_pos, here.get_bound_dimension());
    pc->id = con.id.id();
    here.partial_con_set(microwave_pos, std::move(pc));
    complete_construction(you, microwave_abs);
    REQUIRE(here.furn(microwave_pos) == furn_str_id("f_gridmicrowave"));

    you.invalidate_crafting_inventory();
    CHECK(you.crafting_inventory().has_charges(itype_id("fake_microwave"), 500));
    CHECK(can_cook());
}

/// Issue 1592: farm houses had no grid link between z-levels, so a solar panel on the roof could
/// not feed a battery on the ground floor. A comment reports the same for the cathedral roof.
/// The test places each farm special with the ELECTRIC_GRID flag, and the cathedral, on an
/// overmap area with no grid links. For every placed tile above or below ground level, the tile
/// at z 0 in the same column must be in its electric grid. Isherwood Farms has no ELECTRIC_GRID
/// flag by design and is not checked.
TEST_CASE("issue_1592_farm_buildings_link_grid_across_z_levels", "[verify_closable][issue_1592]") {
    const auto special_id = overmap_special_id(GENERATE(
        "farm_abandoned", "Farm_2side", "Farm", "Farm_stills", "farm_horse", "farm_lot_wired_2x3",
        "farm_lot_empty_3x2", "farm_lot_forest", "farm_lot_2x4", "St_Johns_farm", "Apple Orchard",
        "Dairy Farm", "tree farm", "cathedral"));
    CAPTURE(special_id.str());
    REQUIRE(special_id.is_valid());
    clear_all_state();
    auto& om = ACTIVE_OVERMAP_BUFFER.get(point_abs_om());
    const auto origin = tripoint_om_omt(90, 90, 0);
    for (const auto x : std::views::iota(origin.x() - 40, origin.x() + 41)) {
        for (const auto y : std::views::iota(origin.y() - 40, origin.y() + 41)) {
            for (const auto z : std::views::iota(-2, 8)) {
                om.set_electric_grid_connections(tripoint_om_omt(x, y, z), {});
            }
        }
    }

    const auto placed =
        om.place_special(*special_id, origin, om_direction::type::north, city{}, false, true);
    REQUIRE_FALSE(placed.empty());

    const auto to_abs = [&](const tripoint_om_omt& p) { return project_combine(om.pos(), p); };
    auto checked = 0;
    for (const auto& p : placed) {
        if (p.z() == 0) { continue; }
        const auto ground = tripoint_om_omt(p.xy(), 0);
        if (std::ranges::find(placed, ground) == placed.end()) { continue; }
        CAPTURE(p);
        const auto grid = ACTIVE_OVERMAP_BUFFER.electric_grid_at(to_abs(p));
        CHECK(grid.contains(to_abs(ground)));
        ++checked;
    }
    CHECK(checked > 0);
}
