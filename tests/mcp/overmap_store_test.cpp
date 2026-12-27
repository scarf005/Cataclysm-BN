#include "avatar.h"
#include "cata_utility.h"
#include "catalua.h"
#include "catalua/catalua_coord.h"
#include "catalua/catalua_impl.h"
#include "catalua_sol.h"
#include "catch/catch.hpp"
#include "coordinates.h"
#include "debug.h"
#include "engine_client/calculation.h"
#include "fresh_world.h"
#include "game.h"
#include "game/map_constants.h"
#include "init.h"
#include "map/map.h"
#include "mongroup.h"
#include "monster.h"
#include "npc.h"
#include "options_helpers.h"
#include "overmap/overmap.h"
#include "overmap/overmapbuffer.h"
#include "overmap/overmapbuffer_registry.h"
#include "rng.h"
#include "world.h"

#include <algorithm>
#include <functional>
#include <memory>
#include <nlohmann/json.hpp>
#include <ostream>
#include <set>
#include <string>

namespace {

auto key(const point_abs_om& pos) -> nlohmann::json {
    return {{"dimension", ""}, {"overmap", {pos.x(), pos.y()}}};
}

auto terrain(const point_abs_om& pos, const tripoint_om_omt& tile) -> std::string {
    auto params = key(pos);
    params["at"] = {tile.x(), tile.y(), tile.z()};
    return g->get_active_world()
        ->request("overmaps.terrain", params)
        .result.at("id")
        .get<std::string>();
}

auto save(const overmap& om) -> void {
    auto& world = *g->get_active_world();
    world.start_save_tx();
    try {
        om.save(dimension_id());
        world.commit_save_tx();
    } catch (...) {
        world.rollback_save_tx();
        throw;
    }
}

auto save_all() -> void {
    auto& world = *g->get_active_world();
    world.start_save_tx();
    try {
        get_primary_overmapbuffer().save(dimension_id());
        world.commit_save_tx();
    } catch (...) {
        world.rollback_save_tx();
        throw;
    }
}

auto reopen() -> void {
    forget_overmaps();
    auto& world = *g->get_active_world();
    world.reopen();
    world.allow_saves();
}

/// The groups that the server holds now. A rule that ran in the engine reaches it only with the
/// next flush, so this tells who applied the rule.
auto server_groups(const point_abs_om& pos) -> nlohmann::json {
    return g->get_active_world()->request("overmaps.groups", key(pos)).result.at("groups");
}

/// An overmap with nothing on it, in the save and not loaded.
auto save_empty(const point_abs_om& pos) -> void { save(*std::make_unique<overmap>(pos)); }

struct horde_options {
    tripoint_abs_sm at;
    tripoint_abs_sm target;
    std::string behaviour = "roam";
    int population = 7;
};
auto make_horde(const horde_options& options) -> mongroup {
    auto group = mongroup(mongroup_id("GROUP_ZOMBIE"), options.at, 1, options.population);
    group.horde = true;
    group.horde_behaviour = options.behaviour;
    group.target = options.target;
    group.nemesis_target = options.target;
    group.interest = 100;
    return group;
}

/// The saved overmap of the avatar, without groups. Hordes on it move.
struct horde_world {
    horde_world() {
        save_empty(home);
        rng_set_engine_seed(1);
    }
    /// Move until nobody stands on `at`. One step succeeds about once in three moves.
    static auto leave(const tripoint_abs_sm& at, const std::function<auto()->void>& move) -> void {
        for (auto tries = 0; tries < 200 && !buffer().groups_at(at).empty(); ++tries) { move(); }
        REQUIRE(buffer().groups_at(at).empty());
    }
    static auto buffer() -> overmapbuffer& { return get_primary_overmapbuffer(); }

