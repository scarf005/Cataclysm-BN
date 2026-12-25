#include "avatar.h"
#include "calendar.h"
#include "cata_utility.h"
#include "catch/catch.hpp"
#include "coordinates.h"
#include "game.h"
#include "map/map.h"
#include "map_helpers.h"
#include "mongroup.h"
#include "monster.h"
#include "npc.h"
#include "overmap/overmap.h"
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
    auto& here = get_map();
    const auto spot = get_avatar().bub_pos() + point(3, 0);
    auto& horse = spawn_test_monster("mon_horse", spot);
    horse.unique_name = "steed";
    auto& rider = spawn_npc(spot + point(1, 0), "test_talker");
    rider.mount_creature(horse);
    const auto id = rider.getID();
    const auto home = map_local_to_abs(here, spot);
    const auto column = project_to<coords::sm>(home).x();

    walk({3 * here.getmapsize(), 0});
    REQUIRE(count_copies("steed", home).active == 0);
    REQUIRE(count_copies("steed", home).stored == 1);
    while (here.get_abs_sub().x() > column) { walk({-1, 0}); }

    const auto found = count_copies("steed", home);
    CHECK(found.active == 1);
    CHECK(found.stored == 0);
    const auto* const back = g->find_npc(id);
    REQUIRE(back != nullptr);
    CHECK(back->is_mounted());
    REQUIRE(back->mounted_creature);
    CHECK(back->mounted_creature->unique_name == "steed");
    CHECK(back->mounted_creature->abs_pos() == back->abs_pos());
}
