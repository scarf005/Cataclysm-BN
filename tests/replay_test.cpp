#include "../src/map/map.h"
#include "../src/map/submap_load_manager.h"
#include "avatar.h"
#include "calendar.h"
#include "cata_utility.h"
#include "catch/catch.hpp"
#include "debug.h"
#include "engine_client/engine_client_mode.h"
#include "engine_client/protocol_engine.h"
#include "event/event.h"
#include "filesystem.h"
#include "game.h"
#include "game/map_constants.h"
#include "game_client/client_memory.h"
#include "game_client/client_memory_scope.h"
#include "game_client/shown_map.h"
#include "get_version.h"
#include "input.h"
#include "language.h"
#include "map/mapbuffer.h"
#include "map/mapbuffer_registry.h"
#include "messages.h"
#include "name.h"
#include "output.h"
#include "preload_config.h"
#include "replay/replay.h"
#include "replay_scope.h"
#include "rng.h"
#include "utils/path_info.h"
#include "utils/string_formatter.h"
#include "worldfactory.h"

#include <filesystem>
#include <fstream>
#include <locale>
#include <optional>
#include <regex>
#include <string>
#include <vector>

#if defined(__linux__)
#    include <fcntl.h>
#    include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace {

/// Makes `dir` the current directory until the end of the scope.
struct current_dir_scope {
    fs::path before = fs::current_path();
    explicit current_dir_scope(const fs::path& dir) { fs::current_path(dir); }
    ~current_dir_scope() { fs::current_path(before); }
};

auto key(int ch) -> input_event { return input_event(ch, input_event_t::keyboard); }

auto read_key(int ch) -> int {
    return replay::input([ch] { return key(ch); }).get_first_input();
}

auto lines(const fs::path& dir) -> std::vector<std::string> {
    auto result = std::vector<std::string>();
    auto in = std::ifstream(dir / "replay.jsonl");
    for (auto line = std::string{}; std::getline(in, line);) { result.push_back(line); }
    return result;
}

/// Replaces line `index` of `dir/replay.jsonl` with `text`. Index 0 is the header.
auto rewrite_line(const fs::path& dir, const size_t index, const std::string& text) -> void {
    auto all = lines(dir);
    all.at(index) = text;
    auto out = std::ofstream(dir / "replay.jsonl");
    for (const auto& line : all) { out << line << '\n'; }
}

/// Records input `a`, one random draw, the value 7 and input `b` from the world `w`. The lines
/// of replay.jsonl are the header, `a`, 7 and `b`. The key `z` before start() is not recorded,
/// as the language prompt and startup messages read keys before the world loads.
auto record(const fs::path& root) -> fs::path {
    const auto dir = root / "replay";
    REQUIRE(replay::record_to(dir, "w"));
    CHECK(read_key('z') == 'z');
    replay::start();
    CHECK(read_key('a') == 'a');
    rng(0, 9);
    CHECK(replay::value(7) == 7);
    CHECK(read_key('b') == 'b');
    replay::stop();
    return dir;
}

#if defined(__linux__)
/// Points the open `dir/replay.jsonl` at /dev/full, so that each later write fails as on a full
/// disk.
auto fill_disk(const fs::path& dir) -> void {
    const auto file = fs::canonical(dir / "replay.jsonl");
    auto found = 0;
    for (const auto& fd : fs::directory_iterator("/proc/self/fd")) {
        auto error = std::error_code{};
        if (fs::read_symlink(fd.path(), error) != file) { continue; }
        const auto full = open("/dev/full", O_WRONLY);
        found += dup2(full, std::stoi(fd.path().filename().string())) != -1;
        close(full);
    }
    REQUIRE(found == 1);
}
#endif

} // namespace

/// Recording sees all saved worlds, but playback sees only the recorded one. Discover both
/// sets with the same seed and check that the extra world consumes no game randomness.
TEST_CASE("world_discovery_keeps_the_replay_rng_in_sync", "[replay][world]") {
    const auto scope = replay_scope{};
    Name::load_from_file("tests/data/name.jsonc");
    const auto clear_names = on_out_of_scope([] { Name::clear(); });
    const auto dir = scope.root / "replay";
    const auto other = scope.root / "save" / "other";
    fs::create_directory(other);
    std::ofstream(other / "master.gsav") << "{}";
    auto factory = worldfactory{};
    REQUIRE(replay::record_to(dir, "w"));
    replay::start();
    factory.init();
    REQUIRE(factory.has_world("other"));
    const auto expected = rng_peek();
    replay::stop();

    REQUIRE(replay::play_from(dir));
    replay::start();
    factory.init();
    REQUIRE(factory.has_world("w"));
    REQUIRE_FALSE(factory.has_world("other"));
    CHECK(rng_peek() == expected);
}

