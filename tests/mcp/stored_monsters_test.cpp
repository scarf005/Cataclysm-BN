#include "avatar.h"
#include "calendar.h"
#include "cata_utility.h"
#include "catalua/catalua_impl.h"
#include "catalua_sol.h"
#include "catch/catch.hpp"
#include "coordinates.h"
#include "creature_tracker.h"
#include "debug.h"
#include "engine_client/message_feed.h"
#include "filesystem.h"
#include "fresh_world.h"
#include "game.h"
#include "game/mount.h"
#include "init.h"
#include "item.h"
#include "map/field_type.h"
#include "map/map.h"
#include "map_helpers.h"
#include "messages.h"
#include "mongroup.h"
#include "monster.h"
#include "mtype.h"
#include "npc.h"
#include "overmap/overmap.h"
#include "overmap/overmap_place.h"
#include "overmap/overmapbuffer.h"
#include "player_helpers.h"
#include "state_helpers.h"
#include "type_id.h"
#include "world.h"

#include <algorithm>
#include <array>
#include <string>

namespace {

/// How often the monster called `name` is on the map and among the stored ones of its overmap.
struct copies {
    int active = 0;
    int stored = 0;
};

auto count_copies(const std::string& name, const tripoint_abs_ms& at) -> copies {
    auto found = copies{};
    for (const auto& critter : g->all_monsters()) { found.active += critter.unique_name == name; }
    const auto om = project_remain<coords::om>(project_to<coords::sm>(at)).quotient;
    for (const auto& [_, critter] : *ACTIVE_OVERMAP_BUFFER.get(om).monster_map) {
        found.stored += critter.unique_name == name;
    }
    return found;
}

auto find_active(const std::string& name) -> monster* {
    auto all = g->all_monsters();
    const auto found = std::ranges::find_if(all, [&](const monster& critter) {
        return critter.unique_name == name;
    });
    return found == all.end() ? nullptr : &*found;
}

/// Moves the avatar by whole submaps; the map follows.
auto walk(const point_rel_sm& submaps) -> void {
    const auto origin = get_map().get_abs_sub();
    auto& you = get_avatar();
    you.setpos(you.abs_pos() + project_to<coords::ms>(submaps));
    REQUIRE(get_map().get_abs_sub() == origin + submaps);
}

/// Loads the map as a game does, so that what the avatar leaves behind is unloaded.
auto load_around_avatar() -> void {
    g->place_player_overmap(project_to<coords::omt>(get_avatar().abs_pos()));
}

/// Brings the avatar back to its place at the end of a case.
auto keep_place() -> on_out_of_scope {
    return on_out_of_scope([start = project_to<coords::omt>(get_avatar().abs_pos())] {
        clear_creatures();
        g->place_player_overmap(start);
        clear_all_state();
    });
}

/// An NPC that sits on a horse called "steed", next to the avatar.
struct mounted_pair {
    character_id rider;
    tripoint_abs_ms home;
};

auto spawn_mounted_npc() -> mounted_pair {
    auto& here = get_map();
    const auto spot = get_avatar().bub_pos() + point(3, 0);
    auto& horse = spawn_test_monster("mon_horse", spot);
    horse.unique_name = "steed";
    auto& rider = spawn_npc(spot + point(1, 0), "test_talker");
    rider.mount_creature(horse);
    return {.rider = rider.getID(), .home = map_local_to_abs(here, spot)};
}

/// The horse is there once and the NPC sits on it.
auto check_rides_again(const mounted_pair& pair) -> void {
    const auto found = count_copies("steed", pair.home);
    CHECK(found.active == 1);
    CHECK(found.stored == 0);
    const auto* const back = g->find_npc(pair.rider);
    const auto* const horse = find_active("steed");
    REQUIRE(back != nullptr);
    REQUIRE(horse != nullptr);
    CHECK(back->is_mounted());
    CHECK(back->mounted_creature.get() == horse);
    CHECK(horse->mounted_player == back);
    CHECK(horse->abs_pos() == back->abs_pos());
}

/// Walks away until the overmap stores the horse.
auto leave_behind(const tripoint_abs_ms& home) -> void {
    walk({3 * get_map().getmapsize(), 0});
    REQUIRE(count_copies("steed", home).active == 0);
    REQUIRE(count_copies("steed", home).stored == 1);
}

auto walk_back(const tripoint_abs_ms& home) -> void {
    const auto column = project_to<coords::sm>(home).x();
    while (get_map().get_abs_sub().x() > column) { walk({-1, 0}); }
}

/// A second dimension in a world of its own, with the avatar at home.
struct other_dimension {
    other_dimension() = default;
    other_dimension(const other_dimension&) = delete;
    auto operator=(const other_dimension&) -> other_dimension& = delete;
    ~other_dimension() {
        go(dimension_id());
        g->delete_dimension(id);
    }
    auto go(const dimension_id& to) const -> bool {
        const auto type = to.is_empty() ? world_type_id() : world_type_id("default");
        return g->travel_to_dimension(to, type, std::nullopt, origin);
    }

