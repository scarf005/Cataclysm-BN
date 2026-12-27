#include "avatar.h"
#include "cached_options.h"
#include "cata_utility.h"
#include "catacharset.h"
#include "catalua/catalua_impl.h"
#include "catalua/lua_use_options.h"
#include "catalua_sol.h"
#include "catch/catch.hpp"
#include "coordinates.h"
#include "debug.h"
#include "event/records.h"
#include "filesystem.h"
#include "game.h"
#include "init.h"
#include "item.h"
#include "iuse.h"
#include "map/map.h"
#include "map/mapbuffer.h"
#include "map/mapbuffer_registry.h"
#include "map/submap.h"
#include "map/submap_load_manager.h"
#include "map_helpers.h"
#include "map_memory.h"
#include "mcp/fresh_world.h"
#include "mcp/lua_use_copy.h"
#include "monster.h"
#include "morale_store.h"
#include "npc.h"
#include "player_helpers.h"
#include "safemode_ui.h"
#include "sqlite3.h"
#include "state_helpers.h"
#include "world.h"

#include <algorithm>
#include <atomic>
#include <filesystem>
#include <functional>
#include <istream>
#include <iterator>
#include <memory>
#include <ostream>
#include <ranges>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {

const auto dimension_save_omt = tripoint_abs_omt(31000, 32000, 0);
const auto dimension_save_om = point_abs_om(33000, 34000);
const auto dimension_save_mmr = tripoint_abs_mmr::zero();

auto write_empty_json(std::ostream& out) -> void { out << "[]"; }

auto read_empty_json(JsonIn& jsin) -> void {
    jsin.start_array();
    jsin.end_array();
}

auto write_text(std::ostream& out) -> void { out << "data"; }

auto read_text(std::istream& in) -> void {
    auto value = std::string{};
    in >> value;
}

auto read_all(const std::string& name) -> std::string {
    auto text = std::string{};
    g->get_active_world()->read_from_file(name, [&](std::istream& in) {
        text.assign(std::istreambuf_iterator<char>(in), {});
    });
    return text;
}

/// A world of its own in the save folder, which goes away with this object.
struct temporary_world {
    WORLDINFO info;

    temporary_world(const std::string& name, save_format format) {
        info.world_name = name + get_pid_string();
        info.world_save_format = format;
    }
    temporary_world(const temporary_world&) = delete;
    auto operator=(const temporary_world&) -> temporary_world& = delete;
    ~temporary_world() { remove_tree(info.folder_path()); }
};

auto dimension_data_file(const std::string& dim_id) -> std::string {
    return "dimension_data_" + dim_id + ".gsav";
}

auto write_player_dimension_records(world& w, const std::string& dim_id) -> void {
    REQUIRE(w.write_overmap_player_visibility(dim_id, dimension_save_om, write_text));
    REQUIRE(w.write_player_mm_omt(dim_id, dimension_save_mmr, write_empty_json));
}

auto write_dimension_save_records(world& w, const std::string& dim_id) -> void {
    REQUIRE(w.write_map_omt(dim_id, dimension_save_omt, write_empty_json));
    REQUIRE(w.write_overmap(dim_id, dimension_save_om, write_text));
    write_player_dimension_records(w, dim_id);
    REQUIRE(w.write_to_file(dimension_data_file(dim_id), write_empty_json));
}

auto check_player_dimension_records(world& w, const std::string& dim_id, bool expected) -> void {
    CAPTURE(dim_id, expected);
    CHECK(w.read_overmap_player_visibility(dim_id, dimension_save_om, read_text) == expected);
    CHECK(w.read_player_mm_omt(dim_id, dimension_save_mmr, read_empty_json) == expected);
}

auto check_dimension_save_records(world& w, const std::string& dim_id, bool expected) -> void {
    CAPTURE(dim_id, expected);
    CHECK(w.read_map_omt(dim_id, dimension_save_omt, read_empty_json) == expected);
    CHECK(w.read_overmap(dim_id, dimension_save_om, read_text) == expected);
    check_player_dimension_records(w, dim_id, expected);
    CHECK(w.file_exist(dimension_data_file(dim_id)) == expected);
}

