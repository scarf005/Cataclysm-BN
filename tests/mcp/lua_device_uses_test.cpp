#include "artifact.h"
#include "avatar.h"
#include "calendar.h"
#include "cata_utility.h"
#include "catch/catch.hpp"
#include "coordinates.h"
#include "debug.h"
#include "fluid_grid.h"
#include "fork_cases.h"
#include "game.h"
#include "game_client/client_memory.h"
#include "game_constants.h"
#include "init.h"
#include "input.h"
#include "item.h"
#include "item_factory.h"
#include "itype.h"
#include "iuse.h"
#include "json.h"
#include "loading_ui.h"
#include "map/field.h"
#include "map/field_type.h"
#include "map/map.h"
#include "map/mapbuffer_registry.h"
#include "map/mapdata.h"
#include "map_helpers.h"
#include "mcp/client_screen_support.h"
#include "monster.h"
#include "overmap/overmapbuffer.h"
#include "overmap/overmapbuffer_registry.h"
#include "state_helpers.h"
#include "type_id.h"
#include "vehicle/veh_type.h"
#include "vehicle/vehicle.h"
#include "vehicle/vehicle_part.h"
#include "vehicle/vpart_position.h"
#include "vehicle/vpart_range.h"
#include "world.h"

#include <algorithm>
#include <string>
#include <vector>

namespace {

const auto effect_stunned = efftype_id("stunned");

auto start_state() -> avatar& {
    clear_all_state();
    calendar::turn = calendar::turn_zero + 12_hours;
    return get_avatar();
}

auto give(const std::string& id) -> item& {
    return get_avatar().i_add(item::spawn(itype_id(id), calendar::turn));
}

struct use_options {
    item& tool;
    std::string name;
    std::string keys = {};
    tripoint_bub_ms pos = get_avatar().bub_pos();
};

/// Runs one use of the tool, pressing `keys` at its prompts and then cancelling.
auto use(const use_options& opts) -> int {
    const auto screen = client_screen_test::screen_guard{};
    auto reads = std::size_t{0};
    game_client::memory::set_input_provider([&](const int /*timeout*/) {
        const auto key = reads < opts.keys.size() ? static_cast<int>(opts.keys[reads]) : KEY_ESCAPE;
        REQUIRE(++reads < opts.keys.size() + 10);
        return input_event(key, input_event_t::keyboard);
    });
    const auto used = item_controller->usage_from_string(opts.name).call(
        get_avatar(), opts.tool, false, opts.pos);
    game_client::memory::set_input_provider({});
    return used;
}

/// Lets the item do what it does on each turn while it is active.
auto tick(item& tool, const std::string& name) -> void {
    auto& you = get_avatar();
    item_controller->usage_from_string(name).call(you, tool, true, you.bub_pos());
}

auto count_parts(const vehicle& veh, const std::string& id) -> std::size_t {
    const auto parts = veh.get_all_parts();
    return std::count_if(parts.begin(), parts.end(), [&](const vpart_reference& part) {
        return part.info().get_id() == vpart_id(id);
    });
}

/// A vehicle that is one tile large.
auto put_vehicle(const tripoint_bub_ms& pos) -> vehicle& {
    auto* const placed =
        get_map().add_vehicle(vproto_id("test_explosion_vehicle"), pos, 0_degrees, 0, 0);
    REQUIRE(placed != nullptr);
    return *placed;
}

} // namespace

/// A lit firecracker hisses for its last turns and goes off when it is empty. Without fire nobody
/// can light it, and a lit one does not start again.
TEST_CASE("a firecracker needs fire and burns down", "[iuse][lua]") {
    start_state();
    auto& cracker = give("test_firecracker");
    CHECK(use({.tool = cracker, .name = "FIRECRACKER"}) == 0);
    CHECK(cracker.typeId() == itype_id("test_firecracker"));

    give("test_lighter").charges = 10;
    use({.tool = cracker, .name = "FIRECRACKER"});
    REQUIRE(cracker.is_active());
    CHECK(cracker.charges == 2);
    CHECK(use({.tool = cracker, .name = "FIRECRACKER_ACT"}) == 0);
    tick(cracker, "FIRECRACKER_ACT");
    CHECK(cracker.charges == 2);
}

