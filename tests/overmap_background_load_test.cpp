#include "../src/overmap/overmap.h"
#include "../src/overmap/overmap_background_load.h"
#include "../src/overmap/overmapbuffer.h"
#include "avatar.h"
#include "cata_utility.h"
#include "catch/catch.hpp"
#include "coordinates.h"
#include "faction.h"
#include "filesystem.h"
#include "fluid_grid.h"
#include "game.h"
#include "game/follower_scan.h"
#include "item.h"
#include "monster.h"
#include "mtype.h"
#include "npc.h"
#include "overmap/overmapbuffer_registry.h"
#include "safe_reference.h"
#include "state_helpers.h"
#include "type_id.h"
#include "units.h"
#include "world.h"

#include <algorithm>
#include <memory>
#include <string>
#include <vector>

namespace {

const auto followers_faction = faction_id("your_followers");
const auto tank = tripoint_om_omt(10, 10, 0);
const auto water = itype_id("water");
const auto zombie = mtype_id("mon_zombie");
const auto zombie_pos = tripoint_om_sm(3, 3, 0);

/// Types of the monsters that wait on @p om to enter the reality bubble.
auto overmap_monsters(const overmap& om) -> std::vector<mtype_id> {
    auto types = std::vector<mtype_id>{};
    std::ranges::transform(*om.monster_map, std::back_inserter(types), [](const auto& entry) {
        return entry.second.type->id;
    });
    return types;
}

/// What a test looks up after it loads an overmap that save_overmap_with_follower wrote.
struct saved_overmap {
    point_abs_om loc;
    character_id npc_id;
    safe_reference<item>::id_type rock_id = 0;
};

auto followers() -> faction& { return *g->faction_manager_ptr->get(followers_faction); }

/// Writes the overmap that contains @p npc_pos to disk with an allied NPC at @p npc_pos who
/// carries a rock with a saved safe reference id, a fluid tank, and a zombie on the overmap. Then
/// undoes the shared state that building it changed, so a test sees only what loading changes.
auto save_overmap_with_follower(const dimension_id& dim, const point_abs_sm& npc_pos)
    -> saved_overmap {
    const auto loc = project_to<coords::om>(npc_pos);
    const auto om = std::make_unique<overmap>(loc, dim);
    auto guy = make_shared_fast<npc>();
    guy->randomize();
    guy->set_fac(followers_faction);
    guy->spawn_at_sm(tripoint_abs_sm(npc_pos, 0));
    const auto rock = safe_reference<item>(guy->i_add(item::spawn("rock")));
    om->insert_npc(guy);
    auto& storage = fluid_grid::storage_for(*om);
    storage[tank] = {.stored_by_type = {{water, 10_liter}}, .capacity = 20_liter};
    om->monster_map->emplace(zombie_pos, monster(zombie));
    om->save(dim);

    followers().remove_member(guy->getID());
    storage.clear();
    return {.loc = loc, .npc_id = guy->getID(), .rock_id = rock.serialize()};
}

/// A submap within follower_radius of the player that is on another overmap than the player.
auto follower_spot() -> point_abs_sm {
    const auto center = project_to<coords::sm>(get_player_character().abs_omt_pos()).xy();
    const auto east = center + point(follower_scan::follower_radius - 1, 0);
    return project_to<coords::om>(east) != project_to<coords::om>(center)
             ? east
             : center + point(1 - follower_scan::follower_radius, 0);
}

auto test_dimension(const std::string& name) -> dimension_id {
    return dimension_id("background_load_" + name + "_" + get_pid_string());
}

auto count_npcs(overmapbuffer& omb, const character_id& id) -> std::ptrdiff_t {
    return std::ranges::count(omb.get_overmap_npcs(), id, &npc::getID);
}

/// Removes what a test left in shared state: followers, faction members, and fluid storage.
auto forget(const saved_overmap& saved, overmapbuffer& omb) -> void {
    g->remove_npc_follower(saved.npc_id);
    followers().remove_member(saved.npc_id);
    if (omb.is_loaded(saved.loc)) { fluid_grid::storage_for(*omb.get_existing(saved.loc)).clear(); }
}

} // namespace