    restore_on_out_of_scope<cata_default_random_engine> engine{rng_get_engine()};
    format_world place{save_format::V2_COMPRESSED_SQLITE3};
    point_abs_om home = project_to<coords::om>(get_avatar().abs_sm_pos().xy());
    point_abs_om east = home + point_east;
    /// The last submap of the home overmap in a row, and the one behind the border.
    tripoint_abs_sm edge = project_combine(home, tripoint_om_sm(2 * OMAPX - 1, 40, 0));
    tripoint_abs_sm beyond = edge + point_east;
};

} // namespace

/// Start with a saved overmap near the player so daily processing visits it. Check the server
/// before writing and a fresh session after two saves, including fields only the engine edits.
TEST_CASE("overmap store merges two saves with NPCs and radios", "[overmap][overmap_store][save]") {
    const auto fixture = format_world(save_format::V2_COMPRESSED_SQLITE3);
    const auto pos = project_to<coords::om>(get_avatar().abs_sm_pos().xy());
    const auto tile = tripoint_om_omt(11, 27, -1);
    const auto at = project_combine(pos, tripoint_om_sm(22, 54, 0));
    const auto who = make_shared_fast<npc>();
    who->randomize();
    who->setID(g->assign_npc_id(), true);
    who->spawn_at_sm(at);
    {
        const auto seed = std::make_unique<overmap>(pos);
        seed->insert_npc(who);
        seed->radios.emplace_back(point_om_sm(22, 54), 120, "before");
        save(*seed);
    }

    auto& buffer = get_primary_overmapbuffer();
    auto& om = buffer.get(pos);
    REQUIRE_FALSE(om.failed_to_load());
    REQUIRE(om.radios.size() == 1);
    auto& world = *g->get_active_world();
    REQUIRE(world.request("overmaps.groups", key(pos)).result.at("groups").empty());
    om.ter_set(tile, oter_id("forest"));
    CHECK(terrain(pos, tile) == "forest");
    auto group = mongroup(mongroup_id("GROUP_ZOMBIE"), at, 1, 25);
    group.dying = true;
    REQUIRE(buffer.create_horde(group) != nullptr);
    buffer.process_mongroups();
    const auto bins = world.request("overmaps.groups", key(pos)).result.at("groups");
    REQUIRE(bins.size() == 1);
    CHECK(bins.at(0).at(0).at("population") == 20);
    CHECK(bins.at(0).at(0).at("radius") == 0);
    om.radios.front().message = "first";
    save(om);

    om.ter_set(tile, oter_id("field"));
    om.radios.front().message = "second";
    const auto other = at + point(1, 0);
    REQUIRE(buffer.create_horde(mongroup(mongroup_id("GROUP_ZOMBIE"), other, 1, 7)) != nullptr);
    save(om);
    CHECK(world.request("overmaps.groups", key(pos)).result.at("groups").size() == 2);

    reopen();
    const auto& loaded = buffer.get(pos);
    REQUIRE_FALSE(loaded.failed_to_load());
    CHECK(loaded.ter(tile) == oter_id("field"));
    REQUIRE(loaded.radios.size() == 1);
    CHECK(loaded.radios.front().message == "second");
    CHECK(loaded.find_npc(who->getID()) != nullptr);
    const auto groups = buffer.groups_at(at);
    REQUIRE(groups.size() == 1);
    CHECK(groups.front()->population == 20);
    CHECK(groups.front()->radius == 0);
    const auto added = buffer.groups_at(other);
    REQUIRE(added.size() == 1);
    CHECK(added.front()->population == 7);
}