/// Smashing a lit molotov in hand asks first. A no keeps it, and a yes sets the tiles around on
/// fire.
TEST_CASE("a molotov in hand burns only after a yes", "[iuse][lua]") {
    auto& you = start_state();
    auto& here = get_map();
    auto& molotov = give("test_molotov_lit");
    const auto burning = [&] {
        const auto tiles = here.points_in_radius(you.bub_pos(), 1);
        return std::count_if(tiles.begin(), tiles.end(), [&](const tripoint_bub_ms& tile) {
            return here.get_field(tile, fd_fire) != nullptr;
        });
    };
    CHECK(use({.tool = molotov, .name = "MOLOTOV_LIT", .keys = "N"}) == 0);
    CHECK(burning() == 0);
    CHECK(use({.tool = molotov, .name = "MOLOTOV_LIT", .keys = "Y"}) == 1);
    CHECK(burning() == 9);
}

/// The incendiary grenade does nothing but tick until its charges are gone.
TEST_CASE("an incendiary grenade burns when it is empty", "[iuse][lua]") {
    auto& you = start_state();
    auto& here = get_map();
    auto& grenade = *item::spawn_temporary("test_fire_grenade");
    tick(grenade, "GRENADE_INC_ACT");
    CHECK(here.get_field(you.bub_pos(), fd_incendiary) == nullptr);
    grenade.charges = 0;
    tick(grenade, "GRENADE_INC_ACT");
    CHECK(here.get_field(you.bub_pos() + point(2, 2), fd_incendiary) != nullptr);
}

/// An active mask uses its filter only in gas, and stops protecting when the filter is empty. Its
/// description says so.
TEST_CASE("a gas mask uses its filter in gas", "[iuse][lua]") {
    auto& you = start_state();
    auto& here = get_map();
    auto& mask = give("test_gas_mask");
    REQUIRE(you.wear_possessed(mask, false));
    CHECK(mask.info_string().find("environmental hazards") != std::string::npos);

    mask.charges = 1;
    use({.tool = mask, .name = "GASMASK"});
    REQUIRE(mask.is_active());
    CHECK(mask.get_var("overwrite_env_resist", 0.0) > 0.0);
    tick(mask, "GASMASK");
    CHECK(mask.get_var("gas_absorbed", 0.0) == 0.0);

    here.add_field(you.bub_pos(), fd_toxic_gas, 1);
    REQUIRE(here.field_at(you.bub_pos()).find_field(fd_toxic_gas)->get_gas_absorption_factor() > 0);
    for (auto turn = 0; turn < 100 && mask.charges > 0; ++turn) { tick(mask, "GASMASK"); }
    CHECK(mask.charges == 0);
    CHECK_FALSE(mask.is_active());
    CHECK(mask.get_var("overwrite_env_resist", -1.0) == 0.0);
}

/// Only someone who wears the tank can open its valve, and closing it brings back the same tank.
TEST_CASE("a scuba tank opens only when worn", "[iuse][lua]") {
    auto& you = start_state();
    auto& tank = give("test_scuba_tank");
    REQUIRE(tank.charges > 0);
    use({.tool = tank, .name = "DIVE_TANK"});
    CHECK_FALSE(tank.is_active());

    REQUIRE(you.wear_possessed(tank, false));
    use({.tool = tank, .name = "DIVE_TANK"});
    CHECK(tank.is_active());
    CHECK(tank.typeId() == itype_id("test_scuba_tank_on"));
    use({.tool = tank, .name = "DIVE_TANK"});
    CHECK_FALSE(tank.is_active());
    CHECK(tank.typeId() == itype_id("test_scuba_tank"));
}

/// Both uses turn a flag of the item on and off. The one for UPS works on any item, even if its
/// type does not have that use.
TEST_CASE("the toggles turn flags on and off", "[iuse][lua]") {
    auto& you = start_state();
    auto& rock = give("test_rock");
    you.invoke_item(&rock, "TOGGLE_UPS_CHARGING");
    CHECK(rock.has_flag(flag_id("USE_UPS")));
    you.invoke_item(&rock, "TOGGLE_UPS_CHARGING");
    CHECK_FALSE(rock.has_flag(flag_id("USE_UPS")));
    use({.tool = rock, .name = "TOGGLE_HEATS_FOOD"});
    CHECK(rock.has_flag(flag_id("HEATS_FOOD")));
    use({.tool = rock, .name = "TOGGLE_HEATS_FOOD"});
    CHECK_FALSE(rock.has_flag(flag_id("HEATS_FOOD")));
}

