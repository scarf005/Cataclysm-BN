#include "avatar.h"
#include "calendar.h"
#include "cata_utility.h"
#include "catch/catch.hpp"
#include "client_screen_support.h"
#include "cursesdef.h"
#include "engine_client/engine_client_state.h"
#include "engine_client/engine_client_world.h"
#include "engine_client/game_session.h"
#include "game.h"
#include "game/map_constants.h"
#include "game_client/client_memory.h"
#include "game_constants.h"
#include "input.h"
#include "map/map.h"
#include "map_helpers.h"
#include "options_helpers.h"
#include "player_activity.h"
#include "state_helpers.h"
#include "world.h"
#include "worldfactory.h"

#include <optional>
#include <string>
#include <utility>

namespace {

/// The avatar on open ground in a saved game whose player answers every read of the map with the
/// "pause" key, which takes the rest of the turn.
class pausing_game {
public:
    pausing_game() {
        clear_all_state();
        g->clear_failed_load_save_block();
        build_test_map(ter_id("t_floor"));
        get_avatar().setpos(map_local_to_abs(get_map(), tripoint_bub_ms(60, 60, 0)));
        get_avatar().set_moves(100);
        screen_.emplace();
        g->w_terrain = catacurses::newwin(21, 21, point_zero);
        g->new_game = false;
        game_client::memory::set_input_provider([](const int /*timeout*/) {
            // A key pressed during an activity asks whether to stop it.
            const auto& activity = get_avatar().activity;
            return activity && *activity
                     ? input_event(-1, input_event_t::timeout)
                     : input_event('.', input_event_t::keyboard);
        });
    }
    pausing_game(const pausing_game&) = delete;
    auto operator=(const pausing_game&) -> pausing_game& = delete;
    ~pausing_game() {
        game_client::memory::set_input_provider({});
        g->w_terrain = terrain_;
        // Clearing the state asks questions while a screen is up.
        screen_.reset();
        clear_all_state();
    }

private:
    std::optional<client_screen_test::screen_guard> screen_;
    override_option no_autosave_{"AUTOSAVE", "false"};
    override_option bubble_{"REALITY_BUBBLE_SIZE", std::to_string(g_reality_bubble_size)};
    override_option no_mobile_bubble_{"ACTIVITY_MOBILE_BUBBLE_SIZE", "0"};
    override_option no_idle_bubble_{"ACTIVITY_IDLE_BUBBLE_SIZE", "0"};
    catacurses::window terrain_ = g->w_terrain;
};

/// Quicksaves while the game has no world to write to, which fails.
auto quicksave_without_a_world() -> void {
    auto world = std::exchange(world_generator->active_world, nullptr);
    g->quicksave();
    world_generator->active_world = std::move(world);
}

} // namespace

/// A quicksave does nothing when nothing happened since the last save. One that failed saved
/// nothing, so it must not count as the last save: else the next quicksave would do nothing too,
/// and the player would lose what they believe is saved. The test plays a turn, makes a save fail
/// and asks what the game still counts as unsaved.
TEST_CASE("a quicksave that failed leaves the next one something to save", "[client][mcp][save]") {
    const auto game = pausing_game{};
    REQUIRE(g->save(false));
    REQUIRE_FALSE(g->do_turn());
    const auto unsaved = g->get_moves_since_last_save();
    REQUIRE(unsaved > 0);

    quicksave_without_a_world();
    CHECK(g->get_moves_since_last_save() == unsaved);

    g->quicksave();
    CHECK(g->get_moves_since_last_save() == 0);
}

/// A client asks before it closes only when something would be lost, and the engine tells it. The
/// test follows one game through what does and does not leave something to save: a save, a turn the
/// player takes, a save that fails, one that does not, and a wait that goes on after a save.
TEST_CASE("the avatar says whether there is something to save", "[client][mcp][save]") {
    const auto game = pausing_game{};
    // A capture is empty while no game runs.
    const auto running = game_session::running();
    game_session::set_running(true);
    const auto stop = on_out_of_scope([&] { game_session::set_running(running); });
    const auto unsaved = [] { return engine_client::world::capture_world().avatar->unsaved; };
    REQUIRE(g->save(false));
    CHECK_FALSE(unsaved());

    REQUIRE_FALSE(g->do_turn());
    CHECK(unsaved());
    quicksave_without_a_world();
    CHECK(unsaved());
    g->quicksave();
    CHECK_FALSE(unsaved());

    auto& you = get_avatar();
    you.assign_activity(activity_id("ACT_WAIT"), to_moves<int>(10_minutes));
    // Whatever wanders by must not ask whether to go on.
    you.activity->ignore_distraction(distraction_type::hostile_spotted_far);
    you.activity->ignore_distraction(distraction_type::hostile_spotted_near);
    you.set_moves(100);
    REQUIRE_FALSE(g->do_turn());
    CHECK(unsaved());
    g->quicksave();
    CHECK_FALSE(unsaved());
    // The wait goes on, though the player has chosen nothing since.
    you.set_moves(100);
    REQUIRE_FALSE(g->do_turn());
    CHECK(unsaved());
}
