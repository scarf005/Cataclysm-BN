#include "avatar.h"
#include "cata_utility.h"
#include "catacharset.h"
#include "catalua/catalua_impl.h"
#include "catalua_sol.h"
#include "catch/catch.hpp"
#include "coordinates.h"
#include "debug.h"
#include "filesystem.h"
#include "game.h"
#include "init.h"
#include "item.h"
#include "iuse_actor.h"
#include "map/map.h"
#include "map/mapbuffer.h"
#include "map/mapbuffer_registry.h"
#include "map/submap.h"
#include "map_helpers.h"
#include "map_memory.h"
#include "monster.h"
#include "npc.h"
#include "player_helpers.h"
#include "sqlite3.h"
#include "state_helpers.h"
#include "thread_pool.h"
#include "world.h"

#include <algorithm>
#include <atomic>
#include <filesystem>
#include <istream>
#include <iterator>
#include <memory>
#include <ostream>
#include <random>
#include <ranges>
#include <stdexcept>
#include <string>

namespace {

auto concurrent_test_omt(const int index) -> tripoint_abs_omt {
    return {10000 + index, 20000 + index, 0};
}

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

/// Write 16 KiB of random letters so that each record uses several database pages after
/// compression.
auto write_noise(std::ostream& out) -> void {
    static auto engine = std::mt19937{42};
    std::ranges::generate_n(std::ostream_iterator<char>(out), 16384, [] {
        return static_cast<char>('a' + engine() % 26);
    });
}

/// Run the statements in `sql` on the database at `path` and return the first column of the
/// last row they return, or -1.
auto sqlite_exec(const std::string& path, const std::string& sql) -> int {
    auto* db = static_cast<sqlite3*>(nullptr);
    REQUIRE(sqlite3_open(path.c_str(), &db) == SQLITE_OK);
    auto value = -1;
    for (auto* tail = sql.c_str(); *tail != '\0';) {
        auto* stmt = static_cast<sqlite3_stmt*>(nullptr);
        REQUIRE(sqlite3_prepare_v2(db, tail, -1, &stmt, &tail) == SQLITE_OK);
        while (sqlite3_step(stmt) == SQLITE_ROW) { value = sqlite3_column_int(stmt, 0); }
        sqlite3_finalize(stmt);
    }
    sqlite3_close(db);
    return value;
}

} // namespace

TEST_CASE("sqlite map database accepts concurrent map writes", "[world][sqlite]") {
    auto* const w = g->get_active_world();
    REQUIRE(w != nullptr);
    REQUIRE(w->info->world_save_format == save_format::V2_COMPRESSED_SQLITE3);

    static constexpr auto write_count = 64;
    const auto dim_id = "sqlite_concurrent_" + get_pid_string();

    parallel_for(0, write_count, [&](const auto i) {
        const auto omt_addr = concurrent_test_omt(i);
        if (!w->write_map_omt(dim_id, omt_addr, [](std::ostream& out) { out << "[]"; })) {
            throw std::runtime_error("failed to write sqlite map omt");
        }
    });

    const auto all_written =
        std::ranges::all_of(std::views::iota(0, write_count), [&](const auto i) {
            const auto omt_addr = concurrent_test_omt(i);
            return w->read_map_omt(dim_id, omt_addr, [](JsonIn& jsin) {
                jsin.start_array();
                jsin.end_array();
            });
        });
    CHECK(all_written);
}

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
    for (const auto offset : {point_zero, point_east, point_south, point_south_east}) {
        const auto pos = base + offset;
        auto sm = std::make_unique<submap>(pos, dim);
        sm->set_all_ter(ter_id("t_floor"));
        sm->set_ter(point_sm_ms::zero(), ter_id("t_rock"));
        REQUIRE(buffer.add_submap(pos, sm));
    }
    if (evicted) { buffer.unload_omt(dimension_save_omt); }
    REQUIRE_FALSE(w->has_dimension_data(dim.str()));
    w->start_save_tx();
    buffer.save(false, false, false);
    w->rollback_save_tx();
    CHECK_FALSE(w->is_save_tx_active());
    CHECK_FALSE(w->has_dimension_data(dim.str()));

    w->start_save_tx();
    buffer.save(false, false, false);
    w->commit_save_tx();
    REQUIRE(w->has_dimension_data(dim.str()));
    buffer.clear();
    buffer.preload_omt(dimension_save_omt);
    buffer.drain_pending_submap_destroy();
    const auto* restored = buffer.lookup_submap_in_memory(base);
    REQUIRE(restored != nullptr);
    CHECK(restored->get_ter(point_sm_ms::zero()) == ter_id("t_rock"));
    CHECK(restored->get_ter(point_sm_ms(1, 1)) == ter_id("t_floor"));
}