/// Records `a`, a draw, 7 and `b`, then plays them back from a copy of the world while the client
/// sends `x`. Playback gives `a`, 7 and `b`, keeps the memorial and graveyard in the replay
/// directory, and uses CPU compute also after the options set GPU compute. Keys before start() and
/// after the last record come from the client, and the option applies again after the replay. Each
/// line gets the member `extra`, which playback does not read, and playback shows no debug message.
TEST_CASE("plays_back_recorded_inputs_and_values_in_order", "[replay]") {
    using preload_config::compute_accel;
    const auto scope = replay_scope{};
    preload_config::set_compute_accel(compute_accel::gpu_software);
    const auto dir = record(scope.root);
    CHECK(preload_config::get_compute_accel() == compute_accel::gpu_software);
    for (auto index = size_t{0}; index < 4; ++index) {
        rewrite_line(dir, index,
                     std::regex_replace(lines(dir)[index], std::regex(R"(\}$)"), ",\"extra\":1}"));
    }
    const auto error = capture_debugmsg_during([&] {
        CHECK(replay::play_from(dir).value() == "w");
        CHECK(fs::exists(dir / "play" / "world" / "w" / "master.gsav"));
        CHECK(PATH_INFO::memorialdir() == (dir / "play" / "memorial").string() + "/");
        CHECK(PATH_INFO::graveyarddir() == (dir / "play" / "graveyard").string() + "/");
        CHECK(read_key('x') == 'x');
        replay::start();
        preload_config::set_compute_accel(compute_accel::gpu);
        CHECK(preload_config::get_compute_accel() == compute_accel::cpu);
        CHECK(read_key('x') == 'a');
        rng(0, 9);
        CHECK(replay::value(0) == 7);
        CHECK(read_key('x') == 'b');
        CHECK(read_key('x') == 'x');
    });
    CHECK(error.empty());
    CHECK(preload_config::get_compute_accel() == compute_accel::gpu);
}

/// The profile can refuse a change while recording and take it in playback, for example after the
/// disk had been full. Records two refusals and one success between keys. Playback must give each
/// refusal without running the change, and must run the change that succeeded. Only refusals have a
/// line, so older recordings keep their format. The last refusal ends the file, and a change after
/// it runs too.
TEST_CASE("plays_back_a_refusal_without_running_the_change", "[replay]") {
    const auto scope = replay_scope{};
    const auto dir = scope.root / "replay";
    using reason = std::optional<std::string>;
    auto runs = 0;
    const auto change = [&](const reason& result) {
        return replay::refusal([&]() -> reason {
            ++runs;
            return result;
        });
    };
    REQUIRE(replay::record_to(dir, "w"));
    replay::start();
    CHECK(read_key('a') == 'a');
    CHECK(change("The disk is full.") == reason{"The disk is full."});
    CHECK(read_key('b') == 'b');
    CHECK_FALSE(change(std::nullopt));
    CHECK(read_key('c') == 'c');
    CHECK(change("Try again.") == reason{"Try again."});
    CHECK(runs == 3);
    replay::stop();
    // The header, three keys and two refusals.
    CHECK(lines(dir).size() == 6);
    CHECK_FALSE(replay::uses_config_copy());

    runs = 0;
    const auto error = capture_debugmsg_during([&] {
        REQUIRE(replay::play_from(dir));
        CHECK(replay::uses_config_copy());
        replay::start();
        CHECK(read_key('x') == 'a');
        CHECK(change(std::nullopt) == reason{"The disk is full."});
        CHECK(runs == 0);
        CHECK(read_key('x') == 'b');
        CHECK_FALSE(change(std::nullopt));
        CHECK(runs == 1);
        CHECK(read_key('x') == 'c');
        CHECK(change(std::nullopt) == reason{"Try again."});
        CHECK(runs == 1);
        CHECK_FALSE(change(std::nullopt));
        CHECK(runs == 2);
        CHECK(read_key('x') == 'x');
    });
    CHECK(error.empty());
    // The game goes on with the copied profile after the last recorded input.
    CHECK_FALSE(replay::active());
    CHECK(replay::uses_config_copy());
}