    format_world place{save_format::V2_COMPRESSED_SQLITE3};
    dimension_id id{"stored_monsters_other"};
    const tripoint_abs_sm origin = player_reality_bubble_origin();
};

/// Stores a horse called `name` that stands on `at`.
auto store_horse(const std::string& name, const tripoint_bub_ms& at) -> void {
    auto& horse = spawn_test_monster("mon_horse", at);
    horse.unique_name = name;
    g->despawn_monster(horse);
}

/// The avatar on a horse called "steed" that carries a backpack with two rocks.
auto ride_pack_horse() -> monster& {
    auto& you = get_avatar();
    auto& horse = spawn_test_monster("mon_horse", you.bub_pos() + point(1, 0));
    horse.unique_name = "steed";
    horse.make_pet();
    horse.set_storage_item(item::spawn(itype_id("backpack")));
    horse.add_item(item::spawn(itype_id("rock")));
    horse.add_item(item::spawn(itype_id("rock")));
    you.mount_creature(horse);
    REQUIRE(you.is_mounted());
    return horse;
}

auto check_no_items_around(const tripoint_bub_ms& at) -> void {
    for (const auto& p : get_map().points_in_radius(at, 3)) { CHECK(get_map().i_at(p).empty()); }
}

/// The horse stands at home, free, with its bags.
auto check_free_pack_horse(const tripoint_abs_ms& home) -> void {
    const auto found = count_copies("steed", home);
    CHECK(found.active == 1);
    CHECK(found.stored == 0);
    const auto* const horse = find_active("steed");
    REQUIRE(horse != nullptr);
    CHECK_FALSE(horse->has_effect(efftype_id("ridden")));
    CHECK(horse->mounted_player == nullptr);
    CHECK_FALSE(horse->mounted_player_id.is_valid());
    CHECK(horse->get_storage_item() != nullptr);
    CHECK(horse->get_items().size() == 2);
    CHECK_FALSE(get_avatar().is_mounted());
}

} // namespace

