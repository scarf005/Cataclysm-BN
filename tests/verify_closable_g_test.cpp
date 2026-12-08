#include "../src/map/map.h"
#include "../src/vehicle/vehicle_part.h"
#include "../src/vehicle/vpart_position.h"
#include "avatar.h"
#include "calendar.h"
#include "catch/catch.hpp"
#include "coordinates.h"
#include "debug.h"
#include "game.h"
#include "game_inventory.h"
#include "item.h"
#include "item/digital_media.h"
#include "itype.h"
#include "map_helpers.h"
#include "monster.h"
#include "morale_types.h"
#include "npc.h"
#include "player_helpers.h"
#include "state_helpers.h"
#include "type_id.h"
#include "vehicle/veh_type.h"
#include "vehicle/vehicle.h"
#include "vehicle/vpart_range.h"
#include "weather/weather.h"

#include <algorithm>
#include <memory>
#include <optional>
#include <ranges>
#include <string>
#include <vector>

namespace {

const auto itype_battery = itype_id("battery");
const auto itype_plut_cell = itype_id("plut_cell");

/// Finds the index of the part with the given id in the vehicle's reactor list.
auto reactor_index(const vehicle& veh, const vpart_id& id) -> std::optional<int> {
    namespace ranges = std::ranges;
    const auto found = ranges::find_if(veh.reactors, [&](const auto index) {
        return veh.part_info(index).get_id() == id;
    });
    return found == veh.reactors.end() ? std::nullopt : std::optional<int>(*found);
}

/// Sets noon and clear weather so that outdoor tiles are lit.
auto set_clear_noon() -> void {
    get_weather().weather_override = weather_type_id("clear");
    set_time(calendar::turn_zero + 12_hours);
}

/// Rebuilds the map and visibility caches of a z-level the way a new turn does.
auto rebuild_vision(const int z) -> void {
    auto& here = get_map();
    here.invalidate_map_cache(z);
    here.build_map_cache(z);
    here.update_visibility_cache(z);
}

} // namespace

/// Issue 5020: with a minireactor and a plutonium generator on one vehicle, the reactor seemed to
/// make power with no fuel. The test vehicle carries both, the minireactor is on, the battery is
/// empty, and 300 turns of power pass in one power_parts call. With an empty minireactor the
/// battery gains only the generator's 333 W * 300 s = 99.9 kJ (99 or 100 units). With one
/// plutonium cell loaded the minireactor adds 100 more units and uses up the cell.
/// Toggling the minireactor without the generator is covered by tests/vehicle_power_test.cpp
/// "vehicle power with reactor and solar panels", section "vehicle with reactor and perpetual
/// plutonium generator".
TEST_CASE(
    "issue_5020_empty_minireactor_adds_no_power_beside_plutonium_generator",
    "[verify_closable][issue_5020]") {
    clear_all_state();
    build_test_map(ter_id("t_pavement"));
    auto& here = get_map();
    auto* veh = here.add_vehicle(
        vproto_id("reactor_plutonium_generator_test"), tripoint_bub_ms(60, 60, 0), 0_degrees, 0, 0);
    REQUIRE(veh != nullptr);
    const auto minireactor_index = reactor_index(*veh, vpart_id("minireactor"));
    const auto generator_index = reactor_index(*veh, vpart_id("vp_plut_generator"));
    REQUIRE(minireactor_index.has_value());
    REQUIRE(generator_index.has_value());
    REQUIRE(veh->part_info(*generator_index).epower == 333);

    auto& minireactor = veh->part(*minireactor_index);
    minireactor.ammo_unset();
    minireactor.enabled = true;
    veh->discharge_battery(veh->fuel_left(itype_battery));
    REQUIRE(veh->fuel_left(itype_battery) == 0);
    REQUIRE(veh->is_part_on(*minireactor_index));
    REQUIRE(veh->is_part_on(*generator_index));

    SECTION("an empty minireactor adds nothing") {
        veh->power_parts(300);

        CHECK(minireactor.ammo_remaining() == 0);
        CHECK(veh->fuel_left(itype_battery) >= 99);
        CHECK(veh->fuel_left(itype_battery) <= 100);
    }

    SECTION("a fueled minireactor adds its fuel's energy") {
        minireactor.ammo_set(itype_plut_cell, 1);
        REQUIRE(minireactor.ammo_remaining() == 1);

        veh->power_parts(300);

        CHECK(minireactor.ammo_remaining() == 0);
        CHECK(veh->fuel_left(itype_battery) >= 199);
        CHECK(veh->fuel_left(itype_battery) <= 200);
    }
}