/// Fill a square with floor and one rock.
auto make_square(mapbuffer& buffer, const dimension_id& dim, const ter_str_id& corner) -> void {
    const auto base = project_to<coords::sm>(dimension_save_omt);
    for (const auto offset : {point_zero, point_east, point_south, point_south_east}) {
        auto sm = std::make_unique<submap>(base + offset, dim);
        sm->set_all_ter(ter_id("t_floor"));
        sm->set_ter(point_sm_ms::zero(), corner.id());
        REQUIRE(buffer.add_submap(base + offset, sm));
    }
}

auto corner_of(const submap* sm) -> std::string {
    return sm == nullptr ? "missing" : sm->get_ter(point_sm_ms::zero()).id().str();
}

} // namespace

TEST_CASE("sqlite save rollback preserves resident and evicted map data", "[world][sqlite]") {
    const auto evicted = GENERATE(false, true);
    CAPTURE(evicted);
    auto* const w = g->get_active_world();
    REQUIRE(w != nullptr);
    REQUIRE(w->info->world_save_format == save_format::V2_COMPRESSED_SQLITE3);
    const auto dim = dimension_id("sqlite_save_rollback_" + get_pid_string());
    const auto cleanup = on_out_of_scope([&]() {
        w->rollback_save_tx();
        MAPBUFFER_REGISTRY.unload_dimension(dim);
        CHECK(w->delete_dimension_data(dim.str()));
    });
    const auto restore_mapgen = restore_on_out_of_scope<bool>(disable_mapgen);
    disable_mapgen = false;
    auto& buffer = MAPBUFFER_REGISTRY.get(dim);
    const auto base = project_to<coords::sm>(dimension_save_omt);
    make_square(buffer, dim, ter_str_id("t_rock"));
    if (evicted) { buffer.unload_omt(dimension_save_omt); }
    REQUIRE_FALSE(w->has_dimension_data(dim.str()));
    w->start_save_tx();
    buffer.save();
    w->rollback_save_tx();
    CHECK_FALSE(w->is_save_tx_active());
    CHECK_FALSE(w->has_dimension_data(dim.str()));

    w->start_save_tx();
    buffer.save();
    w->commit_save_tx();
    REQUIRE(w->has_dimension_data(dim.str()));
    buffer.clear();
    buffer.preload_omt(dimension_save_omt);
    const auto* restored = buffer.lookup_submap_in_memory(base);
    REQUIRE(restored != nullptr);
    CHECK(restored->get_ter(point_sm_ms::zero()) == ter_id("t_rock"));
    CHECK(restored->get_ter(point_sm_ms(1, 1)) == ter_id("t_floor"));
}

/// Looks up an OMT that is not on disk, then saves the OMT. Expects the next lookup to read the
/// saved OMT from disk. Also looks up the OMT between save() and the commit, as an on_game_save
/// Lua hook can. That lookup must find what the open save has.
TEST_CASE("finds a saved OMT after an earlier lookup missed it", "[world][sqlite]") {
    const auto evicted = GENERATE(false, true);
    CAPTURE(evicted);
    auto* const w = g->get_active_world();
    REQUIRE(w != nullptr);
    const auto dim = dimension_id("missing_omt_cache_" + get_pid_string());
    const auto cleanup = on_out_of_scope([&]() {
        MAPBUFFER_REGISTRY.unload_dimension(dim);
        CHECK(w->delete_dimension_data(dim.str()));
    });
    const auto restore_mapgen = restore_on_out_of_scope<bool>(disable_mapgen);
    disable_mapgen = false;
    auto& buffer = MAPBUFFER_REGISTRY.get(dim);
    const auto base = project_to<coords::sm>(dimension_save_omt);
    REQUIRE(buffer.lookup_submap(base) == nullptr);

    make_square(buffer, dim, ter_str_id("t_rock"));
    if (evicted) { buffer.unload_omt(dimension_save_omt); }
    w->start_save_tx();
    buffer.save();
    CHECK(buffer.lookup_submap(base) != nullptr);
    w->commit_save_tx();
    buffer.unload_omt(dimension_save_omt, false);
    REQUIRE(buffer.lookup_submap_in_memory(base) == nullptr);

    const auto* restored = buffer.lookup_submap(base);
    REQUIRE(restored != nullptr);
    CHECK(restored->get_ter(point_sm_ms::zero()) == ter_id("t_rock"));
}