/// Walks away from a wild monster, a pet and a turret until the overmap stores them, and back until
/// their part of the map has just come in at its edge. Each must be there once, also when the
/// avatar walks over that edge again, and also after saving on the spot and loading.
TEST_CASE("monsters come back with the edge of the map", "[monster][map][save][load]") {
    clear_all_state();
    const auto cleanup = keep_place();
    const auto map_size = keep_map_size();
    load_around_avatar();
    auto& here = get_map();
    const auto names = std::array{std::string("wild"), std::string("pet"), std::string("turret")};
    const auto middle = get_avatar().bub_pos();
    const auto place = [&](const std::string& type, const int row) {
        auto& critter = spawn_test_monster(type, middle + point(0, row));
        critter.unique_name = names[row - 1];
        return &critter;
    };
    place("mon_test_bash", 1);
    place("mon_test_tameable", 2)->make_pet();
    place("mon_test_gun_ammo_compat", 3)->friendly = -1;
    const auto home = map_local_to_abs(here, middle);
    const auto column = project_to<coords::sm>(home).x();
    const auto check_once = [&] {
        for (const auto& name : names) {
            CAPTURE(name);
            const auto found = count_copies(name, home);
            CHECK(found.active == 1);
            CHECK(found.stored == 0);
        }
        const auto* const pet = find_active("pet");
        CHECK((pet != nullptr && pet->is_pet()));
        const auto* const turret = find_active("turret");
        CHECK((turret != nullptr && turret->friendly == -1));
    };

    const auto far = 3 * here.getmapsize();
    for (auto round = 0; round < 2; round++) {
        walk({far, 0});
        for (const auto& name : names) {
            CAPTURE(name);
            const auto found = count_copies(name, home);
            REQUIRE(found.active == 0);
            REQUIRE(found.stored == 1);
        }
        while (here.get_abs_sub().x() > column) { walk({-1, 0}); }
        REQUIRE(here.get_abs_sub().x() == column);
        check_once();
        walk({1, 0});
        walk({-1, 0});
        check_once();
        if (round == 0) {
            while (project_to<coords::sm>(get_avatar().abs_pos()).x() > column) { walk({-1, 0}); }
            check_once();
        }
    }

    REQUIRE(g->save(false));
    // What the overmaps hold must come from the files, as in a new process.
    ACTIVE_OVERMAP_BUFFER.clear();
    clear_creatures();
    REQUIRE(g->load(save_t::from_save_id(get_avatar().get_save_id())));

    REQUIRE(here.get_abs_sub().x() == column);
    check_once();
}

/// A horde that walked onto a part of the map that is already loaded takes shape there when the
/// map follows the avatar.
TEST_CASE("a horde inside the map appears when the map moves", "[monster][map]") {
    clear_all_state();
    const auto cleanup = keep_place();
    load_around_avatar();
    // Hordes appear out of sight only.
    set_time(calendar::turn_zero);
    auto& here = get_map();
    const auto at = project_to<coords::sm>(get_avatar().abs_pos()) + tripoint_rel_sm(0, 3, 0);
    auto group = mongroup(mongroup_id("GROUP_TEST_NIGHT"), at, 1, 0);
    group.horde = true;
    group.monsters.emplace_back(mtype_id("mon_test_bash"));
    group.monsters.back().unique_name = "horde";
    ACTIVE_OVERMAP_BUFFER.discard_monster_map(at);
    REQUIRE(ACTIVE_OVERMAP_BUFFER.create_horde(group) != nullptr);
    here.invalidate_map_cache(0);
    here.build_map_cache(0, true);
    REQUIRE(find_active("horde") == nullptr);

    walk({1, 0});

    const auto* const critter = find_active("horde");
    REQUIRE(critter != nullptr);
    CHECK(project_to<coords::sm>(critter->abs_pos()) == at);
    CHECK(count_copies("horde", critter->abs_pos()).active == 1);
    CHECK(std::ranges::none_of(ACTIVE_OVERMAP_BUFFER.groups_at(at), [](const mongroup* left) {
        return !left->monsters.empty();
    }));
}

/// Two stored monsters on one square, and one stored where the avatar stands: none is dropped.
TEST_CASE("a stored monster whose square is taken is placed next to it", "[monster][map]") {
    clear_all_state();
    const auto cleanup = keep_place();
    const auto map_size = keep_map_size();
    load_around_avatar();
    auto& here = get_map();
    const auto shared = get_avatar().bub_pos() + point(3, 0);
    const auto store = [&](const std::string& name, const tripoint_bub_ms& at) {
        auto& critter = spawn_test_monster("mon_test_bash", at);
        critter.unique_name = name;
        g->despawn_monster(critter);
    };
    store("first", shared);
    store("second", shared);
    const auto under = get_avatar().bub_pos() + point(-3, 0);
    store("under", under);
    get_avatar().setpos(map_local_to_abs(here, under));
    here.spawn_monsters(false);

    for (const auto* const name : {"first", "second", "under"}) {
        CAPTURE(name);
        const auto found = count_copies(name, map_local_to_abs(here, shared));
        CHECK(found.active == 1);
        CHECK(found.stored == 0);
    }
}