/// Plays the recording of record() once per case. Steps: `k` reads a key, `d` draws a random
/// number, `v` reads a value, `t` advances the turn and `w` widens the terminal. Earlier reads give
/// the recorded `a` and 7. The last step differs from the recording, so playback stops there with
/// the line and the cause, and that read and the next one give the client's input. The version and
/// the language are the same, so the message does not name them.
TEST_CASE("stops_playback_where_the_game_differs_from_the_recording", "[replay]") {
    const auto scope = replay_scope{};
    const auto restore_turn = restore_on_out_of_scope<time_point>(calendar::turn);
    const auto restore_width = restore_on_out_of_scope(TERMX);
    const auto dir = record(scope.root);
    const auto turn = to_turn<int>(calendar::turn);
    struct stop_case {
        std::string steps;
        int line = 0;
        std::string cause;
        std::string line_3; ///< Replaces line 3, the value 7, before playback.
    };
    const auto cases = std::vector<stop_case>{
        {.steps = "kvk", .line = 4, .cause = string_format("the game is at turn %d and RNG", turn)},
        {.steps = "kdvtk",
         .line = 4,
         .cause = string_format("the game is at turn %d and RNG", turn + 1)},
        {.steps = "kdk", .line = 3, .cause = "a value was recorded here"},
        {.steps = "v", .line = 2, .cause = "an input was recorded here"},
        {.steps = "wk",
         .line = 2,
         .cause = string_format(
             "the terminal is %dx%d, the recording is %dx%d", TERMX + 1, TERMY, TERMX, TERMY)},
        {.steps = "kdv", .line = 3, .line_3 = R"({"value":)"},
    };
    for (const auto& c : cases) {
        DYNAMIC_SECTION(c.steps) {
            if (!c.line_3.empty()) { rewrite_line(dir, 2, c.line_3); }
            REQUIRE(replay::play_from(dir));
            replay::start();
            const auto error = capture_debugmsg_during([&] {
                for (auto i = size_t{0}; i < c.steps.size(); ++i) {
                    const auto live = i + 1 == c.steps.size();
                    const auto step = c.steps[i];
                    if (step == 'k') { CHECK(read_key('x') == (live ? 'x' : 'a')); }
                    if (step == 'v') { CHECK(replay::value(0) == (live ? 0 : 7)); }
                    if (step == 'd') { rng(0, 9); }
                    if (step == 't') { calendar::turn += 1_turns; }
                    if (step == 'w') { TERMX += 1; }
                }
            });
            CHECK_THAT(
                error,
                Catch::Contains(string_format("Replay stopped at line %d of replay.jsonl", c.line))
                    && Catch::Contains(c.cause));
            CHECK_THAT(error, !Catch::Contains("recorded with"));
            CHECK(read_key('y') == 'y');
        }
    }
}

/// Tiles defers the map at the edge of the loaded area to the redraw, and curses loads it in the
/// turn. Requests the map 40 overmap tiles east and south of the avatar from a new load manager
/// during a recording, and updates the manager with deferral on. The manager keeps no deferred
/// work, because a replay loads the map in the turn in both clients.
TEST_CASE("loads_the_map_border_in_the_turn_during_a_replay", "[replay]") {
    const auto scope = replay_scope{};
    REQUIRE(replay::record_to(scope.root / "replay", "w"));
    replay::start();
    const auto dim = get_map().get_bound_dimension();
    const auto omt = project_to<coords::omt>(get_avatar().abs_pos()) + tripoint_rel_omt(40, 40, 0);
    const auto begin = project_to<coords::sm>(omt.xy());
    auto loader = submap_load_manager{};
    const auto handle = loader.request_load(
        load_request_source::lazy_border, dim, begin, begin + point_rel_sm(2, 2));
    loader.update(true);
    CHECK_FALSE(loader.has_deferred_lazy_border_work());
    loader.release_load(handle);
    loader.drain_lazy_loads();
    for (auto z = -OVERMAP_DEPTH; z <= OVERMAP_HEIGHT; ++z) {
        MAPBUFFER_REGISTRY.get(dim).unload_omt({omt.xy(), z}, false);
    }
}

