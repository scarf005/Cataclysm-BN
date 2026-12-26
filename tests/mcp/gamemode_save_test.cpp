#include "action.h"
#include "avatar.h"
#include "catch/catch.hpp"
#include "client_screen_support.h"
#include "coordinates.h"
#include "enums.h"
#include "fork_cases.h"
#include "fresh_world.h"
#include "game.h"
#include "game/gamemode.h"
#include "game/map_constants.h"
#include "map/map.h"
#include "options_helpers.h"
#include "overmap/overmapbuffer.h"
#include "overmap/overmapbuffer_registry.h"
#include "utils/path_info.h"
#include "world.h"
#include "worldfactory.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>

/// Games of the defense mode and of the tutorial, from the start of the mode to a save. Both modes
/// show the whole surface of the first overmap before the first save.
///
/// The main menu has no entry for these modes now, and main_menu::new_character_tab refuses their
/// numbers. So `start_mode` makes the mode and then takes the steps of that function in its order.
/// All after that is the game's own: the character, the setup, the map, the caravan, the save, the
/// load and the end of the game.

namespace {

using namespace client_screen_test;
namespace fs = std::filesystem;

/// The surface of one overmap.
constexpr auto surface_squares = 32400;
static_assert(surface_squares == OMAPX * OMAPY);

/// The mode of the game is private. The explicit instantiation reaches it without a change of the
/// game's headers.
struct mode_member {
    using type = std::unique_ptr<special_game> game::*;
    friend auto native_member(mode_member) -> type;
};
template <typename Tag, typename Tag::type Member> struct native_test_member {
    friend auto native_member(Tag /*tag*/) -> typename Tag::type { return Member; }
};
template struct native_test_member<mode_member, &game::gamemode>;

auto current_mode() -> std::unique_ptr<special_game>& {
    return g.get()->*native_member(mode_member{});
}

/// Ends the game as the main loop does after "Save and quit", and closes the world as the menu
/// does.
auto leave_to_menu() -> void {
    g->uquit = QUIT_SAVED;
    REQUIRE(g->do_turn());
    current_mode().reset();
    world_generator->set_active_world(nullptr);
}

/// Opens a world as the menu does before it starts or loads a game.
auto open_from_menu(WORLDINFO& world, const std::string& save_id = {}) -> void {
    world_generator->set_active_world(&world);
    REQUIRE(g->get_active_world()->ready_to_load(save_id));
    g->setup();
    // Only tests turn this off. Without it a save writes no square.
    disable_mapgen = false;
}

/// Answers the screens of a start: a character with all defaults, "Allow save" as the only change
/// of the defense setup, and nothing from the caravan. It runs the actions that each screen has
/// registered, by their ids. Any other screen, such as a refusal of the server, fails the test.
struct start_script {
    std::size_t setup_step = 0;
    int caravans = 0;