/// Leaves an NPC on a horse behind and comes back: the NPC sits on the same horse again.
TEST_CASE("a mounted NPC gets the mount back", "[monster][map][npc]") {
    clear_all_state();
    const auto cleanup = keep_place();
    const auto map_size = keep_map_size();
    load_around_avatar();
    const auto pair = spawn_mounted_npc();

    leave_behind(pair.home);
    walk_back(pair.home);

    check_rides_again(pair);
}

TEST_CASE("a mounted NPC gets the mount back after a load", "[monster][map][npc][save][load]") {
    clear_all_state();
    const auto cleanup = keep_place();
    const auto map_size = keep_map_size();
    load_around_avatar();
    const auto pair = spawn_mounted_npc();
    leave_behind(pair.home);

    REQUIRE(g->save(false));
    ACTIVE_OVERMAP_BUFFER.clear();
    clear_creatures();
    REQUIRE(g->load(save_t::from_save_id(get_avatar().get_save_id())));
    walk_back(pair.home);

    check_rides_again(pair);
}

/// The map places the stored monsters before the NPCs, so the horse comes back first.
TEST_CASE("a teleport beside a mounted NPC keeps the ride", "[monster][map][npc]") {
    clear_all_state();
    const auto cleanup = keep_place();
    const auto map_size = keep_map_size();
    load_around_avatar();
    const auto pair = spawn_mounted_npc();

    load_around_avatar();

    check_rides_again(pair);
}

TEST_CASE("a trip to another dimension keeps a mounted NPC", "[monster][npc][dimension][save]") {
    clear_all_state();
    const auto cleanup = keep_place();
    const auto two = other_dimension();
    load_around_avatar();
    const auto pair = spawn_mounted_npc();

    REQUIRE(two.go(two.id));
    REQUIRE(two.go(dimension_id()));

    check_rides_again(pair);
}

TEST_CASE("a refused trip leaves the avatar on the mount", "[monster][dimension][save]") {
    clear_all_state();
    const auto cleanup = keep_place();
    const auto two = other_dimension();
    load_around_avatar();
    auto& you = get_avatar();
    auto& horse = spawn_test_monster("mon_horse", you.bub_pos() + point(1, 0));
    horse.unique_name = "steed";
    you.mount_creature(horse);
    REQUIRE(you.is_mounted());

    REQUIRE_FALSE(g->travel_to_dimension(
        two.id, world_type_id("default"), std::nullopt, two.origin,
        dimension_preload{.place = [] { return false; }}));

    const auto* const mount = find_active("steed");
    REQUIRE(mount != nullptr);
    CHECK(count_copies("steed", you.abs_pos()).active == 1);
    CHECK(count_copies("steed", you.abs_pos()).stored == 0);
    CHECK(you.is_mounted());
    CHECK(you.mounted_creature.get() == mount);
    CHECK(mount->mounted_player == &you);
}

TEST_CASE("a mount whose rider is gone comes back without one", "[monster][map][npc]") {
    clear_all_state();
    const auto cleanup = keep_place();
    const auto map_size = keep_map_size();
    load_around_avatar();
    const auto pair = spawn_mounted_npc();
    leave_behind(pair.home);

    REQUIRE(ACTIVE_OVERMAP_BUFFER.remove_npc(pair.rider) != nullptr);
    walk_back(pair.home);

    CHECK(count_copies("steed", pair.home).active == 1);
    const auto* const horse = find_active("steed");
    REQUIRE(horse != nullptr);
    CHECK_FALSE(horse->has_effect(efftype_id("ridden")));
    CHECK(horse->mounted_player == nullptr);
    CHECK_FALSE(horse->mounted_player_id.is_valid());
}