/// Issue 5105: a monster below a staircase hit the player through the floor. The player stands
/// on t_stairs_down at z 0. Below is a closed 3x3 cell with no up stairs. The monster (the kreck
/// from the report, or a centipede with a bite special attack) stands directly or diagonally
/// below the player and takes its normal turns (monster::move, which runs melee and special
/// attacks) for 100 turns with the player as its goal. attack_at on the player's tile must fail,
/// the player keeps all hp, and the monster stays at z -1.
TEST_CASE(
    "issue_5105_monster_below_stairs_cannot_attack_through_floor",
    "[verify_closable][issue_5105]") {
    const auto monster_type =
        GENERATE(std::string("mon_kreck"), std::string("mon_centipede_small"));
    const auto offset = GENERATE(point_rel_ms(0, 0), point_rel_ms(1, 1));
    CAPTURE(monster_type, offset);
    clear_all_state();
    auto& here = get_map();
    auto& you = get_avatar();
    const auto player_pos = tripoint_bub_ms(60, 60, 0);
    const auto cell_center = player_pos + tripoint_below;
    for (const auto& p : here.points_in_radius(cell_center, 1)) {
        here.ter_set(p, ter_id("t_floor"));
    }
    here.ter_set(player_pos, ter_id("t_stairs_down"));
    clear_avatar();
    g->place_player(player_pos);
    for (const auto z : {-1, 0}) {
        here.invalidate_map_cache(z);
        here.build_map_cache(z);
    }

    auto& critter = spawn_test_monster(monster_type, cell_center + offset);
    REQUIRE(here.floor_between(critter.bub_pos(), player_pos));
    const auto hp_before = you.get_hp();

    CHECK_FALSE(critter.attack_at(player_pos));

    critter.set_moves(0);
    for (auto turn = 0; turn < 100; ++turn) {
        critter.mod_moves(critter.get_speed());
        for (auto step = 0; step < 10 && critter.moves > 0; ++step) {
            critter.anger = 100;
            critter.set_dest(you.bub_pos());
            critter.move();
        }
    }

    CHECK(you.get_hp() == hp_before);
    CHECK(critter.bub_pos().z() == -1);
}

/// Issue 5367: NPCs on a boat over deep water were drawn only when adjacent, as if underwater.
/// A raft floats on deep water and the player stands on dirt 4 tiles from the raft tile the NPC
/// boards. The NPC swims next to the raft, already flagged underwater, and steps onto the raft
/// with npc::move_to. Once aboard it must not be underwater and the player must see it. The seat
/// tile has a BOARDABLE part. The other raft tiles only hold a frame and a raft board, which is
/// still a deck the NPC can stand on, so both kinds of tile are checked.
TEST_CASE(
    "issue_5367_npc_aboard_boat_over_deep_water_is_visible", "[verify_closable][issue_5367]") {
    namespace ranges = std::ranges;
    const auto boardable_tile = GENERATE(true, false);
    CAPTURE(boardable_tile);
    clear_all_state();
    build_water_test_map(ter_id("t_water_dp"), ter_id("t_water_cube"), ter_id("t_lake_bed"));
    set_clear_noon();
    auto& here = get_map();
    auto& you = get_avatar();

    auto* raft = here.add_vehicle(vproto_id("raft"), tripoint_bub_ms(60, 60, 0), 0_degrees, 0, 0);
    REQUIRE(raft != nullptr);
    auto tiles = std::vector<tripoint_bub_ms>{};
    for (const auto& vp : raft->get_all_parts()) {
        const auto pos = vp.pos();
        const auto boardable = here.veh_at(pos).part_with_feature(VPFLAG_BOARDABLE, true);
        if (boardable.has_value() == boardable_tile && !ranges::contains(tiles, pos)) {
            tiles.push_back(pos);
        }
    }
    REQUIRE_FALSE(tiles.empty());
    const auto deck = tiles.front();

    auto start = std::optional<tripoint_bub_ms>{};
    for (const auto& p : here.points_in_radius(deck, 1)) {
        if (p.y() == deck.y() && !here.veh_at(p) && here.ter(p) == ter_id("t_water_dp")) {
            start = p;
        }
    }
    REQUIRE(start.has_value());

    const auto away = start->x() < deck.x() ? -4 : 4;
    const auto player_pos = tripoint_bub_ms(deck.x() + away, deck.y(), 0);
    REQUIRE_FALSE(here.veh_at(player_pos));
    here.ter_set(player_pos, ter_id("t_dirt"));
    clear_avatar();
    g->place_player(player_pos);
    REQUIRE_FALSE(you.is_underwater());

    auto& swimmer = spawn_npc(*start, "test_talker");
    swimmer.set_underwater(true);
    rebuild_vision(0);

    swimmer.set_moves(100);
    swimmer.move_to(deck);
    REQUIRE(swimmer.bub_pos() == deck);
    rebuild_vision(0);

    CHECK_FALSE(swimmer.is_underwater());
    CHECK(you.sees(swimmer));
}