/// A new overmap must exist on the server before its first save. Clearing the buffer drops
/// the unsaved edit, so opening the same coordinates recovers the saved terrain.
TEST_CASE("generated overmaps are registered and discarded", "[overmap][overmap_store][save]") {
    const auto fixture = format_world(save_format::V2_COMPRESSED_SQLITE3);
    const auto pos = point_abs_om(-2, 3);
    const auto tile = tripoint_om_omt(17, 35, 0);
    auto& buffer = get_primary_overmapbuffer();
    auto& world = *g->get_active_world();
    REQUIRE_FALSE(world.overmap_exists("", pos));
    auto& om = buffer.get(pos);
    REQUIRE_FALSE(om.failed_to_load());
    CHECK(terrain(pos, tile) == om.ter(tile).id().str());
    om.clear_mon_groups();
    om.ter_set(tile, oter_id("forest"));
    save(om);
    REQUIRE(world.overmap_exists("", pos));
    CHECK(world.request("overmaps.groups", key(pos)).result.at("groups").empty());
    om.ter_set(tile, oter_id("field"));
    CHECK(terrain(pos, tile) == "field");
    if (GENERATE(false, true)) {
        world.start_save_tx();
        buffer.clear();
        world.rollback_save_tx();
    } else {
        buffer.clear();
    }
    CHECK_THROWS(terrain(pos, tile));
    reopen();
    CHECK(buffer.get(pos).ter(tile) == oter_id("forest"));
    CHECK(terrain(pos, tile) == "forest");
}

/// A migrated run can cross a row boundary. Both ends must reach the store before the next save.
TEST_CASE("the overmap store receives migrations across rows", "[overmap][overmap_store][save]") {
    const auto fixture = format_world(save_format::V2_COMPRESSED_SQLITE3);
    const auto pos = point_abs_om(4, -3);
    const auto area = OMAPX * OMAPY;
    auto layers = nlohmann::json::array();
    for (auto z = 0; z < OVERMAP_LAYERS; ++z) {
        layers.push_back(nlohmann::json::array({{"forest", area}}));
    }
    layers.at(OVERMAP_DEPTH) = nlohmann::json::array(
        {{"forest", OMAPX - 1}, {"mass_grave_north", 2}, {"forest", area - OMAPX - 1}});
    const auto data = nlohmann::json{
        {"layers", layers},
        {"monster_map", nlohmann::json::array()},
        {"monster_groups", nlohmann::json::array()}};
    REQUIRE(g->get_active_world()->write_overmap("", pos, [&](std::ostream& out) {
        out << "# version 30\n" << data;
    }));
    const auto& om = get_primary_overmapbuffer().get(pos);
    REQUIRE_FALSE(om.failed_to_load());
    for (const auto& tile : {tripoint_om_omt(OMAPX - 1, 0, 0), tripoint_om_omt(0, 1, 0)}) {
        CHECK(om.ter(tile) == oter_id("field"));
        CHECK(terrain(pos, tile) == "field");
    }
    save(om);
}

/// An unknown terrain ID from a removed mod becomes omt_obsolete in memory and must reach the
/// store so the overmap can still be saved.
TEST_CASE(
    "unknown terrain IDs stay saveable with the overmap store", "[overmap][overmap_store][save]") {
    const auto fixture = format_world(save_format::V2_COMPRESSED_SQLITE3);
    const auto pos = point_abs_om(5, -3);
    const auto area = OMAPX * OMAPY;
    auto layers = nlohmann::json::array();
    for (auto z = 0; z < OVERMAP_LAYERS; ++z) {
        layers.push_back(nlohmann::json::array({{"forest", area}}));
    }
    layers.at(OVERMAP_DEPTH) = nlohmann::json::array(
        {{"removed_mod_tile", 2}, {"forest", area - 2}});
    const auto data = nlohmann::json{
        {"layers", layers},
        {"monster_map", nlohmann::json::array()},
        {"monster_groups", nlohmann::json::array()}};
    REQUIRE(g->get_active_world()->write_overmap("", pos, [&](std::ostream& out) {
        out << "# version 30\n" << data;
    }));
    const overmap* om = nullptr;
    const auto warning = capture_debugmsg_during([&] {
        om = &get_primary_overmapbuffer().get(pos);
    });
    CHECK(warning.find("removed_mod_tile") != std::string::npos);
    REQUIRE(om != nullptr);
    REQUIRE_FALSE(om->failed_to_load());
    CHECK(terrain(pos, tripoint_om_omt(0, 0, 0)) == "omt_obsolete");
    CHECK(terrain(pos, tripoint_om_omt(1, 0, 0)) == "omt_obsolete");
    save(*om);
}