TEST_CASE("a stored monster waits while every square is taken", "[monster][map]") {
    clear_all_state();
    const auto cleanup = keep_place();
    const auto map_size = keep_map_size();
    load_around_avatar();
    auto& here = get_map();
    const auto spot = get_avatar().bub_pos() + point(5, 0);
    store_horse("steed", spot);
    const auto home = map_local_to_abs(here, spot);
    for (const auto& p : here.points_in_radius(spot, 3)) { here.ter_set(p, ter_id("t_wall")); }

    here.spawn_monsters(false);
    CHECK(count_copies("steed", home).active == 0);
    CHECK(count_copies("steed", home).stored == 1);

    for (const auto& p : here.points_in_radius(spot, 3)) { here.ter_set(p, ter_id("t_floor")); }
    here.spawn_monsters(false);
    here.spawn_monsters(false);
    CHECK(count_copies("steed", home).active == 1);
    CHECK(count_copies("steed", home).stored == 0);
}

/// A pen of two squares, one of them taken: the pet must not come back outside it.
TEST_CASE("a pet whose square is taken stays in its pen with its bags", "[monster][map]") {
    clear_all_state();
    const auto cleanup = keep_place();
    const auto map_size = keep_map_size();
    load_around_avatar();
    auto& here = get_map();
    const auto spot = get_avatar().bub_pos() + point(5, 0);
    const auto inside = spot + point(1, 0);
    for (const auto& p : here.points_in_radius(spot, 3)) { here.ter_set(p, ter_id("t_floor")); }
    for (const auto& p : here.points_in_radius(spot, 2)) {
        if (p != spot && p != inside) { here.ter_set(p, ter_id("t_wall")); }
    }
    auto& pet = spawn_test_monster("mon_horse", spot);
    pet.unique_name = "steed";
    pet.make_pet();
    pet.set_storage_item(item::spawn(itype_id("backpack")));
    pet.add_item(item::spawn(itype_id("rock")));
    pet.add_item(item::spawn(itype_id("rock")));
    g->despawn_monster(pet);
    spawn_test_monster("mon_test_bash", spot);

    here.spawn_monsters(false);

    const auto* const back = find_active("steed");
    REQUIRE(back != nullptr);
    CHECK(back->bub_pos() == inside);
    CHECK(back->get_storage_item() != nullptr);
    CHECK(back->get_items().size() == 2);
    for (const auto& p : here.points_in_radius(spot, 3)) { CHECK(here.i_at(p).empty()); }
}

TEST_CASE("a script may kill a stored monster as it loads", "[monster][map][lua]") {
    clear_all_state();
    const auto cleanup = keep_place();
    const auto map_size = keep_map_size();
    load_around_avatar();
    auto& here = get_map();
    const auto spot = get_avatar().bub_pos() + point(5, 0);
    store_horse("doomed", spot);
    store_horse("steed", spot);
    auto& lua = DynamicDataLoader::get_instance().lua->lua;
    lua.script(R"(
        game.add_hook("on_monster_loaded", function(params)
            if params.monster.unique_name == "doomed" then params.monster:die(nil) end
        end)
    )");
    const auto undo = on_out_of_scope([&lua] {
        lua.script("table.remove(game.hooks.on_monster_loaded)");
    });

    here.spawn_monsters(false);
    g->cleanup_dead();
    here.spawn_monsters(false);

    const auto home = map_local_to_abs(here, spot);
    CHECK(count_copies("doomed", home).active == 0);
    CHECK(count_copies("doomed", home).stored == 0);
    CHECK(count_copies("steed", home).active == 1);
    CHECK(count_copies("steed", home).stored == 0);
}

/// The avatar travels alone. The mount that stayed must not suffer what happens to the avatar.
TEST_CASE("a trip to another dimension ends the avatar's ride", "[monster][dimension][save]") {
    clear_all_state();
    const auto cleanup = keep_place();
    const auto two = other_dimension();
    load_around_avatar();
    auto& you = get_avatar();
    auto& here = get_map();
    auto& horse = ride_pack_horse();
    horse.set_hp(1);
    const auto home = horse.abs_pos();
    const auto spot = you.bub_pos();
    clear_items(spot.z());
    const auto told = "You leave your " + horse.get_name() + " behind.";
    Messages::clear_messages();

    REQUIRE(two.go(two.id));

    // The test binary keeps messages in a feed of its own.
    CHECK(std::ranges::any_of(Messages::feed_since({}), [&](const auto& entry) {
        return entry.text.find(told) != std::string::npos;
    }));
    CHECK_FALSE(you.is_mounted());
    CHECK(you.mounted_creature.get() == nullptr);
    clear_items(spot.z());
    // Walking takes a mount along, and what lies on the way hurts it.
    const auto fire = you.bub_pos() + point(0, 1);
    here.ter_set(fire, ter_id("t_floor"));
    here.furn_set(fire, f_null);
    here.add_field(fire, fd_fire, 3);
    const auto burning = map_local_to_abs(here, fire);
    g->place_player(fire);
    g->cleanup_dead();
    // The map can shift under the step.
    CHECK(you.abs_pos() == burning);
    check_no_items_around(abs_to_bub(burning));
    here.remove_field(abs_to_bub(burning), fd_fire);

    REQUIRE(two.go(dimension_id()));
    check_free_pack_horse(home);
    check_no_items_around(abs_to_bub(home));
}

