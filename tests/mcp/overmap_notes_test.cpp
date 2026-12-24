#include "avatar.h"
#include "cata_utility.h"
#include "catacharset.h"
#include "catch/catch.hpp"
#include "client_screen_support.h"
#include "coordinates.h"
#include "debug.h"
#include "filesystem.h"
#include "game.h"
#include "game/map_constants.h"
#include "npc.h"
#include "overmap/overmap.h"
#include "overmap/overmap_notes.h"
#include "overmap/overmapbuffer.h"
#include "overmap/overmapbuffer_registry.h"
#include "player_helpers.h"
#include "state_helpers.h"
#include "thread_pool.h"
#include "type_id.h"
#include "world.h"

#include <future>
#include <iterator>
#include <ranges>
#include <sqlite3.h>
#include <string>
#include <vector>

namespace {

/// A dimension of this test alone, gone with its overmaps and notes at the end. The server keeps
/// notes that are not saved while the world is open, so a shared one would pass them on.
struct own_dimension {
    explicit own_dimension(const std::string& name): id("notes_" + name + get_pid_string()) {}
    own_dimension(const own_dimension&) = delete;
    auto operator=(const own_dimension&) -> own_dimension& = delete;
    ~own_dimension() {
        unload_overmapbuffer_dimension(id);
        g->get_active_world()->delete_dimension_data(id.str());
    }
    auto buffer() const -> overmapbuffer& { return get_overmapbuffer(id); }
    /// Put the overmap of `at` in the save.
    auto save(const tripoint_abs_omt& at) const -> void {
        g->get_active_world()->start_save_tx();
        buffer().get_om_global(at).om->save(id);
        g->get_active_world()->commit_save_tx();
    }
    /// Drop the overmaps from memory, as travel to another dimension does.
    auto forget() const -> void { unload_overmapbuffer_dimension(id); }
    /// Forget, then open the overmap of `at` as the game does when it needs its terrain. A
    /// question about a note does not make an overmap that was never saved.
    auto reopen(const tripoint_abs_omt& at) const -> void {
        forget();
        buffer().get_om_global(at);
    }

    dimension_id id;
};

constexpr auto first = tripoint_abs_omt(10, 20, 0);
constexpr auto second = tripoint_abs_omt(12, 20, 0);

/// Put terrain that does not load where the overmap of `at` is saved, and open it.
auto open_broken(const dimension_id& dimension, const tripoint_abs_omt& at) -> void {
    auto* const world = g->get_active_world();
    world->start_save_tx();
    world->write_overmap(dimension.str(), project_to<coords::om>(at.xy()), [](std::ostream& out) {
        out << "not an overmap";
    });
    world->commit_save_tx();
    const auto opening = capture_debugmsg_during([&] {
        get_overmapbuffer(dimension).get_om_global(at);
    });
    CHECK_THAT(opening, Catch::Matchers::Contains("failed to load"));
}

} // namespace

/// A saved overmap that is not open must open for a question or a deletion, in every dimension.
/// The game looked for it in the dimension of the player and answered that there is no note.
TEST_CASE("a saved overmap of another dimension opens for its notes", "[overmap][notes]") {
    clear_all_state();
    const auto dim = own_dimension("closed");
    dim.buffer().add_note(first, "cache");
    dim.save(first);

    dim.forget();
    CHECK(dim.buffer().note(first) == "cache");
    dim.forget();
    dim.buffer().delete_note(first);
    CHECK_FALSE(dim.buffer().has_note(first));
}

/// Each square has its own note, also with the same text. The server applies the deletion, so it
/// must still hold after the game forgot the overmap and asks the server again.
TEST_CASE("deleting one of two equal notes keeps the other", "[overmap][notes]") {
    clear_all_state();
    const auto dim = own_dimension("equal");
    dim.buffer().add_note(first, "same");
    dim.buffer().add_note(second, "same");

    dim.buffer().delete_note(first);

    CHECK_FALSE(dim.buffer().has_note(first));
    CHECK(dim.buffer().note(second) == "same");
    dim.reopen(first);
    CHECK_FALSE(dim.buffer().has_note(first));
    CHECK(dim.buffer().note(second) == "same");
}

