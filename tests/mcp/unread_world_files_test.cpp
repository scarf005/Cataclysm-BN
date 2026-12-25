#include "avatar.h"
#include "cached_options.h"
#include "cata_utility.h"
#include "catacharset.h"
#include "catch/catch.hpp"
#include "client_screen_support.h"
#include "debug.h"
#include "filesystem.h"
#include "fresh_world.h"
#include "game.h"
#include "state_helpers.h"
#include "world.h"
#include "worldfactory.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <memory>
#include <string>
#include <system_error>

namespace ec = engine_client;
using namespace client_screen_test;

namespace {

namespace fs = std::filesystem;

/// The player reaches it with a key, and it is private.
struct quickload_member {
    using type = void (game::*)();
    friend auto native_member(quickload_member) -> type;
};
template <typename Tag, typename Tag::type Member> struct native_test_member {
    friend auto native_member(Tag /*tag*/) -> typename Tag::type { return Member; }
};
template struct native_test_member<quickload_member, &game::quickload>;
auto quickload() -> void { (g.get()->*native_member(quickload_member{}))(); }

/// A character with an own name in a world of its own, saved once.
struct saved_game {
    explicit saved_game(const save_format format = save_format::V2_COMPRESSED_SQLITE3)
        : place(format) {
        get_avatar().set_save_id("unread_" + get_pid_string());
        get_avatar().name = "saved";
        REQUIRE(g->save(false));
    }
    saved_game(const saved_game&) = delete;
    auto operator=(const saved_game&) -> saved_game& = delete;
    ~saved_game() {
        g->clear_failed_load_save_block();
        clear_all_state();
    }
    /// A name that starts with a point is one of the character.
    auto file(const std::string& name) const -> std::string {
        const auto own = name.starts_with('.') ? base64_encode(get_avatar().get_save_id()) : "";
        return place.info.folder_path() + "/" + own + name;
    }

    format_world place;
};

auto put(const std::string& path, const std::string& text) -> void {
    auto out = std::ofstream(path, std::ios::binary | std::ios::trunc);
    out << text;
    REQUIRE(out.good());
}

auto bytes(const std::string& path) -> std::string {
    auto in = std::ifstream(path, std::ios::binary);
    REQUIRE(in.good());
    return std::string(std::istreambuf_iterator<char>(in), {});
}

/// A file that another program holds.
struct held_file {
    explicit held_file(const std::string& path): path(path) {
        fs::permissions(path, fs::perms::none);
        INFO("This test cannot run as root, who can read every file.");
        REQUIRE_FALSE(std::ifstream(path).good());
    }
    held_file(const held_file&) = delete;
    auto operator=(const held_file&) -> held_file& = delete;
    ~held_file() {
        auto error = std::error_code{};
        fs::permissions(path, fs::perms::owner_read | fs::perms::owner_write, error);
    }

    std::string path;
};

/// The popups of an action, without the places where their lines break.
auto popups_of(const std::function<void()>& action) -> std::string {
    const auto guard = screen_guard{};
    auto shown = std::string{};
    open_stack(action, [&](const snapshot_t&, const ec::screen_view&) {
        shown += top_json().dump();
        return input_event(' ', input_event_t::keyboard);
    });
    for (auto at = shown.find("\\n"); at != std::string::npos; at = shown.find("\\n")) {
        shown.erase(at, 2);
    }
    std::erase(shown, ' ');
    return shown;
}

} // namespace

/// Defaults stood in for such a file, and the next save wrote them over it. Or every save failed.
TEST_CASE("a load does not start without a file of the world", "[save][load][unread_files]") {
    const auto name =
        GENERATE(as<std::string>{}, ".sav", "master.gsav", "dimension_data.gsav", "artifacts.gsav",
                 "lua_state.json", "mods.json", ".log", "worldoptions.json");
    const auto held = GENERATE(true, false);
    CAPTURE(name, held);
    const auto own = saved_game();
    const auto path = own.file(name);
    if (!file_exist(path)) { put(path, name == "artifacts.gsav" ? "[]" : "{}"); }
    const auto good = bytes(path);
    auto& you = get_avatar();
    you.name = "playing";
    if (!held) {
        // As after a power cut.
        put(path, "[{ broken");
        if (name == ".log" || name == "worldoptions.json") {
            // These cost no progress, and the next save keeps a copy.
            CHECK(g->get_active_world()->ready_to_load(you.get_save_id()));
            return;
        }
    }
    {
        const auto holder = held ? std::make_unique<held_file>(path) : nullptr;
        CHECK(popups_of(quickload).contains(fs::path(path).filename().string()));
        // The game goes on as it was.
        CHECK(you.name == "playing");
    }
    CHECK(bytes(path) == (held ? good : "[{ broken"));
    put(path, good);
    quickload();
    CHECK(you.name == "saved");
    CHECK(g->save(false));
}