/// Checks that the follower scan reads overmaps that are not in memory in the background.
/// Loading them on the main thread made world loading slow. The test saves an overmap with an
/// allied NPC near the player, runs the scan, and checks that the overmap and the follower
/// arrive only when the pending loads are committed.
TEST_CASE("follower_scan_loads_overmaps_on_disk_in_the_background", "[overmap][npc]") {
    clear_all_state();
    const auto dim = test_dimension("follower");
    auto& omb = get_overmapbuffer(dim);
    const auto saved = save_overmap_with_follower(dim, follower_spot());
    const auto cleanup = on_out_of_scope([&] {
        forget(saved, omb);
        unload_overmapbuffer_dimension(dim);
    });

    follower_scan::scan(omb);
    CHECK_FALSE(omb.is_loaded(saved.loc));
    CHECK_FALSE(g->get_follower_list().contains(saved.npc_id));

    follower_scan::commit(omb, true);
    CHECK(omb.is_loaded(saved.loc));
    CHECK(g->get_follower_list().contains(saved.npc_id));
    CHECK(count_npcs(omb, saved.npc_id) == 1);
}

/// Checks that the background loads cover the radius of overmap NPC travel, so that its next
/// NPC search finds the saved overmaps already loaded instead of loading them on the main
/// thread. The test saves one overmap in the follower radius and one only in the travel radius,
/// commits the scan, and checks that a travel search keeps the same overmaps and NPCs. The
/// overmap of the player has no save file and must stay unloaded and unwritten.
TEST_CASE("follower_scan_loads_the_overmap_npc_travel_radius", "[overmap][npc]") {
    clear_all_state();
    const auto dim = test_dimension("travel");
    auto& omb = get_overmapbuffer(dim);
    const auto near = save_overmap_with_follower(dim, follower_spot());
    const auto center = project_to<coords::sm>(get_player_character().abs_omt_pos()).xy();
    const auto far =
        save_overmap_with_follower(dim, center + point(0, follower_scan::overmap_npc_radius - 10));
    const auto own = project_to<coords::om>(center);
    REQUIRE(far.loc != near.loc);
    REQUIRE(far.loc != own);
    const auto cleanup = on_out_of_scope([&] {
        forget(near, omb);
        forget(far, omb);
        unload_overmapbuffer_dimension(dim);
    });
    // Searches such as overmapbuffer::get_existing read the save files of the active dimension.
    const auto restore_dimension = restore_on_out_of_scope<dimension_id>(g_active_dimension_id);
    g_active_dimension_id = dim;

    follower_scan::scan(omb);
    follower_scan::commit(omb, true);
    REQUIRE(omb.is_loaded(near.loc));
    REQUIRE(omb.is_loaded(far.loc));
    CHECK_FALSE(omb.is_loaded(own));
    CHECK_FALSE(g->get_active_world()->overmap_exists(dim.str(), own));
    CHECK(g->get_follower_list().contains(near.npc_id));
    CHECK_FALSE(g->get_follower_list().contains(far.npc_id));

    auto* const near_om = omb.get_existing(near.loc);
    auto* const far_om = omb.get_existing(far.loc);
    const auto found = omb.get_npcs_near_player(follower_scan::overmap_npc_radius);
    CHECK(omb.get_existing(near.loc) == near_om);
    CHECK(omb.get_existing(far.loc) == far_om);
    CHECK(std::ranges::count(found, near.npc_id, &npc::getID) == 1);
    CHECK(std::ranges::count(found, far.npc_id, &npc::getID) == 1);
}

/// Checks that the NPC search of overmap NPC travel joins pending background loads instead of
/// reading their save files again. Without the join, the search loads the overmap on the main
/// thread and the finished background copy is dropped later. The test starts the scan, runs the
/// search right away, and checks that no background load is left to commit.
TEST_CASE("overmap_npc_travel_search_joins_background_loads", "[overmap][npc]") {
    clear_all_state();
    const auto dim = test_dimension("join");
    auto& omb = get_overmapbuffer(dim);
    const auto center = project_to<coords::sm>(get_player_character().abs_omt_pos()).xy();
    const auto saved =
        save_overmap_with_follower(dim, center + point(0, follower_scan::overmap_npc_radius - 10));
    const auto cleanup = on_out_of_scope([&] {
        forget(saved, omb);
        unload_overmapbuffer_dimension(dim);
    });
    // Searches such as overmapbuffer::get_existing read the save files of the active dimension.
    const auto restore_dimension = restore_on_out_of_scope<dimension_id>(g_active_dimension_id);
    g_active_dimension_id = dim;

    follower_scan::scan(omb);
    REQUIRE_FALSE(omb.is_loaded(saved.loc));
    const auto found = follower_scan::npcs_for_overmap_travel(omb);
    CHECK(std::ranges::count(found, saved.npc_id, &npc::getID) == 1);
    CHECK_FALSE(omb.commit_background_loads(true));
    CHECK(count_npcs(omb, saved.npc_id) == 1);
}