/// Groups carrying individual monsters serialize relative to the current map origin, so shifting
/// the map without touching the group must still save cleanly.
TEST_CASE("embedded monster groups save after the map shifts", "[overmap][overmap_store][save]") {
    const auto fixture = format_world(save_format::V2_COMPRESSED_SQLITE3);
    const auto pos = point_abs_om(6, -3);
    const auto at = project_combine(pos, tripoint_om_sm(10, 10, 0));
    auto& buffer = get_primary_overmapbuffer();
    auto& seeded = buffer.get(pos);
    REQUIRE_FALSE(seeded.failed_to_load());
    seeded.clear_mon_groups();
    auto group = mongroup(mongroup_id("GROUP_ZOMBIE"), at, 1, 1);
    group.horde = true;
    auto z = monster(mtype_id("mon_zombie"), tripoint_bub_ms::zero());
    z.wander_to(tripoint_bub_ms(5, 5, 0), 10);
    group.monsters.push_back(z);
    REQUIRE(buffer.create_horde(group) != nullptr);
    save(seeded);

    reopen();
    const auto& om = buffer.get(pos);
    REQUIRE_FALSE(om.failed_to_load());
    save(om);
    get_avatar().setpos(get_avatar().bub_pos() + point_rel_ms(SEEX, 0));
    get_map().shift(point_rel_sm(1, 0));
    save(om);
}

/// Reopening the world without clearing loaded overmaps (as forked test processes do) must
/// re-register the overmap with the fresh server before the next edit or save.
TEST_CASE("overmap store re-registers after world reopen", "[overmap][overmap_store][save]") {
    const auto fixture = format_world(save_format::V2_COMPRESSED_SQLITE3);
    const auto pos = point_abs_om(7, -3);
    const auto tile = tripoint_om_omt(12, 13, 0);
    auto& buffer = get_primary_overmapbuffer();
    auto& om = buffer.get(pos);
    REQUIRE_FALSE(om.failed_to_load());
    auto& world = *g->get_active_world();
    world.reopen();
    world.allow_saves();
    om.ter_set(tile, oter_id("forest"));
    CHECK(terrain(pos, tile) == "forest");
    save(om);
}

/// A horde walks onto an overmap that is only in the save. It must be there once, on the server and
/// after a reload, because both programs keep a copy of the groups.
TEST_CASE("the store moves a horde to a saved overmap", "[overmap][overmap_store][horde][save]") {
    const auto world = horde_world();
    auto& buffer = world.buffer();
    save_empty(world.east);
    const auto target = world.edge + point(20, 0);
    REQUIRE(buffer.create_horde(make_horde({.at = world.edge, .target = target})) != nullptr);
    world.leave(world.edge, [&] { buffer.move_hordes(); });

    CHECK(server_groups(world.home).empty());
    const auto moved = server_groups(world.east);
    REQUIRE(moved.size() == 1);
    CHECK(moved.at(0).at(0).at("population") == 7);
    REQUIRE(buffer.groups_at(world.beyond).size() == 1);

    save_all();
    reopen();
    CHECK(buffer.groups_at(world.edge).empty());
    const auto found = buffer.groups_at(world.beyond);
    REQUIRE(found.size() == 1);
    CHECK(found.front()->population == 7);
    CHECK(found.front()->target == target);
    CHECK(server_groups(world.home).empty());
    CHECK(server_groups(world.east).size() == 1);
}

/// The neighbour is broken in the save and nobody loaded it yet. The horde waits outside its owner
/// and the other hordes go on, instead of a failed request that stops all of them.
TEST_CASE("an unread broken overmap keeps a horde out", "[overmap][overmap_store][horde][save]") {
    const auto world = horde_world();
    auto& buffer = world.buffer();
    g->get_active_world()->write_overmap("", world.east, [](std::ostream& out) {
        out << "not an overmap";
    });
    const auto target = world.edge + point(20, 0);
    REQUIRE(buffer.create_horde(make_horde({.at = world.edge, .target = target})) != nullptr);
    const auto messages = capture_debugmsg_during([&] {
        world.leave(world.edge, [&] { buffer.move_hordes(); });
    });
    CAPTURE(messages);
    CHECK(buffer.get(world.east).failed_to_load());
    const auto waiting = server_groups(world.home);
    REQUIRE(waiting.size() == 1);
    CHECK(waiting.at(0).at(1).at(0).at(0) == world.beyond.x());
    CHECK(waiting.at(0).at(0).at("population") == 7);
}

