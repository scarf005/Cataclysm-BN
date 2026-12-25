#include "avatar.h"
#include "cached_options.h"
#include "cata_utility.h"
#include "catacharset.h"
#include "catch/catch.hpp"
#include "client_screen_support.h"
#include "coordinates.h"
#include "debug.h"
#include "engine_client/engine_client_state.h"
#include "engine_client/engine_client_world.h"
#include "engine_client/game_session.h"
#include "engine_client/map_perception.h"
#include "filesystem.h"
#include "fresh_world.h"
#include "game.h"
#include "map_memory.h"
#include "player_helpers.h"
#include "state_helpers.h"
#include "utils/debug_test_support.h"
#include "utils/string_formatter.h"
#include "world.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <optional>
#include <ostream>
#include <sqlite3.h>
#include <string>
#include <utility>

namespace ec = engine_client;
using namespace client_screen_test;

namespace {

/// The avatar with an own name and an empty memory in a world of its own.
struct forgetful {
    explicit forgetful(const save_format format): place(format) {
        get_avatar().set_save_id("unreadable_memory_" + get_pid_string());
        get_avatar().clear_map_memory();
    }
    forgetful(const forgetful&) = delete;
    auto operator=(const forgetful&) -> forgetful& = delete;
    ~forgetful() {
        new_avatar();
        clear_all_state();
    }
    auto file(const std::string& ending) const -> std::string {
        return place.info.folder_path() + "/" + base64_encode(get_avatar().get_save_id()) + ending;
    }

    format_world place;
};

struct database {
    explicit database(const std::string& path) {
        REQUIRE(sqlite3_open(path.c_str(), &open) == SQLITE_OK);
    }
    database(const database&) = delete;
    auto operator=(const database&) -> database& = delete;
    ~database() { sqlite3_close(open); }
    auto run(const std::string& text) const -> void {
        REQUIRE(sqlite3_exec(open, text.c_str(), nullptr, nullptr, nullptr) == SQLITE_OK);
    }
    /// The stored bytes of a document in hexadecimal digits, or nothing if there is none.
    auto stored(const std::string& path) const -> std::string {
        auto bytes = std::string{};
        const auto keep = [](void* bytes, int, char** columns, char**) {
            *static_cast<std::string*>(bytes) = columns[0];
            return 0;
        };
        const auto text = "SELECT hex(data) FROM files WHERE path = '" + path + "'";
        REQUIRE(sqlite3_exec(open, text.c_str(), keep, &bytes, nullptr) == SQLITE_OK);
        return bytes;
    }
    auto holds(const std::string& path) const -> bool {
        auto rows = 0;
        const auto count = [](void* sum, int, char**, char**) {
            ++*static_cast<int*>(sum);
            return 0;
        };
        const auto text = "SELECT path FROM files WHERE path = '" + path + "'";
        REQUIRE(sqlite3_exec(open, text.c_str(), count, &rows, nullptr) == SQLITE_OK);
        return rows == 1;
    }

    sqlite3* open = nullptr;
};

/// A loose file that nobody may read.
struct closed_file {
    explicit closed_file(std::string path)
        : path(std::move(path)),
          before(std::filesystem::status(this->path).permissions()) {
        std::filesystem::permissions(this->path, std::filesystem::perms::none);
    }
    closed_file(const closed_file&) = delete;
    auto operator=(const closed_file&) -> closed_file& = delete;
    ~closed_file() { std::filesystem::permissions(path, before); }

    std::string path;
    std::filesystem::perms before;
};

auto document_of(const tripoint_abs_ms& pos) -> std::string {
    const auto at = project_to<coords::mmr>(pos);
    return string_format("%d.%d.%d.mmr", at.x(), at.y(), at.z());
}

} // namespace

/// The message about it waits for input, and the engine sends the map before that. The map read the
/// half-filled memory, which ended the program.
TEST_CASE("unreadable map memory does not end the game", "[map_memory][save]") {
    const auto format = GENERATE(save_format::V1, save_format::V2_COMPRESSED_SQLITE3);
    const auto own = forgetful(format);
    auto& you = get_avatar();
    const auto here = you.abs_pos();
    const auto far = here + tripoint(1000, 0, 0);
    for (const auto& pos : {here, far}) {
        const auto region = project_to<coords::mmr>(pos);
        REQUIRE(g->get_active_world()->write_player_mm_omt(region, [](std::ostream& out) {
            out << "broken";
        }));
    }
    you.clear_map_memory();
    auto guard = std::optional<screen_guard>(std::in_place);
    const auto was_running = game_session::running();
    game_session::set_running(true);
    const auto stop = on_out_of_scope([&] { game_session::set_running(was_running); });
    auto prompts = std::optional<debug_test_support::scoped_state>(std::in_place);
    auto told = 0;
    const auto script = [&](const snapshot_t&, const ec::screen_view&) {
        REQUIRE(++told < 5);
        // As the engine does before it waits for a client.
        CHECK(ec::world::capture_world().avatar);
        CHECK(you.get_memorized_tile(here).tile.empty());
        CHECK(you.get_memorized_tile(far + tripoint(12, 0, 0)).tile.empty());
        return input_event(' ', input_event_t::keyboard);
    };

    SECTION("read for the part of the map around the avatar") {
        open_stack([] { map_perception::acquire(); }, script);
    }
    SECTION("read for one square") {
        open_stack([&] { CHECK(you.get_memorized_tile(far).tile.empty()); }, script);
    }
    CHECK(told >= 1);
    CHECK(told <= 2);
    you.memorize_tile(here, "t_dirt", 0, 0);
    CHECK(you.get_memorized_tile(here).tile == "t_dirt");

    // The next save replaces the damaged document and keeps a copy of it.
    prompts.reset();
    guard.reset();
    REQUIRE(g->save(false));
    const auto copy = document_of(here) + ".unreadable";
    CHECK((
        format == save_format::V1
            ? file_exist(own.file(".mm1/" + copy))
            : database(own.file(".sqlite3")).holds(copy)));
}