/// exp-server lends a square once. Saves a square with a rock in the corner and expects that its
/// contents survive each way in which the engine lets go of it.
TEST_CASE("a lent square comes back with its changes", "[world][save][mapbuffer]") {
    auto* const w = g->get_active_world();
    REQUIRE(w != nullptr);
    const auto dim = dimension_id("lent_square_" + get_pid_string());
    const auto cleanup = on_out_of_scope([&]() {
        w->rollback_save_tx();
        MAPBUFFER_REGISTRY.unload_dimension(dim);
        CHECK(w->delete_dimension_data(dim.str()));
    });
    const auto restore_mapgen = restore_on_out_of_scope<bool>(disable_mapgen);
    disable_mapgen = false;
    auto& buffer = MAPBUFFER_REGISTRY.get(dim);
    const auto base = project_to<coords::sm>(dimension_save_omt);
    make_square(buffer, dim, ter_str_id("t_rock"));
    w->start_save_tx();
    buffer.save();
    w->commit_save_tx();
    buffer.unload_omt(dimension_save_omt, false);

    SECTION("a change at the lazy border of the map counts") {
        const auto restore_cache = restore_on_out_of_scope(retained_omt_cache_length);
        retained_omt_cache_length = 1;
        REQUIRE(buffer.preload_omt(dimension_save_omt));
        auto loader = submap_load_manager{};
        // The loader keeps one column that nobody wants, so the second one drives out the first.
        for (const auto x : {0, 2}) {
            const auto begin = base.xy() + point_rel_sm(x, 0);
            const auto handle = loader.request_load(
                load_request_source::lazy_border, dim, begin, begin + point_rel_sm(2, 2));
            loader.update(true);
            // As a vehicle that rolls over the edge does.
            if (auto* const sm = buffer.lookup_submap_in_memory(base)) {
                sm->set_ter(point_sm_ms::zero(), ter_id("t_dirt"));
            }
            loader.release_load(handle);
            loader.update(true);
        }
        loader.update(false);
        REQUIRE(buffer.lookup_submap_in_memory(base) == nullptr);
        CHECK(corner_of(buffer.lookup_submap(base)) == "t_dirt");
    }
    SECTION("one terrain over the whole square counts") {
        REQUIRE(buffer.preload_omt(dimension_save_omt));
        buffer.fill_terrain({
            .begin = base.xy(),
            .end = base.xy() + point_rel_sm(2, 2),
            .terrain = ter_id("t_dirt"),
        });
        buffer.unload_omt(dimension_save_omt);
        CHECK(corner_of(buffer.lookup_submap(base)) == "t_dirt");
    }
    SECTION("a variable on a square of one terrain counts") {
        const auto high = tripoint_abs_omt(dimension_save_omt.xy(), OVERMAP_HEIGHT);
        const auto top = project_to<coords::sm>(high);
        REQUIRE(buffer.lookup_submap(top) == nullptr);
        for (const auto offset : {point_zero, point_east, point_south, point_south_east}) {
            auto sm = std::make_unique<submap>(top + offset, dim);
            sm->is_uniform = true;
            sm->set_all_ter(ter_id("t_open_air"));
            REQUIRE(buffer.add_submap(top + offset, sm));
        }
        SECTION("without one mapgen makes it again") {
            buffer.unload_omt(high);
            CHECK(buffer.lookup_submap(top) == nullptr);
        }
        SECTION("with one it is kept") {
            const auto here = project_to<coords::ms>(top);
            const auto lookup = mapbuffer_lookup_options{
                .mode = mapbuffer_lookup_mode::resident_only};
            buffer.ter_vars(here, lookup)->set("note", "kept");
            buffer.unload_omt(high);
            REQUIRE(buffer.lookup_submap(top) != nullptr);
            CHECK(buffer.ter_vars(here, lookup)->get("note", "") == "kept");
        }
    }
    SECTION("a square unloaded before an aborted save does not replace a later change") {
        const auto change = [&](const ter_str_id& corner) {
            buffer.lookup_submap(base)->set_ter(point_sm_ms::zero(), corner.id());
            buffer.unload_omt(dimension_save_omt);
        };
        change(ter_str_id("t_dirt"));
        w->start_save_tx();
        buffer.save();
        w->rollback_save_tx();
        CHECK(corner_of(buffer.lookup_submap(base)) == "t_dirt");
        change(ter_str_id("t_grass"));
        w->start_save_tx();
        buffer.save();
        w->commit_save_tx();
        buffer.clear();
        CHECK(corner_of(buffer.lookup_submap(base)) == "t_grass");
    }
    SECTION("one of several threads loads it") {
        auto loaded = std::atomic_int{0};
        {
            auto threads = std::vector<std::jthread>{};
            for (auto i = 0; i < 8; ++i) {
                threads.emplace_back([&]() { loaded += buffer.preload_omt(dimension_save_omt); });
            }
        }
        CHECK(loaded == 1);
        CHECK(corner_of(buffer.lookup_submap_in_memory(base)) == "t_rock");
    }
    SECTION("clear drops changes since the save") {
        buffer.lookup_submap(base)->set_ter(point_sm_ms::zero(), ter_id("t_dirt"));
        buffer.clear();
        CHECK(corner_of(buffer.lookup_submap(base)) == "t_rock");
    }
    SECTION("scratch space reads it without a loan") {
        auto scratch = mapbuffer{};
        scratch.set_dimension_id(dim);
        CHECK(corner_of(scratch.lookup_submap(base)) == "t_rock");
        scratch.clear();
        CHECK(buffer.preload_omt(dimension_save_omt));
    }
}