/// Of two equal animals the cage takes the one on the chosen side. Cancelling takes none, and a
/// second animal cannot get in. The cage then opens on the chosen tile, unless something stands
/// there.
TEST_CASE("a cage takes the chosen animal and lets it out", "[iuse][lua][monster]") {
    auto& you = start_state();
    const auto east = you.bub_pos() + point_east;
    const auto west = you.bub_pos() + point_west;
    auto& east_pet = spawn_test_monster("mon_test_tiny", east);
    auto& west_pet = spawn_test_monster("mon_test_tiny", west);
    east_pet.friendly = -1;
    west_pet.friendly = -1;
    auto& cage = give("test_cage");
    const auto handle = [&](const std::string& keys) {
        use({.tool = cage, .name = "CAPTURE_MONSTER_ACT", .keys = keys});
    };

    handle("");
    CHECK_FALSE(cage.has_var("contained_name"));
    handle("h");
    CHECK(cage.has_var("contained_name"));
    CHECK(g->critter_at<monster>(west) == nullptr);
    REQUIRE(g->critter_at<monster>(east) != nullptr);

    handle("l");
    CHECK(cage.has_var("contained_name"));
    handle("h");
    CHECK_FALSE(cage.has_var("contained_name"));
    CHECK(g->critter_at<monster>(west) != nullptr);
}

/// The cable remembers its first end between two uses. It then becomes a part of both vehicles,
/// and one alone cannot be both ends.
TEST_CASE("a cable joins two vehicles", "[iuse][lua][vehicle]") {
    auto& you = start_state();
    auto& east = put_vehicle(you.bub_pos() + point_east);
    auto& west = put_vehicle(you.bub_pos() + point_west);
    auto& cable = give("test_jumper_cable");
    const auto plug = [&](const std::string& keys) {
        return use({.tool = cable, .name = "CABLE_ATTACH", .keys = keys});
    };

    CHECK(plug("") == 0);
    CHECK_FALSE(cable.has_var("p1"));
    // Without a cable charger the first entry is disabled and has no key.
    CHECK(plug("1l") == 0);
    CHECK(cable.get_var("p1", 0.0) == state_vehicle);
    CHECK(cable.is_active());

    // The menu now starts with the entry that detaches the cable.
    CHECK(plug("2l") == 0);
    CHECK_FALSE(cable.has_var("p2"));
    CHECK(count_parts(east, "test_jumper_cable") == 0);

    CHECK(plug("2h") == 1);
    CHECK(count_parts(east, "test_jumper_cable") == 1);
    CHECK(count_parts(west, "test_jumper_cable") == 1);
}

/// If the vehicle at the first end is gone, the tow cable comes loose and stays whole.
TEST_CASE("a tow cable comes loose if its vehicle is gone", "[iuse][lua][vehicle]") {
    auto& you = start_state();
    auto& east = put_vehicle(you.bub_pos() + point_east);
    auto& west = put_vehicle(you.bub_pos() + point_west);
    auto& cable = give("test_tow_cable");
    CHECK(use({.tool = cable, .name = "TOW_ATTACH", .keys = "1l"}) == 0);
    REQUIRE(cable.get_var("p1", 0.0) == state_vehicle);
    get_map().destroy_vehicle(&east);

    CHECK(use({.tool = cable, .name = "TOW_ATTACH", .keys = "2h"}) == 0);
    CHECK_FALSE(cable.has_var("p1"));
    CHECK(count_parts(west, "test_tow_cable") == 0);
}

/// Cancelling at the direction, or at the question whether to pay, joins no fluid grids. Neither
/// does a try without the parts for it. The report of an empty grid runs without an error.
TEST_CASE("a fluid grid stays apart without parts", "[iuse][lua]") {
    auto& you = start_state();
    auto& tool = give("test_rock");
    const auto here = project_to<coords::omt>(you.abs_pos());
    fluid_grid::load(get_map());
    const auto message = capture_debugmsg_during([&] {
        for (const auto* const keys : {"", "1", "1Y"}) {
            use({.tool = tool, .name = "MODIFY_FLUID_GRID_CONNECTIONS", .keys = keys});
            CHECK(fluid_grid::grid_connectivity_at(here).empty());
        }
        use({.tool = tool, .name = "REPORT_FLUID_GRID_CONNECTIONS"});
    });
    CHECK(message.empty());
}