/// Issue 5422: a letter set with the Swap Inventory Letters menu was lost after turning an mp3
/// player or smartphone on and off with "Listen to music". The item gets the letter 'z' through
/// game_menus::inv::reassign_letter, which that menu calls. It is turned on through its
/// "music_player" use method, processed for 5 turns, and turned off through MP3_ON. The
/// inventory is restacked after each step, as the use menu does. The item must keep 'z' and the
/// manual assignment of 'z' must stay.
TEST_CASE(
    "issue_5422_music_player_keeps_assigned_letter_after_toggling",
    "[verify_closable][issue_5422]") {
    const auto device_id = GENERATE(std::string("mp3"), std::string("smart_phone"));
    CAPTURE(device_id);
    clear_all_state();
    build_test_map(ter_id("t_pavement"));
    auto& you = get_avatar();
    clear_avatar();
    g->place_player(tripoint_bub_ms(60, 60, 0));

    auto& device = you.i_add(item::spawn(device_id));
    REQUIRE(device.ammo_remaining() > 10);
    game_menus::inv::reassign_letter(you, device, 'z');
    you.inv_restack();
    REQUIRE(device.invlet == 'z');
    REQUIRE(you.inv_assigned_invlet().contains('z'));

    you.invoke_item(&device, "music_player");
    you.inv_restack();
    const auto playing_id = device_id == "mp3" ? "mp3_on" : "smart_phone_music";
    REQUIRE(device.typeId() == itype_id(playing_id));
    CHECK(device.invlet == 'z');
    CHECK(you.invlet_to_item('z') == &device);

    for (auto turn = 0; turn < 5; ++turn) {
        you.process_items();
        you.inv_restack();
        calendar::turn += 1_turns;
    }
    CHECK(device.invlet == 'z');

    you.invoke_item(&device, "MP3_ON");
    you.inv_restack();
    REQUIRE(device.typeId() == itype_id(device_id));
    CHECK(device.invlet == 'z');
    CHECK(you.invlet_to_item('z') == &device);
    CHECK(you.inv_assigned_invlet().contains('z'));
}

/// Issue 6718: music downloaded onto a laptop or wrist computer was played by keeping the whole
/// device active, so every turn ran all of its use actions and spammed the log. The device
/// downloads a music collection from test media and plays it with listen_to_digital_music, the
/// function behind the file menu's "Listen" entry. The device must turn into its "_music" type,
/// whose only use actions are MP3_ON and EINKTABLETPC. 30 turns of item processing must open no
/// menu (a menu raises a debug message in tests) and must give music morale. Turning it off
/// through MP3_ON must restore the original type and stop it.
TEST_CASE(
    "issue_6718_downloaded_music_plays_without_running_other_actions",
    "[verify_closable][issue_6718]") {
    namespace ranges = std::ranges;
    using namespace std::views;
    const auto device_id = GENERATE(std::string("laptop"), std::string("wrist_comp_budget"));
    CAPTURE(device_id);
    clear_all_state();
    calendar::turn = calendar::turn_zero + 12_hours + 7_minutes;
    auto& you = get_avatar();
    clear_avatar();
    g->place_player(tripoint_bub_ms(60, 60, 0));

    auto device = item::spawn(device_id);
    auto& reader = *device;
    if (reader.ammo_remaining() < 100) { reader.ammo_set(itype_battery, 100); }
    REQUIRE(reader.ammo_remaining() >= 100);
    initialize_digital_media(reader);
    const auto preloaded = reader.contents.all_items_top();
    auto media = item::spawn("test_digital_multimedia_media");
    initialize_digital_media(*media);
    REQUIRE(download_digital_files(reader, *media, you) > 0);
    you.i_add(std::move(device));

    const auto files = reader.contents.all_items_top();
    const auto music_it = ranges::find_if(files, [&](const item* file) {
        return file->typeId() == itype_id("digital_music_collection") && file->charges > 0
            && !ranges::contains(preloaded, file);
    });
    REQUIRE(music_it != files.end());

    REQUIRE(listen_to_digital_music(you, reader, **music_it));
    CHECK(reader.typeId() == itype_id(device_id + "_music"));
    CHECK(reader.is_active());
    auto use_methods = reader.type->use_methods | keys | ranges::to<std::vector<std::string>>();
    ranges::sort(use_methods);
    CHECK(use_methods == std::vector<std::string>{"EINKTABLETPC", "MP3_ON"});

    const auto debug_messages = capture_debugmsg_during([&]() {
        for (auto turn = 0; turn < 30; ++turn) {
            you.process_items();
            calendar::turn += 1_turns;
        }
    });
    CHECK(debug_messages.empty());
    CHECK(you.get_morale(MORALE_MUSIC) > 0);

    you.invoke_item(&reader, "MP3_ON");
    CHECK(reader.typeId() == itype_id(device_id));
    CHECK_FALSE(reader.is_active());
}