/// Loads and unloads a square of the bubble's own dimension that no save has yet. A square that the
/// bubble covers only in part must stay whole in memory, so that a later unload cannot write half
/// of it.
TEST_CASE("a square that is not saved yet stays whole", "[world][save][mapbuffer]") {
    clear_all_state();
    auto& here = get_map();
    const auto place = here.get_abs_sub();
    const auto cleanup = on_out_of_scope([&]() {
        here.load(place, true);
        clear_all_state();
    });
    const auto restore_mapgen = restore_on_out_of_scope<bool>(disable_mapgen);
    disable_mapgen = false;
    const auto dim = here.get_bound_dimension();
    auto& buffer = MAPBUFFER_REGISTRY.get(dim);

    SECTION("away from the bubble it can be looked up and unloaded without a save") {
        const auto base = project_to<coords::sm>(dimension_save_omt);
        make_square(buffer, dim, ter_str_id("t_rock"));
        buffer.unload_omt(dimension_save_omt);
        REQUIRE(buffer.lookup_submap(base) != nullptr);
        buffer.unload_omt(dimension_save_omt, false);
        REQUIRE(buffer.lookup_submap_in_memory(base) == nullptr);
        CHECK(corner_of(buffer.lookup_submap(base)) == "t_rock");
        buffer.unload_omt(dimension_save_omt, false);
    }
    SECTION("at the edge of the bubble it stays") {
        // One submap beyond the west edge, in a square that also has the first column of the
        // bubble.
        here.load(place + point_rel_sm(place.x() % 2 == 0 ? 1 : 0, 0), true);
        const auto inner = tripoint_abs_sm(here.get_abs_sub(), 0);
        const auto outer = inner + tripoint_rel_sm(-1, 0, 0);
        const auto omt = project_to<coords::omt>(outer);
        REQUIRE(omt == project_to<coords::omt>(inner));
        if (buffer.lookup_submap_in_memory(outer) == nullptr) {
            auto sm = std::make_unique<submap>(outer, dim);
            sm->set_all_ter(ter_id("t_rock"));
            REQUIRE(buffer.add_submap(outer, sm));
        }
        const auto message = capture_debugmsg_during([&]() { buffer.unload_omt(omt); });
        CHECK(message.contains("reality bubble"));
        CHECK(buffer.lookup_submap_in_memory(outer) != nullptr);
        CHECK(buffer.lookup_submap_in_memory(inner) != nullptr);
    }
}

/// A save with a document that the server cannot write must not reach the save folder at all, also
/// not the documents before and after it. Puts a path outside of the world between two good files.
TEST_CASE("a save with a failed document changes nothing", "[world][save]") {
    auto* const w = g->get_active_world();
    REQUIRE(w != nullptr);
    const auto cleanup = on_out_of_scope([&]() { w->rollback_save_tx(); });
    const auto write = [&](const std::string& path, const std::string& text) {
        return w->write_to_file(path, [&](std::ostream& out) { out << text; }, "");
    };
    REQUIRE(write("failed_save_a.json", "old"));
    REQUIRE(write("failed_save_b.json", "old"));

    w->start_save_tx();
    CHECK(write("failed_save_a.json", "new"));
    CHECK(read_all("failed_save_a.json") == "new");
    CHECK_FALSE(write("../outside.json", "new"));
    CHECK(write("failed_save_b.json", "new"));
    CHECK_THROWS_AS(w->commit_save_tx(), std::runtime_error);
    CHECK_FALSE(w->is_save_tx_active());
    CHECK(read_all("failed_save_a.json") == "old");
    CHECK(read_all("failed_save_b.json") == "old");

    w->start_save_tx();
    CHECK(write("failed_save_a.json", "new"));
    w->commit_save_tx();
    CHECK(read_all("failed_save_a.json") == "new");
}