/// Nothing is wrong with the save when a read fails, for example because another program has the
/// file locked. The memory that was new since then replaced all of the old one.
TEST_CASE("a failed read of map memory loses nothing", "[map_memory][save]") {
    const auto own = forgetful(save_format::V2_COMPRESSED_SQLITE3);
    auto& you = get_avatar();
    const auto here = you.abs_pos();
    const auto old = here + tripoint_east;
    you.memorize_tile(old, "f_chair", 0, 0);
    REQUIRE(g->save(false));
    you.clear_map_memory();
    const auto reading = restore_on_out_of_scope(test_mode);
    test_mode = false;
    {
        const auto other = database(own.file(".sqlite3"));
        other.run("PRAGMA locking_mode = EXCLUSIVE; BEGIN EXCLUSIVE");
        const auto told = capture_debugmsg_during([&] {
            CHECK(you.get_memorized_tile(old).tile.empty());
        });
        CHECK(told.contains("Failed to load 1 memory map regions"));
        other.run("ROLLBACK");
    }
    you.memorize_tile(here, "f_table", 0, 0);
    REQUIRE(g->save(false));
    you.clear_map_memory();
    CHECK(you.get_memorized_tile(old).tile == "f_chair");
    // Once it was read, it is saved again.
    you.memorize_tile(here, "f_table", 0, 0);
    REQUIRE(g->save(false));
    you.clear_map_memory();
    CHECK(you.get_memorized_tile(old).tile == "f_chair");
    CHECK(you.get_memorized_tile(here).tile == "f_table");
}

/// The character stays at home, so nothing drops the region that could not be read. It was never
/// read again, and no save had what was seen there from then on.
TEST_CASE("map memory that can be read again is saved again", "[map_memory][save]") {
    const auto format = GENERATE(save_format::V1, save_format::V2_COMPRESSED_SQLITE3);
    const auto own = forgetful(format);
    auto& you = get_avatar();
    const auto here = you.abs_pos();
    const auto east = here + tripoint_east;
    const auto south = here + tripoint_south;
    const auto far = here + tripoint(1000, 0, 0);
    you.memorize_tile(here, "f_chair", 0, 0);
    you.memorize_tile(east, "f_chair", 0, 0);
    you.memorize_symbol(east, 'h');
    REQUIRE(g->save(false));
    you.clear_map_memory();
    const auto reading = restore_on_out_of_scope(test_mode);
    test_mode = false;
    const auto look = [&] {
        const auto told = capture_debugmsg_during([&] {
            CHECK(you.get_memorized_tile(east).tile.empty());
        });
        CHECK(told.contains("Failed to load 1 memory map regions"));
        CHECK(told.contains("not saved until they can be read"));
    };
    const auto see = [&] {
        you.memorize_tile(here, "f_table", 0, 0);
        you.memorize_tile(south, "f_table", 0, 0);
        you.memorize_tile(far, "f_table", 0, 0);
    };
    if (format == save_format::V1) {
        const auto blocked = closed_file(own.file(".mm1/" + document_of(here)));
        look();
        see();
        // It is left alone for as long as it cannot be read, and the region beside it is saved.
        REQUIRE(g->save(false));
        REQUIRE(g->save(false));
        CHECK(file_exist(own.file(".mm1/" + document_of(far))));
    } else {
        const auto other = database(own.file(".sqlite3"));
        other.run("PRAGMA locking_mode = EXCLUSIVE; BEGIN EXCLUSIVE");
        look();
        other.run("ROLLBACK");
    }
    // The database is free again only after the other program has closed it.
    see();
    const auto check = [&] {
        CHECK(you.get_memorized_tile(here).tile == "f_table");
        CHECK(you.get_memorized_tile(south).tile == "f_table");
        CHECK(you.get_memorized_tile(far).tile == "f_table");
        CHECK(you.get_memorized_tile(east).tile == "f_chair");
        CHECK(you.get_memorized_symbol(east) == 'h');
    };
    REQUIRE(g->save(false));
    check();
    you.memorize_tile(south + tripoint_south, "f_table", 0, 0);
    REQUIRE(g->save(false));
    you.clear_map_memory();
    check();
    CHECK(you.get_memorized_tile(south + tripoint_south).tile == "f_table");
}