/// Checks that a background load followed by its commit has the same shared effects as a
/// synchronous load: the same NPCs, faction membership, fluid storage, overmap monsters, save
/// version and region settings. A worker must change none of them before the commit. The test
/// loads one saved overmap both ways, the second one built like a worker builds it, and compares
/// what each load changed.
TEST_CASE("deferred_overmap_load_matches_synchronous_load", "[overmap][npc]") {
    clear_all_state();
    const auto dim = test_dimension("equal");
    const auto saved = save_overmap_with_follower(dim, follower_spot());
    const auto restore_version = restore_on_out_of_scope<int>(savegame_loading_version);
    const auto cleanup = on_out_of_scope([&] {
        followers().remove_member(saved.npc_id);
        unload_overmapbuffer_dimension(dim);
    });
    const auto npc_ids = [](const overmap& om) {
        auto ids = std::vector<character_id>{};
        std::ranges::transform(om.get_npcs(), std::back_inserter(ids), &npc::getID);
        return ids;
    };

    savegame_loading_version = 0;
    const auto synchronous = std::make_unique<overmap>(saved.loc, dim);
    synchronous->populate(dim);
    const auto sync_version = savegame_loading_version;
    CHECK(sync_version != 0);
    CHECK(npc_ids(*synchronous) == std::vector{saved.npc_id});
    CHECK(followers().members.contains(saved.npc_id));
    CHECK(fluid_grid::storage_for(*synchronous).at(tank).stored_for(water) == 10_liter);
    CHECK(overmap_monsters(*synchronous) == std::vector{zombie});
    followers().remove_member(saved.npc_id);
    fluid_grid::storage_for(*synchronous).clear();

    savegame_loading_version = 0;
    const auto deferred = std::make_unique<overmap>(overmap::resolve_init(saved.loc, dim));
    const auto sections = deferred->load_without_shared_effects(dim);
    REQUIRE(sections.has_value());
    CHECK(savegame_loading_version == 0);
    CHECK(deferred->get_npcs().empty());
    CHECK(deferred->monster_map->empty());
    CHECK_FALSE(followers().members.contains(saved.npc_id));
    CHECK(fluid_grid::storage_for(*deferred).empty());

    deferred->apply_deferred_sections(dim, *sections);
    CHECK(savegame_loading_version == sync_version);
    CHECK(npc_ids(*deferred) == npc_ids(*synchronous));
    CHECK(followers().members.contains(saved.npc_id));
    REQUIRE(fluid_grid::storage_for(*deferred).contains(tank));
    CHECK(fluid_grid::storage_for(*deferred).at(tank).stored_for(water) == 10_liter);
    CHECK(fluid_grid::storage_for(*deferred).at(tank).capacity == 20_liter);
    CHECK(overmap_monsters(*deferred) == std::vector{zombie});
    CHECK(&deferred->get_settings() == &synchronous->get_settings());
    fluid_grid::storage_for(*deferred).clear();
}

/// Checks that a background copy is dropped without shared effects when another path loads its
/// overmap first. Applying the copy would add a second NPC, rewrite fluid storage and faction
/// membership, and point item safe references at freed items. The test starts a background
/// load, loads the same overmap synchronously, changes the loaded state, commits, and checks
/// that nothing changed back.
TEST_CASE("background_overmap_copy_is_dropped_when_loaded_first", "[overmap][npc]") {
    clear_all_state();
    const auto dim = test_dimension("dropped");
    auto& omb = get_overmapbuffer(dim);
    const auto saved = save_overmap_with_follower(dim, follower_spot());
    const auto cleanup = on_out_of_scope([&] {
        forget(saved, omb);
        unload_overmapbuffer_dimension(dim);
    });

    omb.load_near_player_in_background(follower_scan::overmap_npc_radius);
    REQUIRE_FALSE(omb.is_loaded(saved.loc));
    auto* const loaded = &omb.get(saved.loc);
    REQUIRE(followers().members.contains(saved.npc_id));
    const auto* const rock = safe_reference<item>(saved.rock_id).get_const();
    REQUIRE(rock != nullptr);
    followers().remove_member(saved.npc_id);
    fluid_grid::storage_for(*loaded)[tank].capacity = 1_liter;

    CHECK(omb.commit_background_loads(true));
    CHECK(omb.get_existing(saved.loc) == loaded);
    CHECK(count_npcs(omb, saved.npc_id) == 1);
    CHECK_FALSE(followers().members.contains(saved.npc_id));
    CHECK(fluid_grid::storage_for(*loaded).at(tank).capacity == 1_liter);
    CHECK(safe_reference<item>(saved.rock_id).get_const() == rock);
    CHECK(overmap_monsters(*loaded) == std::vector{zombie});
}