/// A noise gives a horde a new target and interest. A nemesis and a group that is no horde stay as
/// they are.
TEST_CASE("the store lets hordes hear a signal", "[overmap][overmap_store][horde][save]") {
    const auto world = horde_world();
    auto& buffer = world.buffer();
    const auto at = project_combine(world.home, tripoint_om_sm(100, 100, 0));
    const auto far = at + point(50, 0);
    auto horde = make_horde({.at = at, .target = far});
    horde.interest = 15;
    REQUIRE(buffer.create_horde(horde) != nullptr);
    REQUIRE(buffer.create_horde(make_horde({.at = at, .target = far, .behaviour = "nemesis"}))
            != nullptr);
    auto resident = make_horde({.at = at, .target = far});
    resident.horde = false;
    REQUIRE(buffer.create_horde(resident) != nullptr);
    const auto noise = at + point(3, 0);
    buffer.signal_hordes(noise, 6);

    const auto check = [&] {
        const auto groups = buffer.groups_at(at);
        REQUIRE(groups.size() == 3);
        for (const auto* const group : groups) {
            const auto hears = group->horde && group->horde_behaviour == "roam";
            CAPTURE(group->horde, group->horde_behaviour);
            CHECK(group->target == (hears ? noise : far));
            // 15 for each submap of power that is left: 6 + 1 - 3.
            CHECK(group->interest == (hears ? 60 : 100));
        }
    };
    CHECK(
        std::ranges::count_if(server_groups(world.home),
                              [](const auto& bin) { return bin.at(0).value("interest", 0) == 60; })
        == 1);
    check();
    save_all();
    reopen();
    check();
}

/// Stored zombies become a horde. Each must be in one place only, before and after a reload: the
/// engine owns the stored monsters and the server the groups.
TEST_CASE("the store takes stray zombies into a horde", "[overmap][overmap_store][horde][save]") {
    const auto wandering = override_option("WANDER_SPAWNS", "true");
    const auto world = horde_world();
    auto& buffer = world.buffer();
    const auto local = tripoint_om_sm(120, 120, 0);
    const auto store = [&](const std::string& type, const std::string& name) -> monster& {
        const auto at = project_to<coords::ms>(project_combine(world.home, local));
        auto critter = monster(mtype_id(type), abs_to_bub(at));
        critter.unique_name = name;
        critter.set_horde_attraction(MHA_ALWAYS);
        return buffer.get(world.home).monster_map->emplace(local, critter)->second;
    };
    store("mon_zombie", "first");
    store("mon_zombie", "second");
    store("mon_zombie", "shy").set_horde_attraction(MHA_NEVER);
    store("mon_zombie", "wanted").mission_id = 5;
    store("mon_dog", "dog");
    buffer.move_hordes();

    REQUIRE(server_groups(world.home).size() == 1);
    CHECK(server_groups(world.home).at(0).at(0).at("monsters").size() == 2);
    const auto check = [&] {
        auto stayed = std::set<std::string>{};
        for (const auto& [at, critter] : *buffer.get(world.home).monster_map) {
            stayed.insert(critter.unique_name);
        }
        CHECK(stayed == std::set<std::string>{"dog", "shy", "wanted"});
        const auto groups = buffer.groups_at(project_combine(world.home, local));
        REQUIRE(groups.size() == 1);
        CHECK(groups.front()->horde);
        CHECK(groups.front()->population == 0);
        auto joined = std::set<std::string>{};
        for (const auto& critter : groups.front()->monsters) { joined.insert(critter.unique_name); }
        CHECK(joined == std::set<std::string>{"first", "second"});
    };
    check();
    save_all();
    reopen();
    check();
}