/// Only the mouse scrolls the view at the window edge, so that curses plays a keyboard-only
/// recording of tiles. Records `a`, a timeout and `b`, and plays them through an input context.
/// After `a` and after the timeout with no scroll, edge scrolling reads no recorded value, so the
/// next read gives `b`.
TEST_CASE("reads_no_edge_scroll_value_after_a_key_or_a_timeout", "[replay]") {
    const auto scope = replay_scope{};
    const auto dir = scope.root / "replay";
    REQUIRE(replay::record_to(dir, "w"));
    replay::start();
    CHECK(read_key('a') == 'a');
    replay::input([] { return input_event(0, input_event_t::timeout); });
    CHECK(read_key('b') == 'b');
    replay::stop();
    REQUIRE(replay::play_from(dir));
    replay::start();
    auto ctxt = input_context("DEFAULTMODE");
    ctxt.register_action("ANY_INPUT");
    CHECK(ctxt.handle_input() == "ANY_INPUT");
    g->mouse_edge_scrolling_terrain(ctxt);
    CHECK(ctxt.handle_input(0) == "TIMEOUT");
    g->mouse_edge_scrolling_terrain(ctxt);
    CHECK(read_key('x') == 'b');
}

/// Records a mouse event, then names another client in the header. Playback stops at the mouse
/// event, because curses and tiles give other mouse positions.
TEST_CASE("stops_playback_at_mouse_input_from_another_client", "[replay]") {
    const auto scope = replay_scope{};
    const auto dir = scope.root / "replay";
    REQUIRE(replay::record_to(dir, "w"));
    replay::start();
    replay::input([] { return input_event(0, input_event_t::mouse); });
    replay::stop();
    rewrite_line(
        dir, 0,
        std::regex_replace(
            lines(dir).at(0), std::regex(R"("client":"\w+")"), R"("client":"other")"));
    REQUIRE(replay::play_from(dir));
    replay::start();
    const auto error = capture_debugmsg_during([] { CHECK(read_key('x') == 'x'); });
    CHECK_THAT(error, Catch::Contains("cannot play mouse input from other in"));
}

/// Save in one playback, then start another. The first save must survive on disk and the
/// second playback must start from the original world.
TEST_CASE("replaying_again_preserves_the_previous_save", "[replay]") {
    const auto scope = replay_scope{};
    const auto dir = record(scope.root);
    REQUIRE(replay::play_from(dir));
    const auto first_save = fs::path(PATH_INFO::savedir()) / "w" / "first.sav";
    std::ofstream(first_save) << "{}";
    REQUIRE(fs::exists(first_save));
    replay::stop();
    REQUIRE(replay::play_from(dir));
    CHECK(fs::exists(first_save));
    CHECK_FALSE(fs::exists(fs::path(PATH_INFO::savedir()) / "w" / "first.sav"));
}

/// Writes version `v0` and language `xx C` into the header, and plays a recording that stops at
/// line 4. The message names the recorded and the current version and language.
TEST_CASE("names_the_recorded_version_and_language_when_playback_stops", "[replay]") {
    const auto scope = replay_scope{};
    const auto dir = record(scope.root);
    const auto members = std::regex(R"("version":.*)");
    rewrite_line(
        dir, 0,
        std::regex_replace(lines(dir).at(0), members, R"("version":"v0","language":"xx C"})"));
    REQUIRE(replay::play_from(dir));
    replay::start();
    CHECK(read_key('x') == 'a');
    CHECK(replay::value(0) == 7);
    const auto error = capture_debugmsg_during([] { read_key('x'); });
    CHECK_THAT(
        error,
        Catch::Contains(
            string_format(" (recorded with version v0, this is %s)", getVersionString()))
            && Catch::Contains(string_format(
                " (recorded with language xx C, this is %s %s)", get_language().id,
                std::locale().name())));
}