/// A hook of a save can ask for another save. That one must fail, and the first one must go on.
TEST_CASE("a save inside a save leaves the first one open", "[world][save]") {
    auto* const w = g->get_active_world();
    REQUIRE(w != nullptr);
    const auto cleanup = on_out_of_scope([&]() { w->rollback_save_tx(); });
    w->start_save_tx();
    REQUIRE(w->write_to_file("nested_save.json", write_text));
    CHECK_FALSE(g->save(false));
    REQUIRE(w->is_save_tx_active());
    w->commit_save_tx();
    CHECK(read_all("nested_save.json") == "data");
}

/// A game that has not loaded completely must not replace the save. Opens a world as a load does
/// and expects every kind of write to fail until allow_saves().
TEST_CASE("a world takes no writes before the game is loaded", "[world][save]") {
    const auto format = GENERATE(save_format::V1, save_format::V2_COMPRESSED_SQLITE3);
    CAPTURE(format);
    auto place = temporary_world("한국어 % 세계 ", format);
    auto w = world(&place.info);
    CHECK_THROWS(w.start_save_tx());
    CHECK_THROWS(w.write_map_omt("", dimension_save_omt, write_empty_json));
    CHECK_FALSE(w.write_to_file("master.gsav", write_text, ""));
    CHECK_FALSE(w.file_exist("master.gsav"));

    w.allow_saves();
    write_dimension_save_records(w, "차원");
    check_dimension_save_records(w, "차원", true);
    CHECK(file_exist(place.info.folder_path() + "/map.sqlite3")
          == (format == save_format::V2_COMPRESSED_SQLITE3));
}

/// The debug menu can change the save id. The character must still know its map afterwards, and the
/// old save must keep its own copy.
TEST_CASE("a renamed character keeps its map memory", "[world][save]") {
    auto place = temporary_world("rename_player_", save_format::V2_COMPRESSED_SQLITE3);
    auto w = world(&place.info);
    w.allow_saves();
    const auto old_id = g->u.get_save_id();
    const auto restore = on_out_of_scope([&]() { g->u.set_save_id(old_id); });
    write_player_dimension_records(w, "");
    REQUIRE(w.rename_player(old_id, "나기"));
    check_player_dimension_records(w, "", true);
    g->u.set_save_id("나기");
    check_player_dimension_records(w, "", true);
}

/// Converts a world of loose files and expects every document in the new world, and the old files
/// in the backup.
TEST_CASE("a converted world keeps its documents", "[world][save]") {
    auto place = temporary_world("convert_", save_format::V1);
    auto backup = temporary_world("convert_backup_", save_format::V1);
    {
        auto w = world(&place.info);
        w.allow_saves();
        write_dimension_save_records(w, "");
        REQUIRE(w.write_to_file("master.gsav", write_text));
    }
    CHECK(convert_world(place.info.folder_path(), backup.info.folder_path())
          == backup.info.world_name);
    place.info.world_save_format = save_format::V2_COMPRESSED_SQLITE3;
    CHECK(file_exist(place.info.folder_path() + "/map.sqlite3"));
    for (auto* const info : {&place.info, &backup.info}) {
        auto w = world(info);
        check_dimension_save_records(w, "", true);
        CHECK(w.file_exist("master.gsav"));
    }
}