/// A nemesis learns where the player is, walks onto land that nobody made yet and is dropped. The
/// server cannot make land, so it asks for it and the engine repeats the request.
TEST_CASE("the store lets a nemesis follow and drops it", "[overmap][overmap_store][horde][save]") {
    const auto world = horde_world();
    auto& buffer = world.buffer();
    REQUIRE_FALSE(g->get_active_world()->overmap_exists("", world.east));
    REQUIRE(
        buffer.create_horde(
            make_horde({.at = world.edge, .target = world.edge, .behaviour = "nemesis"}))
        != nullptr);
    const auto player = world.beyond + point(20, 0);
    buffer.signal_nemesis(player);
    CHECK(server_groups(world.home).at(0).at(0).at("nemesis_target").at(0) == player.x());
    world.leave(world.edge, [&] { buffer.move_nemesis(); });

    const auto on_server = [](const point_abs_om& pos) {
        return std::ranges::count_if(server_groups(pos), [](const auto& bin) {
            return bin.at(0).value("horde_behaviour", "") == "nemesis";
        });
    };
    const auto hunters = [&] {
        return std::ranges::
            count(buffer.groups_at(world.beyond), "nemesis", &mongroup::horde_behaviour);
    };
    // The new land can hand other groups of its own over the border.
    CHECK(on_server(world.home) == 0);
    CHECK(on_server(world.east) == 1);
    CHECK(hunters() == 1);
    save_all();
    reopen();
    REQUIRE(hunters() == 1);
    for (const auto* const group : buffer.groups_at(world.beyond)) {
        if (group->horde_behaviour == "nemesis") { CHECK(group->nemesis_target == player); }
    }

    buffer.remove_nemesis();
    CHECK(on_server(world.east) == 0);
    CHECK(hunters() == 0);
    save_all();
    reopen();
    CHECK(hunters() == 0);
}

/// A mod script chooses the target of a horde that is due. This one also edits the group and makes
/// another horde, which must survive although the server answers with groups of its own.
TEST_CASE("the store asks horde scripts for a target", "[overmap][overmap_store][horde][lua]") {
    const auto world = horde_world();
    auto& buffer = world.buffer();
    const auto at = project_combine(world.home, tripoint_om_sm(60, 60, 0));
    const auto other = at + point(30, 0);
    const auto target = at + point(0, 40);
    auto game = DynamicDataLoader::get_instance().lua->lua["game"];
    const auto before = game["horde_behaviours"].get<sol::object>();
    const auto restore = on_out_of_scope([&] { game["horde_behaviours"] = before; });
    auto runs = 0;
    auto scripts = DynamicDataLoader::get_instance().lua->lua.create_table();
    scripts["test_script"] = [&](sol::table params) {
        ++runs;
        params["group"].get<mongroup&>().population = 9;
        auto results = params["results"].get<sol::table>();
        results["target"] = target;
        results["interest"] = 70;
        buffer.create_horde(make_horde({.at = other, .target = other + point(9, 0)}));
    };
    game["horde_behaviours"] = scripts;
    auto due = make_horde({.at = at, .target = at, .behaviour = "test_script"});
    REQUIRE(buffer.create_horde(due) != nullptr);
    buffer.move_hordes();

    CHECK(runs == 1);
    const auto groups = server_groups(world.home);
    REQUIRE(groups.size() == 2);
    const auto scripted = std::ranges::find_if(groups, [](const auto& bin) {
        return bin.at(0).at("horde_behaviour") == "test_script";
    });
    REQUIRE(scripted != groups.end());
    CHECK(scripted->at(0).at("population") == 9);
    CHECK(scripted->at(0).at("interest") == 70);
    CHECK(scripted->at(0).at("target") == nlohmann::json{target.x(), target.y(), target.z()});
}
