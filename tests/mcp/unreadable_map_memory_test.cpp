#include "avatar.h"
#include "cata_utility.h"
#include "catch/catch.hpp"
#include "client_screen_support.h"
#include "coordinates.h"
#include "engine_client/engine_client_state.h"
#include "engine_client/engine_client_world.h"
#include "engine_client/game_session.h"
#include "engine_client/map_perception.h"
#include "filesystem.h"
#include "game.h"
#include "map_memory.h"
#include "player_helpers.h"
#include "state_helpers.h"
#include "utils/debug_test_support.h"
#include "world.h"

#include <ostream>

namespace ec = engine_client;
using namespace client_screen_test;

/// The message about it waits for input, and the engine sends the map before that. The map read the
/// half-filled memory, which ended the program.
TEST_CASE("unreadable map memory does not end the game", "[map_memory][save]") {
    clear_all_state();
    auto& you = get_avatar();
    const auto cleanup = on_out_of_scope([] {
        new_avatar();
        clear_all_state();
    });
    you.set_save_id("unreadable_memory_" + get_pid_string());
    const auto here = you.abs_pos();
    const auto far = here + tripoint(1000, 0, 0);
    for (const auto& pos : {here, far}) {
        const auto region = project_to<coords::mmr>(pos);
        REQUIRE(g->get_active_world()->write_player_mm_omt(region, [](std::ostream& out) {
            out << "broken";
        }));
    }
    you.clear_map_memory();
    const auto guard = screen_guard{};
    const auto was_running = game_session::running();
    game_session::set_running(true);
    const auto stop = on_out_of_scope([&] { game_session::set_running(was_running); });
    const auto prompts = debug_test_support::scoped_state{};
    auto told = 0;
    const auto script = [&](const snapshot_t&, const ec::screen_view&) {
        ++told;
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
}
