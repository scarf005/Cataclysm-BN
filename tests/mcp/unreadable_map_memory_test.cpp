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