/// A save can be safe in the journal of the server and not in its place yet, here because another
/// program is writing the map. Deletes a dimension then. The dimension must not come back, and the
/// next save must work.
TEST_CASE("a dimension deleted after a packed save stays away", "[world][sqlite][save]") {
    auto place = temporary_world("packed_delete_", save_format::V2_COMPRESSED_SQLITE3);
    auto w = world(&place.info);
    w.allow_saves();
    auto* other = static_cast<sqlite3*>(nullptr);
    REQUIRE(sqlite3_open((place.info.folder_path() + "/map.sqlite3").c_str(), &other) == SQLITE_OK);
    w.start_save_tx();
    write_dimension_save_records(w, "lab");
    REQUIRE(sqlite3_exec(other, "BEGIN IMMEDIATE", nullptr, nullptr, nullptr) == SQLITE_OK);
    w.commit_save_tx();
    REQUIRE(file_exist(place.info.folder_path() + "/.exp-save.sqlite3"));
    CHECK_FALSE(w.delete_dimension_data("lab"));
    REQUIRE(sqlite3_exec(other, "ROLLBACK", nullptr, nullptr, nullptr) == SQLITE_OK);
    sqlite3_close(other);

    CHECK(w.delete_dimension_data("lab"));
    w.start_save_tx();
    REQUIRE(w.write_map_omt("", dimension_save_omt, write_empty_json));
    CHECK_NOTHROW(w.commit_save_tx());
    check_dimension_save_records(w, "lab", false);
}

/// A hook of the save writes a file that the server refuses, so the commit fails. The list of
/// characters must not name one whose first save has failed, and the character must still remember
/// a part of the map that is far away.
TEST_CASE("a character whose first save failed is not in the list", "[world][save]") {
    clear_all_state();
    auto* const w = g->get_active_world();
    const auto old_id = g->u.get_save_id();
    const auto old_saves = w->info->world_saves;
    auto& lua = DynamicDataLoader::get_instance().lua->lua;
    auto hooks = lua["game"]["hooks"].get<sol::table>();
    const auto old_hooks = hooks["on_game_save"].get<sol::object>();
    const auto cleanup = on_out_of_scope([&]() {
        hooks["on_game_save"] = old_hooks;
        switch_character(old_id);
        w->info->world_saves = old_saves;
    });
    switch_character("never_saved_" + get_pid_string());
    const auto save = save_t::from_save_id(g->u.get_save_id());
    auto save_hooks = lua.create_table();
    save_hooks[1] = [&](sol::table /*params*/) {
        CHECK_FALSE(w->write_to_file("../outside.json", write_text, ""));
    };
    hooks["on_game_save"] = save_hooks;
    const auto far = g->u.abs_pos() + tripoint_rel_ms(5000, 0, 0);
    g->u.memorize_symbol(far, 7);
    CHECK_FALSE(g->save(false));
    CHECK_FALSE(w->info->save_exists(save));
    CHECK(g->u.get_memorized_symbol(far) == 7);
    hooks["on_game_save"] = old_hooks;
    CHECK(g->save(false));
    CHECK(w->info->save_exists(save));
}

/// The server refuses a character whose file name would be too long. What the character remembers
/// of the map must still be there for the next save.
TEST_CASE("map memory outlives a save that failed", "[world][save][map_memory]") {
    const auto old_id = g->u.get_save_id();
    const auto cleanup = on_out_of_scope([&]() { g->u.set_save_id(old_id); });
    auto memory = map_memory{};
    const auto pos = tripoint_abs_ms(12345, 23456, 0);
    memory.memorize_symbol(pos, 7);
    g->u.set_save_id(std::string(250, 'x'));
    CHECK_THROWS(memory.save());
    CHECK(memory.get_symbol(pos) == 7);
}

