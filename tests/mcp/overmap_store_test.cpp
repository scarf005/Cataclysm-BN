#include "avatar.h"
#include "catch/catch.hpp"
#include "coordinates.h"
#include "debug.h"
#include "engine_client/calculation.h"
#include "fresh_world.h"
#include "game.h"
#include "game/map_constants.h"
#include "map/map.h"
#include "mongroup.h"
#include "monster.h"
#include "npc.h"
#include "overmap/overmap.h"
#include "overmap/overmapbuffer.h"
#include "overmap/overmapbuffer_registry.h"
#include "world.h"

#include <memory>
#include <nlohmann/json.hpp>
#include <ostream>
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

auto reopen() -> void {
    forget_overmaps();
    auto& world = *g->get_active_world();
    world.reopen();
    world.allow_saves();
}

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
TEST_CASE("unknown terrain IDs stay saveable with the overmap store",
          "[overmap][overmap_store][save]") {
    const auto fixture = format_world(save_format::V2_COMPRESSED_SQLITE3);
    const auto pos = point_abs_om(5, -3);
    const auto area = OMAPX * OMAPY;
    auto layers = nlohmann::json::array();
    for (auto z = 0; z < OVERMAP_LAYERS; ++z) {
        layers.push_back(nlohmann::json::array({{"forest", area}}));
    }
    layers.at(OVERMAP_DEPTH) =
        nlohmann::json::array({{"removed_mod_tile", 2}, {"forest", area - 2}});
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