TEST_CASE(
    "the mount left behind is free after a load elsewhere", "[monster][dimension][save][load]") {
    clear_all_state();
    const auto cleanup = keep_place();
    const auto two = other_dimension();
    load_around_avatar();
    const auto home = ride_pack_horse().abs_pos();

    REQUIRE(two.go(two.id));
    REQUIRE(g->save(false));
    ACTIVE_OVERMAP_BUFFER.clear();
    clear_creatures();
    REQUIRE(g->load(save_t::from_save_id(get_avatar().get_save_id())));
    CHECK_FALSE(get_avatar().is_mounted());
    REQUIRE(two.go(dimension_id()));

    check_free_pack_horse(home);
}

TEST_CASE("a trip to another dimension leaves the mech gun behind", "[monster][dimension][save]") {
    clear_all_state();
    const auto cleanup = keep_place();
    const auto two = other_dimension();
    load_around_avatar();
    auto& you = get_avatar();
    auto& mech = spawn_test_monster("mon_mech_recon", you.bub_pos() + point(1, 0));
    mech.unique_name = "mech";
    you.mount_creature(mech);
    REQUIRE(you.is_mounted());
    REQUIRE(you.primary_weapon().typeId() == itype_id("recon_mech_laser"));

    REQUIRE(two.go(two.id));

    CHECK_FALSE(you.is_mounted());
    CHECK(you.primary_weapon().typeId() != itype_id("recon_mech_laser"));
}

TEST_CASE("parting from a mech takes its gun", "[monster]") {
    clear_all_state();
    const auto cleanup = keep_place();
    auto& you = get_avatar();
    auto& mech = spawn_test_monster("mon_mech_recon", you.bub_pos() + point(1, 0));
    you.mount_creature(mech);
    REQUIRE(you.primary_weapon().typeId() == itype_id("recon_mech_laser"));

    mount::part(&you, mech);

    CHECK_FALSE(you.is_mounted());
    CHECK(you.primary_weapon().typeId() != itype_id("recon_mech_laser"));
}

TEST_CASE("a trip whose save fails leaves the avatar on the mount", "[monster][dimension][save]") {
    clear_all_state();
    const auto cleanup = keep_place();
    const auto two = other_dimension();
    load_around_avatar();
    auto& you = get_avatar();
    ride_pack_horse();
    // A folder in the place of a file makes every write to it fail.
    const auto blocked = g->get_active_world()->info->folder_path() + "/dimension_data.gsav";
    if (file_exist(blocked)) { REQUIRE(remove_file(blocked)); }
    REQUIRE(assure_dir_exist(blocked));
    const auto unblock = on_out_of_scope([&] { remove_directory(blocked); });

    const auto errors = capture_debugmsg_during([&] { CHECK_FALSE(two.go(two.id)); });

    const auto* const mount = find_active("steed");
    REQUIRE(mount != nullptr);
    CHECK(count_copies("steed", you.abs_pos()).active == 1);
    CHECK(count_copies("steed", you.abs_pos()).stored == 0);
    CHECK(mount->get_storage_item() != nullptr);
    CHECK(mount->get_items().size() == 2);
    check_no_items_around(you.bub_pos());
    CHECK(you.is_mounted());
    CHECK(you.mounted_creature.get() == mount);
    CHECK(mount->mounted_player == &you);
}