/// Of two equal cars the player steers the chosen one. The control turns itself off once the car
/// is lost.
TEST_CASE("a radio control steers the chosen car", "[iuse][lua]") {
    auto& you = start_state();
    auto& here = get_map();
    auto& control = give("test_radio_control");
    control.ammo_set(itype_id("battery"), 50);
    const auto press = [&](const std::string& keys) {
        use({.tool = control, .name = "RADIOCONTROL", .keys = keys});
    };
    press("1");
    CHECK_FALSE(control.is_active());

    const auto places =
        std::vector<tripoint_bub_ms>{you.bub_pos() + point(2, 0), you.bub_pos() + point(5, 0)};
    for (const auto& place : places) {
        here.add_item_or_charges(place, item::spawn("test_radio_car_on", calendar::turn));
    }
    press("1");
    CHECK_FALSE(control.is_active());
    press("11");
    CHECK(control.is_active());
    const auto steered = you.get_value("remote_controlling");
    const auto as_text = [](const tripoint_bub_ms& pos) {
        return "[" + std::to_string(pos.x()) + "," + std::to_string(pos.y()) + ","
             + std::to_string(pos.z()) + "]";
    };
    press("1");
    CHECK(you.get_value("remote_controlling").empty());
    press("12");
    const auto other = you.get_value("remote_controlling");
    CHECK(steered != other);
    for (const auto& text : {steered, other}) {
        CHECK((text == as_text(places[0]) || text == as_text(places[1])));
    }

    you.remove_value("remote_controlling");
    tick(control, "RADIOCONTROL");
    CHECK_FALSE(control.is_active());
}

/// Without a vehicle to control, the remote says that it lost contact and turns off.
TEST_CASE("a vehicle remote turns off without its vehicle", "[iuse][lua][vehicle]") {
    auto& you = start_state();
    auto& remote = give("test_vehicle_remote");
    remote.ammo_set(itype_id("battery"), 50);
    remote.activate();
    you.view_offset = tripoint_rel_ms(3, 0, 0);
    g->setremoteveh(nullptr);
    tick(remote, "REMOTEVEH");
    CHECK_FALSE(remote.is_active());
    CHECK(you.view_offset == tripoint_rel_ms::zero());
    CHECK(use({.tool = remote, .name = "REMOTEVEH", .keys = "1"}) == 0);
    CHECK_FALSE(remote.is_active());
}

/// An artifact runs the effects that its type lists, and only those.
TEST_CASE("an artifact runs the effects of its type", "[iuse][lua][artifact]") {
    auto& you = start_state();
    auto type = it_artifact_tool();
    type.artifact->effects_activated = {AEA_PARALYZE, AEA_ADRENALINE};
    type.tool->charges_per_use = 0;
    item_controller->add_item_type(type);
    auto& artifact = give(type.get_id().str());
    auto slowed = false;
    auto excited = false;
    for (auto i = 0; i < 100 && !(slowed && excited); ++i) {
        const auto moves = you.get_moves();
        artifact.type->invoke(you, artifact, you.bub_pos(), "ARTIFACT");
        slowed = slowed || you.get_moves() <= moves - 50;
        excited = excited || you.has_effect(efftype_id("adrenaline"));
    }
    CHECK(slowed);
    CHECK(excited);
    CHECK(you.get_pain() == 0);
}

/// The stun reaches a square of 8 tiles around the user. A monster in its corner feels it, and one
/// a tile farther does not. Another floor is out of reach.
TEST_CASE("an artifact stuns the monsters in a square", "[iuse][lua][artifact]") {
    auto& you = start_state();
    auto type = it_artifact_tool();
    type.artifact->effects_activated = {AEA_CONFUSED};
    item_controller->add_item_type(type);
    auto& artifact = give(type.get_id().str());
    auto& corner = spawn_test_monster("mon_test_tiny", you.bub_pos() + point(8, 8));
    auto& outside = spawn_test_monster("mon_test_tiny", you.bub_pos() + point(9, 0));
    auto& above = spawn_test_monster("mon_test_tiny", you.bub_pos() + tripoint(1, 0, 1));
    use({.tool = artifact, .name = "ARTIFACT"});
    CHECK(corner.has_effect(effect_stunned));
    CHECK_FALSE(outside.has_effect(effect_stunned));
    CHECK_FALSE(above.has_effect(effect_stunned));
}