    auto operator()(const snapshot_t& snapshot, const screen_view& screen) -> input_event {
        // "Allow save" is the last option, which is the one before the first.
        constexpr auto setup = std::array{"UP", "CONFIRM", "START"};
        if (snapshot.context == "YESNO") { return choose(snapshot, "option:0"); }
        // On the last tab this finishes the character.
        if (screen.kind == "new_character") { return run_action("NEXT_TAB"); }
        if (snapshot.context == "DEFENSE_SETUP") {
            REQUIRE(setup_step < setup.size());
            return run_action(setup[setup_step++]);
        }
        if (snapshot.context == "CARAVAN") {
            ++caravans;
            return run_action("QUIT");
        }
        FAIL("a screen that the start should not show: " << top_json().dump());
        return {};
    }
};

/// Starts a game of the mode in the new world and returns the id of its save.
auto start_mode(const special_game_type type, WORLDINFO& world) -> std::string {
    current_mode() = get_special_game(type);
    open_from_menu(world);
    // The program starts with a map that has loaded nothing. That of the tests has.
    g->release_active_load_regions();
    g->m = map(g_mapsize);
    g->get_active_world()->allow_saves();

    auto script = start_script{};
    auto started = false;
    {
        const auto screen = screen_guard{};
        open_stack([&] { started = current_mode()->init(); }, std::ref(script));
    }
    REQUIRE(started);
    REQUIRE(g->gametype() == type);
    const auto is_defense = type == special_game_type::DEFENSE;
    CHECK(script.setup_step == (is_defense ? 3U : 0U));
    CHECK(script.caravans == (is_defense ? 1 : 0));
    return get_avatar().get_save_id();
}

auto seen_surface_squares() -> int {
    auto& overmaps = get_primary_overmapbuffer();
    auto count = 0;
    for (auto y = 0; y < OMAPY; ++y) {
        for (auto x = 0; x < OMAPX; ++x) {
            count +=
                overmaps.seen(project_combine(point_abs_om(), tripoint_om_omt(x, y, 0))) ? 1 : 0;
        }
    }
    return count;
}

/// The text of a popup or a question on top, for the report of a failure.
auto popup_text(const snapshot_t& snapshot) -> std::string {
    const auto is_popup = snapshot.context == "POPUP_WAIT" || snapshot.context == "YESNO";
    return is_popup ? top_json().dump() + "\n" : std::string{};
}

/// Saves as the "save" action does once the player has agreed. The mode can forbid that action, as
/// the defense mode does without "Allow save".
auto require_save() -> void {
    auto allowed = false;
    auto saved = false;
    auto told = std::string{};
    {
        const auto screen = screen_guard{};
        open_stack(
            [&] {
                auto action = ACTION_SAVE;
                current_mode()->pre_action(action);
                allowed = action == ACTION_SAVE;
                if (allowed) { saved = g->save(true); }
            },
            [&](const snapshot_t& snapshot, const screen_view&) {
                told += popup_text(snapshot);
                return input_event(KEY_ESCAPE, input_event_t::keyboard);
            });
    }
    INFO(told);
    REQUIRE(allowed);
    REQUIRE(saved);
}

auto memorial_count() -> std::ptrdiff_t {
    const auto files = fs::recursive_directory_iterator(PATH_INFO::memorialdir());
    return std::ranges::count_if(files, [](const auto& entry) {
        return entry.path().extension() == ".txt";
    });
}

/// A new world of the format, with no game open. It is never destroyed, because the process of the
/// test ends with it.
auto new_world(const save_format format) -> WORLDINFO& {
    auto& world = (new format_world(format))->info;
    leave_to_menu();
    return world;
}

/// Starts the mode, saves, goes back to the menu and loads the game again.
auto start_save_and_load(const special_game_type type, const save_format format) -> void {
    auto& world = new_world(format);
    const auto id = start_mode(type, world);
    CHECK(seen_surface_squares() == surface_squares);

    require_save();
    leave_to_menu();

    open_from_menu(world, id);
    REQUIRE(g->load(save_t::from_save_id(id)));
    CHECK(seen_surface_squares() == surface_squares);
}

/// Starts the defense mode and lets the character die before the first save. The next turn then
/// ends the game, which saves the world.
auto start_and_die(const save_format format) -> void {
    auto& world = new_world(format);
    start_mode(special_game_type::DEFENSE, world);
    CHECK(seen_surface_squares() == surface_squares);

    const auto keep_world = override_option("WORLD_END", "keep");
    const auto no_question = override_option("PROMPT_ON_CHARACTER_DEATH", "false");
    const auto no_camera = override_option("DEATHCAM", "never");
    fs::create_directories(PATH_INFO::memorialdir());
    const auto memorials = memorial_count();
    get_avatar().set_all_parts_hp_cur(0);
    REQUIRE(get_avatar().is_dead_state());

    auto ended = false;
    auto refused = false;
    auto told = std::string{};
    {
        const auto screen = screen_guard{};
        open_stack([&] { ended = g->do_turn(); },
                   [&](const snapshot_t& snapshot, const screen_view&) {
                       const auto text = popup_text(snapshot);
                       told += text;
                       if (snapshot.context == "YESNO") {
                           refused = refused || text.contains("The world is not saved");
                           return run_action("NO");
                       }
                       return input_event(KEY_ESCAPE, input_event_t::keyboard);
                   });
    }
    INFO(told);
    REQUIRE(ended);
    CHECK_FALSE(refused);
    // Only a death that was saved gets one.
    CHECK(memorial_count() == memorials + 1);
}

} // namespace

/// The start of the defense mode wrote its overmap outside of a save, after the server had taken
/// the seen squares. The next save must still work, and the loaded game must know the whole
/// surface. This starts the mode with "Allow save" through its own screens, saves and loads, in
/// each format. It loads all game data anew and changes all monsters, so it has a process of its
/// own.
TEST_CASE(
    "a defense game with saves allowed is saved and loaded", "[gamemode][defense][save][seen]") {
    const auto format = GENERATE(save_format::V1, save_format::V2_COMPRESSED_SQLITE3);
    CAPTURE(format);
    CHECK(passes_in_own_process([&] { start_save_and_load(special_game_type::DEFENSE, format); }));
}

/// A death saves the world in a save of its own, which the same early write could make fail. The
/// game then asks to try again and writes no memorial. The character dies here right after the
/// start, before any other save, and the next turn of the main loop must end the game with neither.
TEST_CASE("a death in a new defense game is saved", "[gamemode][defense][save][death][seen]") {
    const auto format = GENERATE(save_format::V1, save_format::V2_COMPRESSED_SQLITE3);
    CAPTURE(format);
    CHECK(passes_in_own_process([&] { start_and_die(format); }));
}

/// The tutorial shows the surface in the same way, but writes no overmap at its start. So its first
/// save must work, and the loaded game must know the whole surface, in each format.
TEST_CASE("a tutorial game is saved and loaded", "[gamemode][tutorial][save][seen]") {
    const auto format = GENERATE(save_format::V1, save_format::V2_COMPRESSED_SQLITE3);
    CAPTURE(format);
    CHECK(passes_in_own_process([&] { start_save_and_load(special_game_type::TUTORIAL, format); }));
}