TEST_CASE("a mech left behind comes back whole", "[monster][dimension][save]") {
    clear_all_state();
    const auto cleanup = keep_place();
    const auto two = other_dimension();
    load_around_avatar();
    auto& you = get_avatar();
    auto& mech = spawn_test_monster("mon_mech_recon", you.bub_pos() + point(1, 0));
    mech.unique_name = "mech";
    mech.set_battery_item(item::spawn(mech.type->mech_battery));
    mech.get_battery_item()->ammo_set(itype_id("battery"), 100);
    you.mount_creature(mech);
    REQUIRE(you.is_mounted());
    const auto home = you.abs_pos();

    REQUIRE(two.go(two.id));
    REQUIRE(two.go(dimension_id()));

    const auto found = count_copies("mech", home);
    CHECK(found.active == 1);
    CHECK(found.stored == 0);
    auto* const back = find_active("mech");
    REQUIRE(back != nullptr);
    REQUIRE(back->get_battery_item() != nullptr);
    CHECK(back->get_battery_item()->ammo_remaining() == 100);
    CHECK(you.all_items_with_id(itype_id("recon_mech_laser")).empty());

    you.mount_creature(*back);

    CHECK(you.is_mounted());
    CHECK(you.all_items_with_id(itype_id("recon_mech_laser")).size() == 1);
}

/// Leaving a pocket puts the avatar on the square the horse stands on.
TEST_CASE("the mount makes room for a rider who leaves a pocket", "[monster][dimension][save]") {
    clear_all_state();
    const auto cleanup = keep_place();
    const auto two = other_dimension();
    load_around_avatar();
    auto& you = get_avatar();
    // The map puts an arriving avatar on the corner of a submap.
    you.setpos(project_to<coords::ms>(project_to<coords::sm>(you.abs_pos())));
    const auto home = you.abs_pos();
    auto& horse = spawn_test_monster("mon_horse", you.bub_pos() + point(1, 0));
    horse.unique_name = "steed";
    horse.make_pet();
    horse.set_storage_item(item::spawn(itype_id("backpack")));
    horse.add_item(item::spawn(itype_id("rock")));
    horse.add_item(item::spawn(itype_id("rock")));
    you.mount_creature(horse);
    REQUIRE(you.is_mounted());
    const auto stands = you.abs_pos();

    const auto target = tripoint_abs_omt(24, 24, 0);
    auto pocket = pocket_dimension_data{};
    pocket.entry_point = project_combine(target, point_omt_ms(SEEX, SEEY));
    pocket.bounds = dimension_bounds{
        .min_bound = project_to<coords::sm>(target),
        .max_bound = project_to<coords::sm>(target) + point_rel_sm::south_east(),
        .boundary_terrain = ter_str_id("t_pd_border"),
        .boundary_overmap_terrain = oter_str_id("pd_border"),
    };
    const auto half = tripoint_rel_sm(g_half_mapsize, g_half_mapsize, 0);
    const auto inside = dimension_id("stored_monsters_pocket");
    const auto forget = on_out_of_scope([&] { g->delete_dimension(inside); });
    REQUIRE(g->travel_to_dimension(
        inside, world_type_id("pocket_dimension"), pocket,
        project_to<coords::sm>(pocket.entry_point) - half));
    REQUIRE(g->travel_to_dimension(
        dimension_id(), world_type_id(), std::nullopt, project_to<coords::sm>(stands) - half));
    REQUIRE(project_to<coords::sm>(you.abs_pos()) == project_to<coords::sm>(stands));
    you.setpos(stands);

    CHECK(count_copies("steed", home).active == 1);
    CHECK(count_copies("steed", home).stored == 0);
    const auto* const back = find_active("steed");
    REQUIRE(back != nullptr);
    CHECK_FALSE(you.is_mounted());
    CHECK_FALSE(back->has_effect(efftype_id("ridden")));
    CHECK(back->get_storage_item() != nullptr);
    CHECK(back->get_items().size() == 2);
}