/// Recordings made before the header had the version and the language still play. Removes both
/// from the header, and checks that playback gives `a`. Then reads a key where the value 7 was
/// recorded, and checks that the stop message names no recorded version or language.
TEST_CASE("plays_a_recording_without_a_version_or_a_language", "[replay]") {
    const auto scope = replay_scope{};
    const auto dir = record(scope.root);
    const auto members = std::regex(R"re(,"(version|language)":"[^"]*")re");
    rewrite_line(dir, 0, std::regex_replace(lines(dir).at(0), members, ""));
    REQUIRE(replay::play_from(dir));
    replay::start();
    CHECK(read_key('x') == 'a');
    const auto error = capture_debugmsg_during([] { read_key('x'); });
    CHECK_THAT(error, Catch::Contains("Replay stopped at line 3"));
    CHECK_THAT(error, !Catch::Contains("recorded with"));
}

/// The quit question after Ctrl-C reads its answer live. Reads `p` inside replay::paused while
/// recording, then `a`. Playback gives `a` first, so `p` is not in the recording.
TEST_CASE("leaves_reads_inside_paused_out_of_the_recording", "[replay]") {
    const auto scope = replay_scope{};
    const auto dir = scope.root / "replay";
    REQUIRE(replay::record_to(dir, "w"));
    replay::start();
    replay::paused([] { CHECK(read_key('p') == 'p'); });
    CHECK(read_key('a') == 'a');
    replay::stop();
    REQUIRE(replay::play_from(dir));
    replay::start();
    CHECK(read_key('x') == 'a');
}

/// Tiles reads keys with a timeout where curses blocks. Records a timeout and then `a`. A blocking
/// read in playback skips the timeout and gives `a`. A read with a 50 ms timeout gives the
/// timeout and then `a`.
TEST_CASE("skips_a_recorded_timeout_in_a_blocking_read", "[replay]") {
    const auto scope = replay_scope{};
    const auto dir = scope.root / "replay";
    REQUIRE(replay::record_to(dir, "w"));
    replay::start();
    replay::input([] { return input_event(0, input_event_t::timeout); });
    CHECK(read_key('a') == 'a');
    replay::stop();
    REQUIRE(replay::play_from(dir));
    replay::start();
    inp_mngr.reset_timeout();
    CHECK(read_key('x') == 'a');
    replay::stop();
    REQUIRE(replay::play_from(dir));
    replay::start();
    inp_mngr.set_timeout(50);
    CHECK(replay::input([] { return key('x'); }).type == input_event_t::timeout);
    CHECK(read_key('x') == 'a');
}

/// Records two timeouts and `a`, and sets their waits to 30, 40 and 5 ms. A blocking read in
/// playback skips both timeouts and waits 75 ms for `a`, as long as the player did.
TEST_CASE("waits_for_skipped_timeouts_in_a_blocking_read", "[replay]") {
    const auto scope = replay_scope{};
    const auto dir = scope.root / "replay";
    REQUIRE(replay::record_to(dir, "w"));
    replay::start();
    replay::input([] { return input_event(0, input_event_t::timeout); });
    replay::input([] { return input_event(0, input_event_t::timeout); });
    CHECK(read_key('a') == 'a');
    replay::stop();
    const auto ms = std::regex(R"("ms":\d+)");
    for (const auto& [index, wait] : {std::pair{1, 30}, std::pair{2, 40}, std::pair{3, 5}}) {
        rewrite_line(
            dir, index,
            std::regex_replace(lines(dir).at(index), ms, string_format(R"("ms":%d)", wait)));
    }
    REQUIRE(replay::play_from(dir));
    replay::start();
    inp_mngr.reset_timeout();
    auto wait = 0;
    const auto event = replay::input([&wait] {
        wait = inp_mngr.get_timeout();
        return key('x');
    });
    CHECK(event.get_first_input() == 'a');
    CHECK(wait == 75);
    CHECK(inp_mngr.get_timeout() == -1);
}

/// Widens the terminal by one column during the read of `a` while recording. The game acts on `a`
/// at the new size, so the recording stops with "Recording stopped after line 1" and leaves `a`
/// out. replay.jsonl has only the header.
TEST_CASE("leaves_out_an_input_read_while_the_terminal_size_changes", "[replay]") {
    const auto scope = replay_scope{};
    const auto restore_width = restore_on_out_of_scope(TERMX);
    const auto dir = scope.root / "replay";
    REQUIRE(replay::record_to(dir, "w"));
    replay::start();
    const auto widen_and_read = [] {
        TERMX += 1;
        return key('a');
    };
    const auto error = capture_debugmsg_during([&] {
        CHECK(replay::input(widen_and_read).get_first_input() == 'a');
    });
    CHECK_THAT(error, Catch::Contains("Recording stopped after line 1 of replay.jsonl"));
    CHECK(lines(dir).size() == 1);
}

/// Plays a recording of `a` and widens the terminal by one column during the wait for `a`. The
/// client sends `b` during the wait and `c` at the next read. The game would act on `a` at the new
/// size, so playback stops with "Replay stopped at line 2", reads the client again and gives `c` in
/// place of `a`.
TEST_CASE("stops_playback_when_the_terminal_size_changes_during_the_wait", "[replay]") {
    const auto scope = replay_scope{};
    const auto restore_width = restore_on_out_of_scope(TERMX);
    const auto dir = scope.root / "replay";
    REQUIRE(replay::record_to(dir, "w"));
    replay::start();
    CHECK(read_key('a') == 'a');
    replay::stop();
    REQUIRE(replay::play_from(dir));
    replay::start();
    const auto wider = TERMX + 1;
    auto next_key = 'b';
    const auto widen_and_read = [&] {
        TERMX = wider;
        return key(next_key++);
    };
    const auto error = capture_debugmsg_during([&] {
        CHECK(replay::input(widen_and_read).get_first_input() == 'c');
    });
    CHECK_THAT(error, Catch::Contains("Replay stopped at line 2 of replay.jsonl"));
}

/// Widens the terminal by one column, or sends the writes of replay.jsonl to /dev/full as on a full
/// disk, from the header or from input `a` on. Checks that the recording stops with the line and
/// the cause, and that `b`, `c` and the value 7 then come from the client without std::bad_cast.
TEST_CASE("stops_the_recording_when_the_size_changes_or_a_write_fails", "[replay]") {
    using preload_config::compute_accel;
    const auto scope = replay_scope{};
    const auto restore_width = restore_on_out_of_scope(TERMX);
    const auto dir = scope.root / "replay";
    preload_config::set_compute_accel(compute_accel::gpu_software);
    REQUIRE(replay::record_to(dir, "w"));
    SECTION("at a size change") {
        replay::start();
        TERMX += 1;
        const auto error = capture_debugmsg_during([] { CHECK(read_key('a') == 'a'); });
        CHECK_THAT(error, Catch::Contains("after line 1 of replay.jsonl: the terminal is"));
    }
    // /dev/full and /proc/self/fd exist only on Linux.
#if defined(__linux__)
    SECTION("at the header") {
        fill_disk(dir);
        const auto error = capture_debugmsg_during([] { replay::start(); });
        CHECK_THAT(error,
                   Catch::Contains(
                       "Recording stopped after line 0 of replay.jsonl: cannot write the file"));
    }
    SECTION("at an input") {
        replay::start();
        fill_disk(dir);
        const auto error = capture_debugmsg_during([] { CHECK(read_key('a') == 'a'); });
        CHECK_THAT(error,
                   Catch::Contains(
                       "Recording stopped after line 1 of replay.jsonl: cannot write the file"));
    }
#endif
    CHECK_FALSE(replay::active());
    CHECK(preload_config::get_compute_accel() == compute_accel::gpu_software);
    CHECK(read_key('b') == 'b');
    CHECK(read_key('c') == 'c');
    CHECK(replay::value(7) == 7);
}

/// Records with no world name, into a directory that exists, from the world `nope` that does not
/// exist, and into a directory inside the config directory. Then records into `replays/bug1` with
/// the config directory as the current directory. `replays` does not exist yet, so weakly_canonical
/// alone returns a relative path. Last, records with a config directory that does not exist, so the
/// copy fails. record_to refuses each with a message and leaves no replay directory, so that a
/// retry with it works.
TEST_CASE("refuses_to_record_without_a_world_or_into_a_bad_directory", "[replay]") {
    const auto scope = replay_scope{};
    const auto refusal = [](const fs::path& dir, const std::string& world) {
        const auto result = replay::record_to(dir, world);
        return result ? std::string("recorded") : result.error();
    };
    const auto dir = scope.root / "replay";
    CHECK(refusal(dir, "") == "--record needs --world");
    CHECK(refusal(scope.root, "w") == scope.root.string() + " already exists");
    CHECK(refusal(dir, "nope") == "no world named nope");
    CHECK_FALSE(fs::exists(dir));
    const auto inside = scope.root / "config" / "replays" / "bug1";
    CHECK(refusal(inside, "w") == inside.string() + " is inside " + PATH_INFO::config_dir());
    CHECK_FALSE(fs::exists(inside));
    {
        const auto cwd = current_dir_scope(scope.root / "config");
        CHECK(refusal("replays/bug1", "w") == "replays/bug1 is inside " + PATH_INFO::config_dir());
    }
    CHECK_FALSE(fs::exists(inside));
    PATH_INFO::set_config_dir((scope.root / "missing").string() + "/");
    CHECK(refusal(dir, "w") != "recorded");
    CHECK_FALSE(fs::exists(dir));
}

/// Records with --optionfile set to a file that does not exist, while the config directory has an
/// options.json. The session runs on default options, so the recording must not have the
/// options.json of the config directory.
TEST_CASE("leaves_out_the_options_of_a_missing_option_file", "[replay]") {
    const auto scope = replay_scope{};
    std::ofstream(scope.root / "config" / "options.json") << "[]";
    PATH_INFO::set_options((scope.root / "missing.json").string());
    const auto dir = record(scope.root);
    CHECK_FALSE(fs::exists(dir / "config" / "options.json"));
}

/// Records with --optionfile and --autopickupfile set to other files, and checks that the
/// recording has those files.
TEST_CASE("records_the_files_of_optionfile_and_autopickupfile", "[replay]") {
    const auto scope = replay_scope{};
    fs::create_directories(scope.root / "other");
    std::ofstream(scope.root / "other" / "options.json") << "[]";
    std::ofstream(scope.root / "other" / "auto_pickup.json") << "[1]";
    PATH_INFO::set_options((scope.root / "other" / "options.json").string());
    PATH_INFO::set_autopickup((scope.root / "other" / "auto_pickup.json").string());
    const auto dir = record(scope.root);
    CHECK(read_entire_file((dir / "config" / "options.json").string()) == "[]");
    CHECK(read_entire_file((dir / "config" / "auto_pickup.json").string()) == "[1]");
}

/// A client can send a registered action without a key binding or invoke a screen control.
/// Record each through the normal input gateway and check that playback keeps its arguments.
TEST_CASE("replay_preserves_client_commands", "[replay][interaction]") {
    const auto scope = replay_scope{};
    const auto dir = scope.root / "replay";
    auto event = input_event{};
    SECTION("registered action") {
        event.type = input_event_t::keyboard;
        event.action = "RIGHT";
    }
    SECTION("mode") {
        event = engine_client::mode_operation_event({.mode = "safe_mode", .value = "off"});
    }
    SECTION("cancel") {
        event.type = input_event_t::interaction;
        event.interaction = game_client::interaction_event{
            .operation = game_client::interaction_operation::cancel, .schema_id = "GAME"};
    }
    SECTION("invoke") {
        event.type = input_event_t::interaction;
        event.interaction = game_client::interaction_event{
            .operation = game_client::interaction_operation::invoke,
            .schema_id = "ADVANCED_INVENTORY",
            .target_id = "aim:move",
            .arguments = game_client::interaction_arguments{
                .row = "item:1",
                .count = -3,
                .text = "rock",
                .position = game_client::interaction_position{.x = 1, .y = -2, .z = 0},
                .pane = "pane:right"}};
    }
    REQUIRE(replay::record_to(dir, "w"));
    replay::start();
    replay::input([&] { return event; });
    replay::stop();
    REQUIRE(replay::play_from(dir));
    replay::start();
    // A recorded input must never consume a pending command from the controller.
    const auto clear_provider = on_out_of_scope([] {
        if (protocol_engine()) { game_client::memory::set_input_provider({}); }
    });
    if (protocol_engine()) {
        game_client::memory::set_input_provider([](int) {
            FAIL("Playback read live input");
            return input_event{};
        });
    }
    const auto played = inp_mngr.get_input_event();
    CHECK(played.type == event.type);
    CHECK(played.action == event.action);
    CHECK(played.interaction == event.interaction);
}

/// A malformed invocation must stop playback before it can act on the current screen.
/// Replace a recorded key with each invalid payload and verify that live input resumes.
TEST_CASE("replay_stops_at_invalid_client_commands", "[replay][interaction]") {
    const auto scope = replay_scope{};
    const auto dir = record(scope.root);
    const auto payload =
        GENERATE(R"("target_id":"aim:move")", R"("target_id":"","arguments":{})",
                 R"("target_id":"aim:move","value":"text","arguments":{})");
    const auto header = string_format(
        R"("type":%d,"interaction":{"operation":"invoke",%s})",
        static_cast<int>(input_event_t::interaction), payload);
    rewrite_line(dir, 1, std::regex_replace(lines(dir).at(1), std::regex(R"("type":\d+)"), header));
    REQUIRE(replay::play_from(dir));
    replay::start();
    const auto error = capture_debugmsg_during([] { CHECK(read_key('x') == 'x'); });
    CHECK_THAT(error, Catch::Contains("Replay stopped at line 2 of replay.jsonl"));
    CHECK_FALSE(replay::active());
}

TEST_CASE("replay_rejects_semantic_interaction_on_classic_event_types", "[replay][interaction]") {
    const auto scope = replay_scope{};
    const auto dir = record(scope.root);
    const auto classic_with_interaction =
        R"("type":2,"interaction":{"operation":"cancel","schema_id":"GAME"})";
    rewrite_line(
        dir, 1,
        std::regex_replace(lines(dir).at(1), std::regex(R"("type":\d+)"), classic_with_interaction));
    REQUIRE(replay::play_from(dir));
    replay::start();
    const auto error = capture_debugmsg_during([] { CHECK(read_key('x') == 'x'); });
    CHECK_THAT(error, Catch::Contains("Replay stopped at line 2 of replay.jsonl"));
    CHECK_FALSE(replay::active());
}

TEST_CASE("replay_preserves_smaller_recorded_terminal_size_in_headless_mode", "[replay]") {
    const auto scope = replay_scope{};
    const auto dir = record(scope.root);
    rewrite_line(
        dir, 0,
        std::regex_replace(lines(dir).at(0), std::regex(R"("width":\d+,"height":\d+)"),
                           R"("width":114,"height":35)"));
    REQUIRE(replay::play_from(dir));
    CHECK(replay::is_playback_requested());
    replay::apply_terminal_size();
    CHECK(get_option<int>("TERMINAL_X") == 114);
    CHECK(get_option<int>("TERMINAL_Y") == 35);
    replay::stop();
    CHECK_FALSE(replay::is_playback_requested());
}

/// Playback has no client that says how much of the map it shows, and that limits how far the view
/// moves while driving. A size declared between two inputs waits for the next one, as in playback.
TEST_CASE("replays_the_squares_that_the_client_shows", "[replay]") {
    using game_client::shown_map::declared;
    const auto scope = replay_scope{};
    const auto memory = game_client::memory::scoped_state{};
    const auto dir = scope.root / "replay";
    REQUIRE(replay::record_to(dir, "w"));
    replay::declare_squares(point(29, 23));
    replay::start();
    CHECK(declared() == point(29, 23));
    CHECK(read_key('a') == 'a');
    replay::declare_squares(point(15, 19));
    CHECK(declared() == point(29, 23));
    CHECK(read_key('b') == 'b');
    CHECK(declared() == point(15, 19));
    replay::input([] {
        replay::declare_squares(point(49, 33));
        CHECK(declared() == point(49, 33));
        return key('c');
    });
    CHECK(read_key('d') == 'd');
    replay::stop();

    declared().reset();
    REQUIRE(replay::play_from(dir));
    replay::declare_squares(point(7, 7));
    CHECK_FALSE(declared());
    replay::start();
    CHECK(declared() == point(29, 23));
    CHECK(read_key('x') == 'a');
    CHECK(declared() == point(29, 23));
    CHECK(read_key('x') == 'b');
    CHECK(declared() == point(15, 19));
    replay::declare_squares(point(7, 7));
    CHECK(declared() == point(15, 19));
    CHECK(read_key('x') == 'c');
    CHECK(declared() == point(49, 33));
    CHECK(read_key('x') == 'd');
    CHECK(declared() == point(49, 33));
}

TEST_CASE("replays_a_recording_without_the_squares_that_the_client_shows", "[replay]") {
    const auto scope = replay_scope{};
    const auto memory = game_client::memory::scoped_state{};
    const auto dir = record(scope.root);
    CHECK_FALSE(lines(dir).at(0).contains("squares"));
    CHECK_FALSE(lines(dir).at(1).contains("squares"));
    REQUIRE(replay::play_from(dir));
    replay::start();
    CHECK(read_key('x') == 'a');
    CHECK_FALSE(game_client::shown_map::declared());
}