/// The server takes no change while a save is open. The player is told, and the copy that the
/// game shows stays as it was. The screen guard makes the message wait for an answer, as in play.
TEST_CASE("a refused note change is shown and changes nothing", "[overmap][notes]") {
    using namespace client_screen_test;
    clear_all_state();
    const auto dim = own_dimension("refused");
    dim.buffer().add_note(first, "kept");

    auto shown = std::string{};
    {
        const auto screen = screen_guard{};
        g->get_active_world()->start_save_tx();
        const auto end_save = on_out_of_scope([] { g->get_active_world()->rollback_save_tx(); });
        open_stack(
            [&] {
                const auto person = overmap_notes::person_request{};
                dim.buffer().add_note(first, "lost");
            },
            [&](const snapshot_t&, const screen_view&) {
                shown = top_json().dump();
                return input_event(KEY_ESCAPE, input_event_t::keyboard);
            });
    }

    CHECK_THAT(shown, Catch::Matchers::Contains("The note was not changed"));
    CHECK(dim.buffer().note(first) == "kept");
}

/// Map generation can set notes from the thread pool. Every answer replaces the whole level, so
/// an older one that arrived late would drop a note of another thread.
TEST_CASE("notes set from worker threads all reach the copy", "[overmap][notes]") {
    clear_all_state();
    const auto dim = own_dimension("workers");
    auto& buffer = dim.buffer();
    buffer.get_om_global(first);

    auto done = std::vector<std::future<void>>{};
    for (const auto x : std::views::iota(0, 32)) {
        done.push_back(get_thread_pool().submit_returning([&buffer, x] {
            buffer.add_note(first + point(x, 0), std::to_string(x));
        }));
    }
    for (auto& one : done) { one.get(); }

    CHECK(buffer.get_all_notes(0).size() == 32);
    for (const auto x : std::views::iota(0, 32)) {
        CHECK(buffer.note(first + point(x, 0)) == std::to_string(x));
    }
}

/// Notes belong to the character, not to the body that the player controls. Another character of
/// the world sees none, and the first one gets its unsaved notes back.
TEST_CASE("notes stay with the character", "[overmap][notes]") {
    clear_all_state();
    const auto dim = own_dimension("character");
    auto& you = get_avatar();
    const auto name = you.get_save_id();
    const auto restore = on_out_of_scope([&] { you.set_save_id(name); });
    dim.buffer().add_note(first, "my own note");

    SECTION("another body") {
        auto& follower = spawn_npc(you.bub_pos() + point_south, "test_talker");
        follower.set_fac(faction_id("your_followers"));
        follower.set_attitude(NPCATT_FOLLOW);
        const auto guard = control_npc_guard(follower);
        you.control_npc(follower);

        CHECK(you.get_save_id() == name);
        dim.reopen(first);
        CHECK(dim.buffer().note(first) == "my own note");
    }
    SECTION("another character") {
        you.set_save_id("other");
        dim.reopen(first);
        CHECK_FALSE(dim.buffer().has_note(first));
        dim.buffer().add_note(first, "theirs");

        you.set_save_id(name);
        dim.reopen(first);
        CHECK(dim.buffer().note(first) == "my own note");
    }
}

/// Travel and a reroll of the start forget overmaps that were never saved. The server refuses a
/// save without the seen document of a changed overmap, so the game has to open it again.
TEST_CASE("a note on a forgotten overmap does not block the save", "[overmap][notes][save]") {
    clear_all_state();
    const auto dim = own_dimension("forgotten");
    dim.buffer().add_note(first, "cache");
    dim.forget();

    auto saved = false;
    const auto errors = capture_debugmsg_during([&] { saved = g->save(false); });

    CHECK(errors == "");
    REQUIRE(saved);
    dim.forget();
    CHECK(dim.buffer().note(first) == "cache");
}