TEST_CASE(
    "sqlite player connections opened during saves participate in rollback", "[world][sqlite]") {
    auto* const w = g->get_active_world();
    REQUIRE(w != nullptr);
    REQUIRE(w->info->world_save_format == save_format::V2_COMPRESSED_SQLITE3);
    const auto dim = "sqlite_player_rollback_" + get_pid_string();
    const auto cleanup = on_out_of_scope([&]() {
        w->rollback_save_tx();
        CHECK(w->delete_dimension_data(dim));
    });
    w->release_player_db();
    w->start_save_tx();
    REQUIRE(w->write_player_mm_omt(dim, dimension_save_mmr, write_empty_json));
    w->rollback_save_tx();
    CHECK_FALSE(w->is_save_tx_active());
    CHECK_FALSE(w->read_player_mm_omt(dim, dimension_save_mmr, read_empty_json));
    w->start_save_tx();
    REQUIRE(w->write_player_mm_omt(dim, dimension_save_mmr, write_empty_json));
    w->commit_save_tx();
    CHECK(w->read_player_mm_omt(dim, dimension_save_mmr, read_empty_json));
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

    for (const auto offset : {point_zero, point_east, point_south, point_south_east}) {
        auto sm = std::make_unique<submap>(base + offset, dim);
        sm->set_all_ter(ter_id("t_floor"));
        sm->set_ter(point_sm_ms::zero(), ter_id("t_rock"));
        REQUIRE(buffer.add_submap(base + offset, sm));
    }
    if (evicted) { buffer.unload_omt(dimension_save_omt); }
    w->start_save_tx();
    buffer.save(false, false, false);
    CHECK(buffer.lookup_submap(base) != nullptr);
    w->commit_save_tx();
    buffer.unload_omt(dimension_save_omt, false);
    REQUIRE(buffer.lookup_submap_in_memory(base) == nullptr);

    const auto* restored = buffer.lookup_submap(base);
    REQUIRE(restored != nullptr);
    CHECK(restored->get_ter(point_sm_ms::zero()) == ter_id("t_rock"));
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
    convert_world(place.info.folder_path(), backup.info.folder_path());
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
        g->u.set_save_id(old_id);
        w->info->world_saves = old_saves;
    });
    g->u.set_save_id("never_saved_" + get_pid_string());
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
    const auto cleanup = on_out_of_scope([&]() {
        u.set_save_id(old_id);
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

    auto device = item::spawn("rock");
    device->set_var("portal_linked", true);
    device->set_var("linked_dim_id", "default");
    device->set_var("linked_pos_x", start.x() + 500);
    device->set_var("linked_pos_y", start.y());
    auto portal = iuse_portal_link();
    portal.can_return = true;
    portal.charges_per_use = 1;
    u.set_save_id(std::string(250, 'x'));
    CHECK(portal.use(u, *device, false, seat) == 0);

    CHECK_FALSE(device->has_var("origin_stored"));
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

TEST_CASE("delete_dimension_data rejects unsafe dimension ids", "[world]") {
    auto* const w = g->get_active_world();
    REQUIRE(w != nullptr);

    CHECK_FALSE(w->delete_dimension_data(""));
    CHECK_FALSE(w->delete_dimension_data("."));
    CHECK_FALSE(w->delete_dimension_data(".."));
    CHECK_FALSE(w->delete_dimension_data("lua/test"));
    CHECK_FALSE(w->delete_dimension_data("lua\\test"));
    CHECK_FALSE(w->delete_dimension_data(std::string("lua") + '\0' + "test"));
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

/// Checks that delete_dimension_data leaves no free pages in the sqlite files.
/// SQLite keeps the pages of deleted rows in the file until a vacuum runs.
/// The test writes 64 records of 16 KiB to the map database and to a player database. Then it
/// deletes the dimension and expects freelist_count 0 in both files and an empty map WAL file.
TEST_CASE("delete_dimension_data returns freed sqlite pages", "[world][sqlite]") {
    auto* const w = g->get_active_world();
    REQUIRE(w != nullptr);
    REQUIRE(w->info->world_save_format == save_format::V2_COMPRESSED_SQLITE3);
    const auto dim_id = "sqlite_reclaim_dimension_" + get_pid_string();
    const auto original_save_id = g->u.get_save_id();
    const auto other_save_id = "sqlite_reclaim_other_player_" + get_pid_string();
    const auto original_world_saves = w->info->world_saves;
    const auto map_db_path = w->info->folder_path() + "/map.sqlite3";
    const auto other_db_path =
        w->info->folder_path() + "/" + base64_encode(other_save_id) + ".sqlite3";
    const auto restore_player = on_out_of_scope([&]() {
        w->rollback_save_tx();
        w->release_player_db();
        g->u.set_save_id(original_save_id);
        w->info->world_saves = original_world_saves;
        if (file_exist(other_db_path)) { remove_file(other_db_path); }
    });
    w->info->add_save(save_t::from_save_id(other_save_id));

    for (auto i = 0; i < 64; ++i) {
        REQUIRE(w->write_map_omt(dim_id, concurrent_test_omt(i), write_noise));
    }
    w->release_player_db();
    g->u.set_save_id(other_save_id);
    for (auto i = 0; i < 64; ++i) {
        REQUIRE(w->write_overmap_player_visibility(dim_id, point_abs_om(i, 0), write_noise));
    }

    REQUIRE(w->delete_dimension_data(dim_id));
    CHECK_FALSE(w->read_map_omt(dim_id, concurrent_test_omt(0), read_empty_json));
    CHECK_FALSE(w->read_overmap_player_visibility(dim_id, point_abs_om(0, 0), read_text));
    w->release_player_db();
    g->u.set_save_id(original_save_id);
    CHECK(std::filesystem::file_size(map_db_path + "-wal") == 0);
    CHECK(sqlite_exec(map_db_path, "PRAGMA freelist_count") == 0);
    CHECK(sqlite_exec(other_db_path, "PRAGMA freelist_count") == 0);
}

TEST_CASE("delete_dimension_data removes legacy dimension save data", "[world]") {
    auto place = temporary_world("legacy_delete_dimension_", save_format::V1);
    auto legacy_world = world(&place.info);
    legacy_world.allow_saves();
    auto* const w = &legacy_world;
    const auto dim_id = "legacy_delete_dimension_" + get_pid_string();
    const auto sibling_dim_id = dim_id + "_extra";

    write_dimension_save_records(*w, dim_id);
    write_dimension_save_records(*w, sibling_dim_id);
    check_dimension_save_records(*w, dim_id, true);
    check_dimension_save_records(*w, sibling_dim_id, true);

    CHECK(w->has_dimension_data(dim_id));
    REQUIRE(w->delete_dimension_data(dim_id));
    check_dimension_save_records(*w, dim_id, false);
    check_dimension_save_records(*w, sibling_dim_id, true);
    REQUIRE(w->delete_dimension_data(sibling_dim_id));
}

TEST_CASE("sqlite map database accepts concurrent map reads", "[world][sqlite]") {
    auto* const w = g->get_active_world();
    REQUIRE(w != nullptr);
    REQUIRE(w->info->world_save_format == save_format::V2_COMPRESSED_SQLITE3);

    static constexpr auto read_count = 64;
    const auto dim_id = "sqlite_concurrent_reads_" + get_pid_string();

    std::ranges::for_each(std::views::iota(0, read_count), [&](const auto i) {
        const auto omt_addr = concurrent_test_omt(i + read_count);
        REQUIRE(w->write_map_omt(dim_id, omt_addr, [](std::ostream& out) { out << "[]"; }));
    });

    auto all_read = std::atomic_bool{true};
    const auto read_empty_array = [](JsonIn& jsin) {
        jsin.start_array();
        jsin.end_array();
    };
    parallel_for(0, read_count, [&](const auto i) {
        const auto omt_addr = concurrent_test_omt(i + read_count);
        if (!w->read_map_omt(dim_id, omt_addr, read_empty_array)) {
            all_read.store(false, std::memory_order_relaxed);
        }
    });

    CHECK(all_read.load(std::memory_order_relaxed));
}

TEST_CASE("sqlite_read_that_throws_does_not_hide_later_writes", "[world][sqlite]") {
    auto* const w = g->get_active_world();
    REQUIRE(w->info->world_save_format == save_format::V2_COMPRESSED_SQLITE3);
    const auto dim_id = "sqlite_failed_read_" + get_pid_string();
    const auto write = [&](const std::string& text) {
        return w->write_overmap(dim_id, dimension_save_om, [&](std::ostream& out) { out << text; });
    };

    REQUIRE(write("old"));
    CHECK_THROWS(w->read_overmap(dim_id, dimension_save_om, [](std::istream&) {
        throw std::runtime_error("bad save data");
    }));
    REQUIRE(write("new"));

    auto value = std::string{};
    REQUIRE(w->read_overmap(dim_id, dimension_save_om, [&](std::istream& in) { in >> value; }));
    CHECK(value == "new");
}