/// Every effect that an artifact can have must exist in Lua. An unknown one stops with an error,
/// which this turns into a failure.
TEST_CASE("every artifact effect runs", "[iuse][lua][artifact]") {
    for (const auto effect :
         {AEA_STORM,     AEA_FIREBALL,  AEA_ADRENALINE, AEA_MAP,     AEA_BLOOD,
          AEA_FATIGUE,   AEA_ACIDBALL,  AEA_PULSE,      AEA_HEAL,    AEA_CONFUSED,
          AEA_ENTRANCE,  AEA_BUGS,      AEA_TELEPORT,   AEA_LIGHT,   AEA_GROWTH,
          AEA_HURTALL,   AEA_RADIATION, AEA_PAIN,       AEA_MUTATE,  AEA_PARALYZE,
          AEA_FIRESTORM, AEA_ATTENTION, AEA_TELEGLOW,   AEA_NOISE,   AEA_SCREAM,
          AEA_DIM,       AEA_FLASH,     AEA_VOMIT,      AEA_SHADOWS, AEA_STAMINA_EMPTY,
          AEA_FUN}) {
        CAPTURE(static_cast<int>(effect));
        start_state();
        auto type = it_artifact_tool();
        type.artifact->effects_activated = {effect};
        item_controller->add_item_type(type);
        auto& artifact = give(type.get_id().str());
        const auto message = capture_debugmsg_during([&] {
            use({.tool = artifact, .name = "ARTIFACT"});
        });
        CHECK(message.empty());
    }
}

/// A debug grenade does one of six things by chance. This sets off so many that each happens, and
/// one of them takes away mutations of the avatar.
TEST_CASE("each effect of a debug grenade runs", "[iuse][lua]") {
    auto& you = start_state();
    const auto mutations = {trait_id("test_preview_trait"), trait_id("test_preview_active_trait")};
    for (const auto& mutation : mutations) { you.set_mutation(mutation); }
    auto& grenade = *item::spawn_temporary("test_debug_grenade");
    grenade.charges = 0;
    const auto message = capture_debugmsg_during([&] {
        for (auto i = 0; i < 60; ++i) { grenade.type->tick(you, grenade, you.bub_pos()); }
    });
    CHECK(message.empty());
    CHECK(std::ranges::none_of(mutations, [&](const auto& it) { return you.has_trait(it); }));
}

/// The artifacts of a world name a use that Lua registers, so they load after the scripts. A world
/// with a saved artifact did not open again.
TEST_CASE("a saved artifact loads with the use that Lua gives it", "[iuse][lua][artifact][save]") {
    start_state();
    const auto file = std::string{"artifacts_test.gsav"};
    const auto reload = [](const std::string& artifacts) {
        // Squares and overmaps point into the data that the load drops.
        MAPBUFFER_REGISTRY.clear_all();
        get_active_overmapbuffer().clear();
        auto ui = loading_ui(false);
        const auto message = capture_debugmsg_during([&] {
            init::load_world_modfiles(ui, g->get_active_world(), artifacts);
        });
        get_active_overmapbuffer().clear();
        g->release_active_load_regions();
        g->m = map(g_mapsize);
        g->load_map(g->m.get_abs_sub());
        return message;
    };

    // The types hold functions of the scripts, so they must not outlive the data that a load drops.
    auto tool_id = itype_id{};
    auto armor_id = itype_id{};
    {
        auto tool = it_artifact_tool();
        tool.artifact->effects_activated = {AEA_ADRENALINE};
        tool.tool->charges_per_use = 0;
        item_controller->add_item_type(tool);
        const auto armor = it_artifact_armor();
        item_controller->add_item_type(armor);
        tool_id = tool.get_id();
        armor_id = armor.get_id();
        REQUIRE(g->get_active_world()->write_to_file(
            file,
            [&](std::ostream& out) {
                auto json = JsonOut(out, true);
                json.start_array();
                json.write(tool);
                json.write(armor);
                json.end_array();
            },
            "artifact file"));
    }
    const auto restore = on_out_of_scope([&] {
        if (leave_state()) { return; }
        clear_all_state();
        reload(SAVE_ARTIFACTS);
        clear_all_state();
    });

    // The second round reads what a save of the loaded artifacts wrote.
    for (const auto round : {1, 2}) {
        CAPTURE(round);
        CHECK(reload(file).empty());
        REQUIRE(tool_id.is_valid());
        CHECK(armor_id.is_valid());
        auto& you = start_state();
        auto& artifact = give(tool_id.str());
        REQUIRE(artifact.type->has_use());
        CHECK(artifact.type->can_use("ARTIFACT"));
        use({.tool = artifact, .name = "ARTIFACT"});
        CHECK(you.has_effect(efftype_id("adrenaline")));
        REQUIRE(save_artifacts(g->get_active_world(), file));
    }
}