/// The server refuses a character whose file name would be too long, so the save before a travel to
/// another dimension fails. The player must stay in the seat, next to the same monster and NPC.
TEST_CASE("a travel whose save failed leaves everyone in place", "[world][save][dimension]") {
    clear_all_state();
    auto& u = get_avatar();
    const auto old_id = u.get_save_id();
    // A prior save may have handed morale to the server. Keep it under the real save id.
    const auto held = morale_store::suspend();
    const auto cleanup = on_out_of_scope([&]() {
        u.set_save_id(old_id);
        if (held) { morale_store::open(); }
        u.clear_map_memory();
        clear_all_state();
    });
    auto& here = get_map();
    const auto seat = u.bub_pos();
    REQUIRE(here.add_vehicle(vproto_id("bicycle_test"), seat, 0_degrees, 0, 0));
    here.board_vehicle(seat, &u);
    u.controlling_vehicle = true;
    REQUIRE(u.in_vehicle);
    const auto start = u.abs_pos();
    spawn_test_monster("mon_zombie", seat + tripoint(5, 0, 0)).set_hp(17);
    const auto npc_id = spawn_npc(seat + tripoint(0, 5, 0), "test_talker").getID();

    auto device = item::spawn("test_portal_one_charge");
    const auto& travel = lua_use_test::only_use("test_portal_one_charge");
    // Nothing but the save may stop this journey.
    const auto targets = cata::use_option_texts(
        {.type = *device->type, .action = travel.type, .option = "destination"});
    REQUIRE(targets.size() == 1);
    REQUIRE(world_type_id(targets.front()).is_valid());
    REQUIRE(g->get_active_world()->info->world_save_format != save_format::V1);
    REQUIRE(g->get_current_dimension_id() == dimension_id());
    // An empty map memory writes no player file, so the long save id would go unused.
    u.memorize_symbol(start, 7);
    REQUIRE(u.get_memorized_symbol(start) == 7);
    u.set_save_id(std::string(250, 'x'));
    CHECK(travel.use(u, *device, false, seat) == 0);

    CHECK(g->get_current_dimension_id() == dimension_id());
    CHECK(u.abs_pos() == start);
    CHECK(u.in_vehicle);
    CHECK(u.controlling_vehicle);
    auto* const zombie = g->critter_at<monster>(seat + tripoint(5, 0, 0));
    REQUIRE(zombie != nullptr);
    CHECK(zombie->get_hp() == 17);
    auto* const talker = g->critter_at<npc>(seat + tripoint(0, 5, 0));
    REQUIRE(talker != nullptr);
    CHECK(talker->getID() == npc_id);
}

/// BN reports a damaged file of a V1 world and makes the part again.
TEST_CASE("a damaged file of a V1 world is reported and not loaded", "[world]") {
    auto place = temporary_world("damaged_", save_format::V1);
    auto w = world(&place.info);
    w.allow_saves();
    write_dimension_save_records(w, "");
    auto found = true;
    const auto damaged = [](std::istream&) { throw std::runtime_error("bad save data"); };
    const auto text = capture_debugmsg_during([&]() {
        found = w.read_overmap("", dimension_save_om, damaged);
    });
    CHECK_FALSE(found);
    CHECK(text.contains("bad save data"));
}

/// Cuts off files that the game reads at a load, loads them, and writes them again as a save does.
/// The player must hear of it, and the save must keep what was there.
TEST_CASE("a file that cannot be read is reported and kept", "[world][save]") {
    auto* const w = g->get_active_world();
    REQUIRE(w != nullptr);
    struct damaged_file {
        std::string path;
        std::function<auto()->void> load;
        std::string text = "{ ";
    };
    const auto records_file = std::string("records_test.json");
    // The next session of the records would report the damage again.
    const auto forget_records = on_out_of_scope([]() { records::clear(); });
    const auto load_records = [&records_file, w](const std::string& piece) {
        return [&records_file, w, piece]() {
            auto text = std::ostringstream{};
            w->read_from_file(records_file, [&](std::istream& in) { text << in.rdbuf(); });
            const auto part = [&](const std::string& name) {
                return piece == name ? text.str() : std::string{};
            };
            records::clear();
            records::load_files(
                {.log = part("log"), .lines = part("lines"), .diary = part("diary")},
                {{piece, records_file}});
            records::flush();
        };
    };
    const auto files = std::vector<damaged_file>{
        {"master.gsav",
         [w]() {
             w->read_from_file("master.gsav", [](std::istream& in) { g->unserialize_master(in); });
         }},
        {"master.gsav",
         [w]() {
             w->read_from_file("master.gsav", [](std::istream& in) { g->unserialize_master(in); });
         },
         R"({ "factions": [ { "id": "your_)"},
        {"dimension_data.gsav",
         [w]() {
             w->read_from_file("dimension_data.gsav", [](std::istream& in) {
                 g->unserialize_dimension_data(in);
             });
         }},
        {records_file, load_records("diary")},
        {records_file, load_records("diary"), R"({"owner":"Ann","pages":[{"text":"o)"},
        {records_file, load_records("lines"), "{\"turn"},
        {records_file, load_records("log"), "| 1 | field | caf\xe9\n"},
        {base64_encode(g->u.get_save_id()) + ".sfm.json",
         []() { get_safemode().load_character(); }},
    };
    for (const auto& [path, load, text] : files) {
        CAPTURE(path, text);
        const auto cleanup = on_out_of_scope([&]() {
            remove_file(w->info->folder_path() + "/" + path);
            remove_file(w->info->folder_path() + "/" + path + ".unreadable");
        });
        REQUIRE(w->write_to_file(path, [&](std::ostream& out) { out << text; }));
        CHECK_FALSE(capture_debugmsg_during(load).empty());
        REQUIRE(w->write_to_file(path, write_empty_json));
        REQUIRE(w->file_exist(path + ".unreadable"));
        CHECK(read_all(path + ".unreadable") == text);
    }
}