/// Another character of the world finds the overmap saved, but has no seen document for it, and
/// the server cannot make one. The game skipped the overmap, and the whole save was refused.
TEST_CASE(
    "a second character's note on a saved overmap does not block the save",
    "[overmap][notes][save]") {
    clear_all_state();
    const auto old_id = get_avatar().get_save_id();
    const auto restore = on_out_of_scope([&] { get_avatar().set_save_id(old_id); });
    const auto dim = own_dimension("second");
    dim.buffer().add_note(first, "cache");
    dim.save(first);

    get_avatar().set_save_id("notes_second" + get_pid_string());
    dim.buffer().add_note(second, "theirs");
    dim.forget();

    REQUIRE(g->save(false));
    dim.forget();
    CHECK(dim.buffer().note(second) == "theirs");
    CHECK_FALSE(dim.buffer().has_note(first));
}

/// An overmap that did not load is never saved. The server only checks that its file exists, so it
/// took a note on it, and then refused every save of a character without a seen document.
TEST_CASE("a note on an overmap that did not load is refused", "[overmap][notes][save]") {
    using namespace client_screen_test;
    clear_all_state();
    const auto dim = own_dimension("broken");
    open_broken(dim.id, first);

    auto shown = std::string{};
    auto saved = false;
    {
        const auto screen = screen_guard{};
        open_stack(
            [&] {
                const auto person = overmap_notes::person_request{};
                dim.buffer().add_note(first, "lost");
                saved = g->save(false);
            },
            [&](const snapshot_t&, const screen_view&) {
                shown += top_json().dump();
                return input_event(KEY_ESCAPE, input_event_t::keyboard);
            });
    }

    CHECK_THAT(shown, Catch::Matchers::Contains("The note was not changed"));
    CHECK_FALSE(dim.buffer().has_note(first));
    CHECK(saved);
}

/// The game makes notes by itself, of ore for one up to many times in one walk. A message for each
/// refused one would wait for a key every time.
TEST_CASE(
    "automatic notes on an overmap that did not load wait for no key", "[overmap][notes][save]") {
    using namespace client_screen_test;
    clear_all_state();
    const auto dim = own_dimension("automatic");
    open_broken(dim.id, first);

    auto waits = 0;
    auto saved = false;
    {
        const auto screen = screen_guard{};
        open_stack(
            [&] {
                for (const auto x : std::views::iota(0, 3)) {
                    dim.buffer().add_note(first + point(x, 0), "Signs of iron ore nearby.");
                }
                saved = g->save(false);
            },
            [&](const snapshot_t&, const screen_view&) {
                ++waits;
                return input_event(KEY_ESCAPE, input_event_t::keyboard);
            });
    }

    CHECK(waits == 0);
    CHECK_FALSE(dim.buffer().has_note(first));
    CHECK(saved);
}

/// The server lists the notes it has of an overmap that did not load, so a client can ask to delete
/// or mark one. The answer gives the real reason, not that there is no note.
TEST_CASE("a client's note change on a broken overmap says why", "[overmap][notes]") {
    clear_all_state();
    // Far from where other tests play, because the overworld keeps the broken file.
    constexpr auto at = tripoint_abs_omt(61 * OMAPX + 10, 20, 0);
    open_broken(g->get_current_dimension_id(), at);

    const auto changes = std::vector<nlohmann::json>{
        {{"set", "C:cache"}}, "delete", {{"danger", {{"on", true}, {"radius", 2}}}}};
    for (const auto& change : changes) {
        CAPTURE(change.dump());
        const auto refusal =
            overmap_notes::apply({.dimension = {}, .at = at, .change = change}).value_or("");
        CHECK_THAT(refusal, Catch::Matchers::Contains("could not be loaded"));
    }
}