TEST_CASE("a file that is lost after the check stops the load", "[save][load][unread_files]") {
    const auto name =
        GENERATE(as<std::string>{}, ".sav", "master.gsav", "dimension_data.gsav", "lua_state.json",
                 ".log", ".log.jsonl");
    CAPTURE(name);
    const auto own = saved_game();
    const auto path = own.file(name);
    if (!file_exist(path)) { put(path, "{}"); }
    const auto good = bytes(path);
    const auto save = save_t::from_save_id(get_avatar().get_save_id());
    auto* const world = g->get_active_world();
    REQUIRE(world->ready_to_load(get_avatar().get_save_id()));
    world->reopen();
    {
        const auto holder = held_file(path);
        CHECK(capture_debugmsg_during([&] {
                  CHECK_FALSE(g->load(save));
              }).contains(fs::path(path).filename().string()));
        CHECK_FALSE(g->save(false));
    }
    CHECK(bytes(path) == good);
    world->reopen();
    CHECK(g->load(save));
}

TEST_CASE("a start with a world tells which file stops it", "[save][load][unread_files]") {
    clear_all_state();
    REQUIRE(g->save(false));
    const auto* const info = g->get_active_world()->info;
    const auto path = info->folder_path() + "/dimension_data_held.gsav";
    put(path, "{}");
    const auto cleanup = on_out_of_scope([&] {
        fs::remove(path);
        g->get_active_world()->allow_saves();
        clear_all_state();
    });
    const auto holder = held_file(path);
    CHECK(popups_of([&] {
              CHECK_FALSE(g->load(info->world_name));
          }).contains("dimension_data_held.gsav"));
}

/// A new character can have the name of one that could not be loaded.
TEST_CASE("a save replaces what it could not read only beside a copy", "[save][unread_files]") {
    const auto name = GENERATE(as<std::string>{}, ".sav", ".zones.json", "uistate.json");
    CAPTURE(name);
    const auto own = saved_game();
    const auto path = own.file(name);
    // What the game would not write itself.
    const auto old = std::string("{ }\n\n\n");
    put(path, old);
    auto* const world = g->get_active_world();
    {
        const auto holder = held_file(path);
        capture_debugmsg_during([&] {
            world->read_from_file(fs::path(path).filename().string(), [](std::istream&) {});
        });
        CHECK(world->file_exist(fs::path(path).filename().string()));
        CHECK_FALSE(g->save(false));
    }
    CHECK(bytes(path) == old);
    CHECK(g->save(false));
    CHECK(bytes(path) != old);
    CHECK(bytes(path + ".unreadable") == old);
}

/// Run it by name. The load reads the same files again.
TEST_CASE("the time of the check before a load", "[.][unread_files_time]") {
    const auto own = saved_game();
    auto large = std::string("[0");
    while (large.size() < 1 << 20) { large += ",{\"id\":\"rock\",\"at\":[1,2,3]}"; }
    large += "]";
    // Far more than a world that was played for years: 64 files of 1 MiB.
    for (auto i = 0; i < 64; ++i) {
        put(own.file("dimension_data_" + std::to_string(i) + ".gsav"), large);
    }
    const auto start = std::chrono::steady_clock::now();
    CHECK(g->get_active_world()->ready_to_load(get_avatar().get_save_id()));
    const auto time = std::chrono::steady_clock::now() - start;
    WARN("64 MiB in 64 files: " << std::chrono::duration<double>(time).count() << " s");
}