/// Another program can still have the database when the player saves.
TEST_CASE("a save during a lock leaves the map memory for the next one", "[map_memory][save]") {
    const auto own = forgetful(save_format::V2_COMPRESSED_SQLITE3);
    auto& you = get_avatar();
    const auto here = you.abs_pos();
    const auto east = here + tripoint_east;
    you.memorize_tile(east, "f_chair", 0, 0);
    REQUIRE(g->save(false));
    you.clear_map_memory();
    const auto stored = [&] { return database(own.file(".sqlite3")).stored(document_of(here)); };
    const auto before = stored();
    REQUIRE_FALSE(before.empty());
    const auto reading = restore_on_out_of_scope(test_mode);
    test_mode = false;
    {
        const auto other = database(own.file(".sqlite3"));
        other.run("PRAGMA locking_mode = EXCLUSIVE; BEGIN EXCLUSIVE");
        const auto told = capture_debugmsg_during([&] {
            CHECK(you.get_memorized_tile(east).tile.empty());
        });
        CHECK(told.contains("Failed to load 1 memory map regions"));
        you.memorize_tile(here, "f_table", 0, 0);
        const auto start = std::chrono::steady_clock::now();
        CHECK(g->save(false));
        const auto seconds =
            std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        WARN("The save took " << seconds << " s while the database was locked.");
        CHECK(seconds < 15);
        other.run("ROLLBACK");
    }
    CHECK(stored() == before);
    REQUIRE(g->save(false));
    CHECK(stored() != before);
    you.clear_map_memory();
    CHECK(you.get_memorized_tile(east).tile == "f_chair");
    CHECK(you.get_memorized_tile(here).tile == "f_table");
}

/// The save reads the region again and finds the damage, but nobody looks at the region after it.
TEST_CASE("a save tells of the damaged map memory that it finds", "[map_memory][save]") {
    const auto own = forgetful(save_format::V1);
    auto& you = get_avatar();
    const auto here = you.abs_pos();
    const auto file = own.file(".mm1/" + document_of(here));
    you.memorize_tile(here, "f_chair", 0, 0);
    REQUIRE(g->save(false));
    you.clear_map_memory();
    const auto reading = restore_on_out_of_scope(test_mode);
    test_mode = false;
    {
        const auto blocked = closed_file(file);
        const auto told = capture_debugmsg_during([&] { (void)you.get_memorized_tile(here); });
        CHECK(told.contains("Failed to load 1 memory map regions"));
    }
    std::ofstream(file) << "broken";
    you.memorize_tile(here, "f_table", 0, 0);
    const auto told = capture_debugmsg_during([] { REQUIRE(g->save(false)); });
    CHECK(told.contains("Failed to load 1 memory map regions"));
    CHECK_FALSE(told.contains("not saved until they can be read"));
    CHECK(file_exist(file + ".unreadable"));
    CHECK(capture_debugmsg_during([] { REQUIRE(g->save(false)); }).empty());
    you.clear_map_memory();
    CHECK(you.get_memorized_tile(here).tile == "f_table");
}

/// A vehicle that drove away since the failed read came back from the save.
TEST_CASE("late map memory does not bring back what is gone", "[map_memory][save]") {
    const auto own = forgetful(save_format::V1);
    auto& you = get_avatar();
    const auto here = you.abs_pos();
    const auto east = here + tripoint_east;
    const auto south = here + tripoint_south;
    for (const auto& pos : {here, east, south}) {
        you.memorize_terrain_tile(pos, "t_floor", 0, 0);
        you.memorize_tile(pos, "f_chair", 0, 0);
        you.memorize_symbol(pos, 'h');
    }
    REQUIRE(g->save(false));
    you.clear_map_memory();
    const auto reading = restore_on_out_of_scope(test_mode);
    test_mode = false;
    {
        const auto blocked = closed_file(own.file(".mm1/" + document_of(here)));
        const auto told = capture_debugmsg_during([&] { you.clear_memorized_overlay(east); });
        CHECK(told.contains("Failed to load 1 memory map regions"));
        you.memorize_tile(south, "f_table", 0, 0);
    }
    REQUIRE(g->save(false));
    you.clear_map_memory();
    CHECK(you.get_memorized_tile(here).tile == "f_chair");
    CHECK(you.get_memorized_symbol(here) == 'h');
    CHECK(you.get_memorized_tile(east).tile.empty());
    CHECK(you.get_memorized_symbol(east) == 0);
    CHECK(you.get_memorized_tile(south).tile == "f_table");
    CHECK(you.get_memorized_symbol(south) == 0);
    for (const auto& pos : {here, east, south}) {
        CHECK(you.get_terrain_tile(pos).tile == "t_floor");
    }
}