/// The save only asks whether the character has a seen document. Reading a damaged one there
/// reported it in the middle of the save.
TEST_CASE("the save does not read a seen document to find it", "[overmap][notes][save]") {
    clear_all_state();
    const auto dim = own_dimension("damaged");
    auto* const world = g->get_active_world();
    dim.buffer().add_note(first, "cache");
    dim.save(first);
    dim.buffer().add_note(second, "not saved");

    const auto path =
        world->info->folder_path() + "/" + base64_encode(get_avatar().get_save_id()) + ".sqlite3";
    auto* database = static_cast<sqlite3*>(nullptr);
    const auto close = on_out_of_scope([&] { sqlite3_close(database); });
    REQUIRE(sqlite3_open(path.c_str(), &database) == SQLITE_OK);
    const auto damage =
        "UPDATE files SET data = x'789c0bad' WHERE path LIKE '%" + dim.id.str() + "%'";
    REQUIRE(sqlite3_exec(database, damage.c_str(), nullptr, nullptr, nullptr) == SQLITE_OK);
    REQUIRE(sqlite3_changes(database) == 1);

    world->start_save_tx();
    const auto end_save = on_out_of_scope([&] { world->rollback_save_tx(); });
    CHECK(capture_debugmsg_during([] { overmap_notes::write_unsaved(); }) == "");
}

/// The server cannot read these notes. Its overmap is then never saved, or the server would
/// refuse the whole save and the player could not save at all.
TEST_CASE("unreadable notes do not block the save", "[overmap][notes][save]") {
    clear_all_state();
    const auto source = own_dimension("readable");
    const auto dim = own_dimension("unreadable");
    auto* const world = g->get_active_world();
    source.buffer().get_om_global(first);
    source.save(first);
    const auto pos = project_to<coords::om>(first.xy());
    const auto text_of = [](std::istream& in) {
        return std::string(std::istreambuf_iterator<char>(in), {});
    };
    auto land = std::string{};
    REQUIRE(world->read_overmap(source.id.str(), pos, [&](std::istream& in) {
        land = text_of(in);
    }));
    const auto broken = std::string("# version 33\n{\"notes\":[5]}");
    world->start_save_tx();
    world->write_overmap(dim.id.str(), pos, [&](std::ostream& out) { out << land; });
    world->write_overmap_player_visibility(dim.id.str(), pos, [&](std::ostream& out) {
        out << broken;
    });
    world->commit_save_tx();

    const auto opening = capture_debugmsg_during([&] { dim.buffer().get_om_global(first); });
    CHECK_THAT(opening, Catch::Matchers::Contains("failed to load"));
    dim.buffer().add_note(first, "lost");
    CHECK_FALSE(dim.buffer().has_note(first));
    CHECK(g->save(false));

    auto after = std::string{};
    REQUIRE(world->read_overmap_player_visibility(dim.id.str(), pos, [&](std::istream& in) {
        after = text_of(in);
    }));
    CHECK(after == broken);
}

/// The debug menu can give a character the save name of another. The server then drops what it
/// holds of the other one, and the overmaps in memory must not show it either.
TEST_CASE("a renamed character does not show the other one's notes", "[overmap][notes][save]") {
    clear_all_state();
    const auto old_id = get_avatar().get_save_id();
    const auto restore = on_out_of_scope([&] { get_avatar().set_save_id(old_id); });
    const auto theirs = "notes_theirs" + get_pid_string();
    const auto mine = "notes_mine" + get_pid_string();
    const auto dim = own_dimension("renamed");
    constexpr auto third = tripoint_abs_omt(14, 20, 0);

    get_avatar().set_save_id(theirs);
    dim.buffer().add_note(second, "saved by the other");
    dim.save(second);
    dim.buffer().add_note(third, "not saved by the other");
    dim.forget();

    get_avatar().set_save_id(mine);
    dim.buffer().add_note(first, "cache");
    dim.save(first);
    REQUIRE(g->get_active_world()->rename_player(mine, theirs));
    get_avatar().set_save_id(theirs);

    CHECK(dim.buffer().note(first) == "cache");
    CHECK_FALSE(dim.buffer().has_note(second));
    CHECK_FALSE(dim.buffer().has_note(third));
    dim.forget();
    CHECK(dim.buffer().note(first) == "cache");
    CHECK_FALSE(dim.buffer().has_note(second));
    CHECK_FALSE(dim.buffer().has_note(third));
}