/// Issue 7165: asks for a camera view from remote controlled vehicles. The player is walled in
/// at x 30. 20 tiles east stands a 5-tile vehicle with robot controls at its origin, a battery,
/// and an omnicam 4 tiles east of the origin. A wall row south of the vehicle hides the tile one
/// east and three south of the origin from the origin, while the camera sees it along a clear
/// diagonal. Without remote control the player sees neither that tile nor the tile north of the
/// origin. With a powered remote control driving the vehicle, the view is taken from the
/// vehicle, so the tile north of the origin is visible, and the camera shows the hidden tile
/// without the player sitting at a camera control.
TEST_CASE(
    "issue_7165_remote_controlled_vehicle_shows_its_surroundings_and_cameras",
    "[verify_closable][issue_7165]") {
    using namespace std::views;
    const auto remote_controlled = GENERATE(false, true);
    CAPTURE(remote_controlled);
    clear_all_state();
    build_test_map(ter_id("t_pavement"));
    set_clear_noon();
    auto& here = get_map();
    auto& you = get_avatar();
    clear_avatar();
    const auto player_pos = tripoint_bub_ms(30, 60, 0);
    g->place_player(player_pos);
    for (const auto& p : here.points_in_radius(player_pos, 1)) {
        if (p != player_pos) { here.ter_set(p, ter_id("t_wall")); }
    }

    const auto origin = tripoint_bub_ms(50, 60, 0);
    auto* veh = here.add_vehicle(vproto_id("none"), origin, 0_degrees, 0, 0);
    REQUIRE(veh != nullptr);
    for (const auto x : iota(0, 5)) {
        REQUIRE(
            veh->install_part(tripoint_mnt_veh(x, 0, 0), vpart_id("frame_vertical"), true) >= 0);
    }
    REQUIRE(veh->install_part(tripoint_mnt_veh::zero(), vpart_id("robot_controls"), true) >= 0);
    REQUIRE(veh->install_part(tripoint_mnt_veh(1, 0, 0), vpart_id("storage_battery"), true) >= 0);
    const auto camera_index =
        veh->install_part(tripoint_mnt_veh(4, 0, 0), vpart_id("omnicam"), true);
    REQUIRE(camera_index >= 0);
    here.add_vehicle_to_cache(veh);
    veh->charge_battery(1000);
    REQUIRE(veh->fuel_left(itype_battery) > 0);
    REQUIRE(veh->bub_ms_location() == origin);
    REQUIRE(veh->bub_part_location(camera_index) == origin + point_rel_ms(4, 0));

    for (const auto x : iota(origin.x() - 10, origin.x() + 3)) {
        here.ter_set(tripoint_bub_ms(x, origin.y() + 1, 0), ter_id("t_wall"));
    }
    const auto north_of_origin = origin + point_rel_ms(0, -1);
    const auto camera_only_tile = origin + point_rel_ms(1, 3);

    if (remote_controlled) {
        auto remote = item::spawn(itype_id("remotevehcontrol"));
        remote->activate();
        you.i_add(std::move(remote));
        g->setremoteveh(veh);
        REQUIRE(g->remoteveh() == veh);
    }
    rebuild_vision(0);

    CHECK(here.pl_sees(north_of_origin, -1) == remote_controlled);
    CHECK(here.pl_sees(camera_only_tile, -1) == remote_controlled);

    if (remote_controlled) { g->setremoteveh(nullptr); }
}