/// Damages the stored bytes of a square. Every request for it must say so, as new land would take
/// its place otherwise without a word, and the save with new land must keep the old bytes.
TEST_CASE("a damaged square is reported and kept", "[world][sqlite][save]") {
    auto place = temporary_world("damaged_square_", save_format::V2_COMPRESSED_SQLITE3);
    auto w = world(&place.info);
    w.allow_saves();
    REQUIRE(w.write_map_omt("", dimension_save_omt, write_empty_json));
    auto* map = static_cast<sqlite3*>(nullptr);
    const auto close_map = on_out_of_scope([&]() { sqlite3_close(map); });
    REQUIRE(sqlite3_open((place.info.folder_path() + "/map.sqlite3").c_str(), &map) == SQLITE_OK);
    const auto run = [&](const char* sql) {
        CAPTURE(sql);
        REQUIRE(sqlite3_exec(map, sql, nullptr, nullptr, nullptr) == SQLITE_OK);
        return sqlite3_changes(map);
    };
    REQUIRE(run("UPDATE files SET data = x'789c0bad'") == 1);
    for (auto attempt = 0; attempt < 2; ++attempt) {
        auto found = true;
        const auto text = capture_debugmsg_during([&]() {
            found = w.borrow_map_omt("", dimension_save_omt, read_empty_json);
        });
        CHECK_FALSE(found);
        CHECK(text.contains(".map in map.sqlite3: "));
    }
    w.start_save_tx();
    REQUIRE(w.write_map_omt("", dimension_save_omt, write_empty_json));
    w.commit_save_tx();
    CHECK(w.read_map_omt("", dimension_save_omt, read_empty_json));
    CHECK(run("DELETE FROM files WHERE path LIKE '%.unreadable' AND data = x'789c0bad'") == 1);
}

TEST_CASE("delete_dimension_data removes sqlite dimension save data", "[world][sqlite]") {
    auto* const w = g->get_active_world();
    REQUIRE(w != nullptr);
    REQUIRE(w->info->world_save_format == save_format::V2_COMPRESSED_SQLITE3);
    const auto dim_id = "sqlite_delete_dimension_" + get_pid_string();
    const auto sibling_dim_id = dim_id + "_extra";
    const auto original_save_id = g->u.get_save_id();
    const auto other_save_id = "sqlite_dimension_other_player_" + get_pid_string();
    const auto original_world_saves = w->info->world_saves;
    const auto other_db_path =
        w->info->folder_path() + "/" + base64_encode(other_save_id) + ".sqlite3";
    const auto restore_player = on_out_of_scope([&]() {
        w->release_player_db();
        g->u.set_save_id(original_save_id);
        w->info->world_saves = original_world_saves;
        if (file_exist(other_db_path)) { remove_file(other_db_path); }
    });
    w->info->add_save(save_t::from_save_id(original_save_id));
    w->info->add_save(save_t::from_save_id(other_save_id));

    write_dimension_save_records(*w, dim_id);
    write_dimension_save_records(*w, sibling_dim_id);
    check_dimension_save_records(*w, dim_id, true);
    check_dimension_save_records(*w, sibling_dim_id, true);

    w->release_player_db();
    g->u.set_save_id(other_save_id);
    write_player_dimension_records(*w, dim_id);
    write_player_dimension_records(*w, sibling_dim_id);
    check_player_dimension_records(*w, dim_id, true);
    check_player_dimension_records(*w, sibling_dim_id, true);

    w->release_player_db();
    g->u.set_save_id(original_save_id);
    CHECK(w->has_dimension_data(dim_id));
    REQUIRE(w->delete_dimension_data(dim_id));
    check_dimension_save_records(*w, dim_id, false);
    check_dimension_save_records(*w, sibling_dim_id, true);

    w->release_player_db();
    g->u.set_save_id(other_save_id);
    check_player_dimension_records(*w, dim_id, false);
    check_player_dimension_records(*w, sibling_dim_id, true);

    w->release_player_db();
    g->u.set_save_id(original_save_id);
    REQUIRE(w->delete_dimension_data(sibling_dim_id));
}
