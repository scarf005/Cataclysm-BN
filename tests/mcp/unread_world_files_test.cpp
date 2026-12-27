#include "auto_note.h"
#include "avatar.h"
#include "cached_options.h"
#include "cata_utility.h"
#include "catacharset.h"
#include "catalua.h"
#include "catalua/catalua_impl.h"
#include "catalua_sol.h"
#include "catch/catch.hpp"
#include "client_screen_support.h"
#include "clzones.h"
#include "debug.h"
#include "dimension_info.h"
#include "effect.h"
#include "engine_client/calculation.h"
#include "engine_client/message_feed.h"
#include "event/records.h"
#include "filesystem.h"
#include "fresh_world.h"
#include "game.h"
#include "game/map_constants.h"
#include "init.h"
#include "main_menu.h"
#include "map/map.h"
#include "messages.h"
#include "options.h"
#include "overmap/overmap_place.h"
#include "state_helpers.h"
#include "uistate.h"
#include "world.h"
#include "worldfactory.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <ranges>
#include <set>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#if defined(__unix__) || defined(__APPLE__)
#    include <netinet/in.h>
#    include <poll.h>
#    include <sys/socket.h>
#    include <unistd.h>
#endif

namespace ec = engine_client;
using namespace client_screen_test;

namespace {

namespace fs = std::filesystem;

/// The list of items sets it, and it is private.
struct item_filter_member {
    using type = std::string game::*;
    friend auto native_member(item_filter_member) -> type;
};
struct upvote_member {
    using type = std::string game::*;
    friend auto native_member(upvote_member) -> type;
};
struct downvote_member {
    using type = std::string game::*;
    friend auto native_member(downvote_member) -> type;
};
/// The player reaches it with a key, and it is private.
struct quickload_member {
    using type = void (game::*)();
    friend auto native_member(quickload_member) -> type;
};
/// The main menu loads with it, and it is private.
struct refused_menu_load_member {
    using type = bool (main_menu::*)(const std::string&);
    friend auto native_member(refused_menu_load_member) -> type;
};
/// Makes a world one that the menu finds by its name, and it is private.
struct list_world_member {
    using type = WORLDINFO* (worldfactory::*)(std::unique_ptr<WORLDINFO>);
    friend auto native_member(list_world_member) -> type;
};
template <typename Tag, typename Tag::type Member> struct native_test_member {
    friend auto native_member(Tag /*tag*/) -> typename Tag::type { return Member; }
};
template struct native_test_member<quickload_member, &game::quickload>;
template struct native_test_member<refused_menu_load_member, &main_menu::load_character_tab>;
template struct native_test_member<list_world_member, &worldfactory::add_world>;
template struct native_test_member<item_filter_member, &game::sFilter>;
template struct native_test_member<upvote_member, &game::list_item_upvote>;
template struct native_test_member<downvote_member, &game::list_item_downvote>;
auto quickload() -> void { (g.get()->*native_member(quickload_member{}))(); }

/// A character with an own name in a world of its own, saved once.
struct saved_game {
    explicit saved_game(const save_format format = save_format::V2_COMPRESSED_SQLITE3)
        : place(format) {
        get_avatar().set_save_id("unread_" + get_pid_string());
        get_avatar().name = "saved";
        see_own_land();
        REQUIRE(g->save(false));
    }
    saved_game(const saved_game&) = delete;
    auto operator=(const saved_game&) -> saved_game& = delete;
    ~saved_game() {
        g->clear_failed_load_save_block();
        clear_all_state();
        get_avatar().name = name_before;
    }
    /// A name that starts with a point is one of the character.
    auto file(const std::string& name) const -> std::string {
        const auto own = name.starts_with('.') ? base64_encode(get_avatar().get_save_id()) : "";
        return place.info.folder_path() + "/" + own + name;
    }

    std::string name_before = get_avatar().name;
    format_world place;
};

/// What the list of items shows, and which items it puts first and last.
struct item_filters {
    auto set(const std::string& text) const -> void {
        for (auto* const filter : all) { *filter = text; }
    }
    auto all_are(const std::string& text) const -> bool {
        return std::ranges::all_of(all, [&](const auto* filter) { return *filter == text; });
    }

    std::array<std::string*, 3> all =
        {&(g.get()->*native_member(item_filter_member{})),
         &(g.get()->*native_member(upvote_member{})),
         &(g.get()->*native_member(downvote_member{}))};
    restore_on_out_of_scope<std::string> shown{*all[0]};
    restore_on_out_of_scope<std::string> first{*all[1]};
    restore_on_out_of_scope<std::string> last{*all[2]};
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

/// As the menu does.
auto open_again() -> void {
    auto* const world = g->get_active_world();
    const auto save = save_t::from_save_id(get_avatar().get_save_id());
    REQUIRE(world->ready_to_load(save.decoded_name()));
    world->reopen();
    REQUIRE(g->load(save));
}

/// The text of screens without the places where their lines break.
auto squeezed(std::string shown) -> std::string {
    for (auto at = shown.find("\\n"); at != std::string::npos; at = shown.find("\\n")) {
        shown.erase(at, 2);
    }
    std::erase(shown, ' ');
    return shown;
}

/// The popups of an action, without the places where their lines break.
auto popups_of(const std::function<void()>& action) -> std::string {
    const auto guard = screen_guard{};
    auto shown = std::string{};
    open_stack(action, [&](const snapshot_t&, const ec::screen_view&) {
        shown += top_json().dump();
        return input_event(' ', input_event_t::keyboard);
    });
    return squeezed(std::move(shown));
}

/// What a mod of the world stores. Scripts reach it as game.mod_storage.
struct stored_by_mod {
    stored_by_mod() {
        const auto& mods = g->get_active_world()->info->active_mod_order;
        const auto found = std::ranges::find_if(mods, [](const mod_id& mod) {
            return mod.is_valid();
        });
        REQUIRE(found != mods.end());
        mod = found->str();
        before = all()[mod].get<sol::object>();
        clear();
    }
    stored_by_mod(const stored_by_mod&) = delete;
    auto operator=(const stored_by_mod&) -> stored_by_mod& = delete;
    ~stored_by_mod() { all()[mod] = before; }
    static auto lua() -> sol::state& { return DynamicDataLoader::get_instance().lua->lua; }
    static auto all() -> sol::table { return lua()["game"]["cata_internal"]["mod_storage"]; }
    auto table() const -> sol::table { return all()[mod]; }
    auto clear() const -> void { all()[mod] = lua().create_table(); }

    std::string mod;
    sol::object before;
};

} // namespace

/// Defaults stood in for such a file, and the next save wrote them over it. Or every save failed.
TEST_CASE("a load does not start without a file of the world", "[save][load][unread_files]") {
    const auto own = saved_game();
    auto& you = get_avatar();
    you.name = "playing";
    const auto is_ready = [&] { return g->get_active_world()->ready_to_load(you.get_save_id()); };
    for (const auto* const name :
         {".sav", "master.gsav", "dimension_data.gsav", "artifacts.gsav", "lua_state.json",
          "mods.json", ".log", "worldoptions.json"}) {
        const auto path = own.file(name);
        const auto file = fs::path(path).filename().string();
        if (!file_exist(path)) { put(path, file == "artifacts.gsav" ? "[]" : "{}"); }
        const auto good = bytes(path);
        // These cost no progress, and the next save keeps a copy.
        const auto can_break = file.ends_with(".log") || file == "worldoptions.json";
        for (const auto held : {true, false}) {
            CAPTURE(name, held);
            // As after a power cut.
            const auto text = held ? good : "[{ broken";
            put(path, text);
            if (!held && can_break) {
                CHECK(is_ready());
            } else {
                const auto holder = held ? std::make_unique<held_file>(path) : nullptr;
                CHECK(popups_of(quickload).contains(file));
                // The game goes on as it was.
                CHECK(you.name == "playing");
            }
            CHECK(bytes(path) == text);
            put(path, good);
            CHECK(is_ready());
        }
    }
    // The load was refused before it changed anything, so one load is enough for all files.
    quickload();
    CHECK(you.name == "saved");
    CHECK(g->save(false));
}

TEST_CASE("a file that is lost after the check stops the load", "[save][load][unread_files]") {
    const auto own = saved_game();
    const auto id = get_avatar().get_save_id();
    const auto save = save_t::from_save_id(id);
    auto* const world = g->get_active_world();
    for (const auto* const name :
         {".sav", "master.gsav", "dimension_data.gsav", "lua_state.json", ".log", ".log.jsonl"}) {
        CAPTURE(name);
        const auto path = own.file(name);
        if (!file_exist(path)) {
            // Empty memorial files can be absent. An empty object is not a memorial entry.
            const auto memorial = path.ends_with(".log") || path.ends_with(".log.jsonl");
            put(path, memorial ? "" : "{}");
        }
        const auto good = bytes(path);
        REQUIRE(world->ready_to_load(id));
        world->reopen();
        {
            const auto holder = held_file(path);
            CHECK(capture_debugmsg_during([&] {
                      CHECK_FALSE(g->load(save));
                  }).contains(fs::path(path).filename().string()));
            CHECK(popups_of([] { CHECK_FALSE(g->save(false)); }).contains("Thegameisnotsaved"));
        }
        CHECK(bytes(path) == good);
        world->reopen();
        // Each file stops the load at another place. The next one needs a whole game again.
        REQUIRE(g->load(save));
    }
}

/// The save wrote such values, and no load could read the file again.
TEST_CASE(
    "values of a mod that no save can hold do not close the world",
    "[save][load][lua][unread_files]") {
    const auto own = saved_game();
    const auto stored = stored_by_mod();
    auto storage = stored.table();
    storage["big"] = int64_t{1} << 31;
    storage["speed"] = std::numeric_limits<double>::infinity();
    storage["callback"] = stored.lua().safe_script("return function() end").get<sol::object>();
    storage["inner"] =
        stored.lua().create_table_with("kept", 7, "nan", std::numeric_limits<double>::quiet_NaN());
    // It has serialize(), but a load cannot make a new one.
    storage["effect"] =
        effect(&efftype_id("bleed").obj(), 1_minutes, body_part_torso, 1, calendar::turn);
    const auto told = capture_debugmsg_during([] { CHECK(g->save(false)); });
    for (const auto& part : {stored.mod.c_str(), "speed", "callback", "inner.nan", "effect"}) {
        CAPTURE(part, told);
        CHECK(told.contains(part));
    }
    // Not again at every save.
    CHECK(capture_debugmsg_during([] { CHECK(g->save(false)); }).empty());
    // But a value that was not lost before is news.
    storage["second"] = stored.lua().safe_script("return function() end").get<sol::object>();
    const auto second = capture_debugmsg_during([] { CHECK(g->save(false)); });
    CHECK(second.contains("second"));
    CHECK_FALSE(second.contains("speed"));

    const auto from_menu = GENERATE(false, true);
    CAPTURE(from_menu);
    stored.clear();
    get_avatar().name = "playing";
    if (from_menu) {
        open_again();
    } else {
        quickload();
    }
    CHECK(get_avatar().name == "saved");
    CHECK_FALSE(stored.table()["effect"].valid());
    storage = stored.table();
    CHECK(storage["big"].get<int64_t>() == int64_t{1} << 31);
    CHECK_FALSE(storage["speed"].valid());
    CHECK_FALSE(storage["callback"].valid());
    CHECK(storage["inner"]["kept"].get<int>() == 7);
    CHECK_FALSE(file_exist(own.file("lua_state.json.unreadable")));
}

/// The player can turn off what scripts log.
TEST_CASE("debug.log names each value of a mod that is lost", "[save][lua][unread_files]") {
    const auto own = saved_game();
    const auto stored = stored_by_mod();
    auto storage = stored.table();
    const auto add = [&](const int from, const int to) {
        for (auto i = from; i < to; ++i) {
            storage["lost_" + std::to_string(i) + "_"] = std::numeric_limits<double>::infinity();
        }
    };
    const auto names_all = [](const std::string& text, const int from, const int to) {
        return std::ranges::all_of(std::views::iota(from, to), [&](const int i) {
            return text.contains("lost_" + std::to_string(i) + "_");
        });
    };
    add(0, 1);
    CHECK(names_all(capture_debugmsg_during([] { CHECK(g->save(false)); }), 0, 1));
    add(1, 13);
    const auto told = capture_debugmsg_during([] { CHECK(g->save(false)); });
    CAPTURE(told);
    CHECK(told.contains("and 2 more"));
    CHECK(told.contains("More values of the same mod were lost"));
    CHECK(names_all(told, 1, 13));
    CHECK_FALSE(told.contains("lost_0_"));
}

TEST_CASE(
    "a world opens with the values of a mod that an old save could not hold",
    "[save][load][lua][unread_files]") {
    const auto own = saved_game();
    const auto stored = stored_by_mod();
    const auto pair = [](const std::string& key, const std::string& value) {
        return R"({"type":"string","data":")" + key + R"("},)" + value;
    };
    // The function has no type, and a table in itself was null.
    const auto old =
        R"({")" + stored.mod + R"(":{"entries":[)"
        + pair("big", R"({"type":"int","data":2147483648},)")
        + pair("speed", R"({"type":"float","data":inf},)")
        + pair("least", R"({"type":"float","data":-inf},)")
        + pair("ratio", R"({"type":"float","data":-nan},)") + pair("callback", "{},")
        + pair("self", R"({"type":"lua_table","data":null},)")
        + pair("effect", R"({"type":"userdata","kind":"Effect","data":{"eff_type":"bleed"}},)")
        + pair("gone", R"({"type":"userdata","kind":"NoSuchType","data":{"a":1}},)")
        + pair("odd", R"({"type":"userdata","kind":"no such type","data":1},)")
        + pair("wrong", R"({"type":"userdata","kind":"Point","data":"x"},)")
        + pair("list", R"({"type":"lua_table","data":{"entries":5}},)")
        + pair("later", R"({"type":"of_a_later_version","data":[1]},)")
        + pair("text", R"({"type":"string","data":"\"type\":\"float\",\"data\":inf"})") + "]}}";
    const auto path = own.file("lua_state.json");
    put(path, old);

    get_avatar().name = "playing";
    const auto told = capture_debugmsg_during(quickload);
    CHECK(get_avatar().name == "saved");
    for (const auto& part :
         {stored.mod.c_str(), "speed", "least", "ratio", "callback", "self", "effect", "gone",
          "odd", "wrong", "list"}) {
        CAPTURE(part, told);
        CHECK(told.contains(part));
    }
    // The popup names ten, and debug.log has the rest. The capture holds both.
    CHECK(told.contains("and 1 more"));
    CHECK(told.contains("later"));
    const auto storage = stored.table();
    CHECK_FALSE(storage["later"].valid());
    CHECK(storage["big"].get<int64_t>() == int64_t{1} << 31);
    CHECK(storage["text"].get<std::string>() == R"("type":"float","data":inf)");
    CHECK_FALSE(storage["speed"].valid());

    CHECK(bytes(path) == old);
    CHECK(g->save(false));
    CHECK(bytes(path + ".unreadable") == old);
    CHECK_FALSE(bytes(path).contains(R"("data":inf)"));
}

TEST_CASE(
    "damaged data of another dimension does not close the world",
    "[save][load][dimension][unread_files]") {
    const auto own = saved_game();
    put(own.file("dimension_data_elsewhere.gsav"), "[{ broken");
    get_avatar().name = "playing";
    quickload();
    CHECK(get_avatar().name == "saved");
    CHECK(g->save(false));
    CHECK(g->get_active_world()->ready_to_load());
}

namespace {

/// A small dimension of its own that the character can visit. It is gone afterwards.
struct visited_dimension {
    visited_dimension() {
        const auto target = project_to<coords::sm>(tripoint_abs_omt(80, 80, 0));
        pocket.entry_point = project_to<coords::ms>(target);
        pocket.bounds = dimension_bounds{
            .min_bound = target,
            .max_bound = target + point_rel_sm::south_east(),
            .boundary_terrain = ter_str_id("t_pd_border"),
            .boundary_overmap_terrain = oter_str_id("pd_border"),
        };
        origin = target - tripoint_rel_sm(g_half_mapsize, g_half_mapsize, 0);
    }
    visited_dimension(const visited_dimension&) = delete;
    auto operator=(const visited_dimension&) -> visited_dimension& = delete;
    ~visited_dimension() {
        if (g->get_current_dimension_id() == id) { leave(); }
        CHECK(g->delete_dimension(id));
    }
    auto enter(const std::function<void()>& door = nullptr) const -> bool {
        return g->travel_to_dimension(id, world_type_id("pocket_dimension"), pocket, origin, door);
    }
    auto leave() const -> bool {
        return g->travel_to_dimension(dimension_id(), world_type_id(), std::nullopt, home);
    }

    dimension_id id = dimension_id("unread_journey_" + get_pid_string());
    tripoint_abs_sm home = player_reality_bubble_origin();
    pocket_dimension_data pocket;
    tripoint_abs_sm origin;
};

/// Whether the player was told `text` since the last clear_messages().
auto was_told(const std::string& text) -> bool {
    return std::ranges::any_of(Messages::feed_since({}), [&](const auto& entry) {
        return entry.text.contains(text);
    });
}

} // namespace

/// The next visit can perhaps read it.
TEST_CASE(
    "a journey does not write dimension data that another program holds",
    "[save][dimension][unread_files]") {
    const auto own = saved_game();
    const auto other = visited_dimension();
    REQUIRE(other.enter());

    const auto path = own.file("dimension_data.gsav");
    REQUIRE(file_exist(path));
    const auto text = bytes(path) + "\n\n\n";
    put(path, text);
    {
        const auto holder = held_file(path);
        const auto told = capture_debugmsg_during([&] { CHECK(other.leave()); });
        CAPTURE(told);
        CHECK(told.contains("dimension_data.gsav"));
        CHECK_FALSE(told.contains("Failed to save"));
    }
    CHECK(bytes(path) == text);
    // Leaving does not write it either.
    REQUIRE(other.enter());
    CHECK(bytes(path) == text);
    CHECK_FALSE(file_exist(path + ".unreadable"));

    // A visit that reads it can.
    const auto good = std::string(R"({"region_type":"default"})");
    put(path, good);
    CHECK(other.leave());
    CHECK(bytes(path) != good);
}

/// Every visit told of the damage again, and a game that was saved there did not load.
TEST_CASE(
    "a journey repairs damaged dimension data beside a copy",
    "[save][load][dimension][unread_files]") {
    const auto is_home = GENERATE(false, true);
    CAPTURE(is_home);
    const auto own = saved_game();
    const auto other = visited_dimension();
    REQUIRE(other.enter());
    if (!is_home) { REQUIRE(other.leave()); }
    const auto arrive = [&] { return is_home ? other.leave() : other.enter(); };
    const auto depart = [&] { return is_home ? other.enter() : other.leave(); };
    const auto there = is_home ? dimension_id() : other.id;

    const auto path = own.file(dimension_data_file(there));
    REQUIRE(file_exist(path));
    const auto good = bytes(path);
    const auto damaged = std::string("[{ broken");
    put(path, damaged);
    Messages::clear_messages();
    const auto told = capture_debugmsg_during([&] { CHECK(arrive()); });
    CHECK(was_told("It is written anew"));
    CHECK(told.contains(dimension_data_file(there)));
    CHECK_FALSE(told.contains("Failed to save"));
    CHECK(bytes(path) == good);
    CHECK(bytes(path + ".unreadable") == damaged);

    CHECK(g->save(false));
    get_avatar().name = "playing";
    CHECK_FALSE(capture_debugmsg_during(quickload).contains("dimension_data"));
    CHECK(get_avatar().name == "saved");
    CHECK(g->get_current_dimension_id() == there);
    // The next visit has nothing to tell, and makes no second copy.
    CHECK_FALSE(
        capture_debugmsg_during([&] {
            CHECK(depart());
            CHECK(arrive());
        }).contains("dimension_data"));
    CHECK(bytes(path + ".unreadable") == damaged);
    CHECK_FALSE(file_exist(path + ".unreadable.2"));
}

/// The player can still leave and save, and a later visit repairs it.
TEST_CASE(
    "damaged dimension data stays as long as it cannot be copied",
    "[save][dimension][unread_files]") {
    const auto own = saved_game();
    const auto other = visited_dimension();
    REQUIRE(other.enter());
    REQUIRE(other.leave());
    const auto path = own.file(dimension_data_file(other.id));
    const auto good = bytes(path);
    const auto damaged = std::string("[{ broken");
    const auto copy = path + ".unreadable";
    put(path, damaged);
    // The server has to compare with an earlier copy, and cannot.
    put(copy, "earlier");
    {
        const auto holder = held_file(copy);
        for (auto visit = 0; visit < 2; ++visit) {
            CAPTURE(visit);
            Messages::clear_messages();
            const auto told = capture_debugmsg_during([&] { CHECK(other.enter()); });
            CHECK_FALSE(told.contains("Failed to save"));
            CHECK(was_told("is still damaged"));
            CHECK(was_told("will not open until this file is moved away:  " + path));
            CHECK_FALSE(was_told("It is written anew"));
            CHECK(g->save(false));
            CHECK(other.leave());
            CHECK(bytes(path) == damaged);
        }
    }
    Messages::clear_messages();
    capture_debugmsg_during([&] { CHECK(other.enter()); });
    CHECK(was_told("It is written anew"));
    CHECK(bytes(path) == good);
    CHECK(bytes(copy) == "earlier");
    CHECK(bytes(copy + ".2") == damaged);
}

TEST_CASE(
    "a refused visit leaves damaged dimension data alone", "[save][dimension][unread_files]") {
    const auto own = saved_game();
    const auto other = visited_dimension();
    REQUIRE(other.enter());
    REQUIRE(other.leave());
    const auto path = own.file(dimension_data_file(other.id));
    const auto damaged = std::string("[{ broken");
    put(path, damaged);
    Messages::clear_messages();
    capture_debugmsg_during([&] {
        CHECK_FALSE(other.enter(dimension_preload{.place = [] { return false; }}));
    });
    CHECK(g->get_current_dimension_id() == dimension_id());
    CHECK_FALSE(was_told("The data of this dimension"));
    CHECK(g->save(false));
    CHECK(bytes(path) == damaged);
    CHECK_FALSE(file_exist(path + ".unreadable"));
}

/// Its load is still running.
TEST_CASE("a save of a script in a load shows no popup", "[save][load][lua][unread_files]") {
    const auto own = saved_game();
    auto hooks = stored_by_mod::lua()["game"]["hooks"].get<sol::table>();
    const auto before = hooks["on_game_load"].get<sol::object>();
    const auto cleanup = on_out_of_scope([&] { hooks["on_game_load"] = before; });
    auto runs = 0;
    auto shown = std::string{};
    auto hook = stored_by_mod::lua().create_table();
    hook[1] = [&](sol::table /*params*/) {
        ++runs;
        shown = popups_of([] { CHECK_FALSE(g->save(false)); });
    };
    hooks["on_game_load"] = hook;
    open_again();
    CHECK(runs == 1);
    CHECK_FALSE(shown.contains("Thegameisnotsaved"));
    CHECK(g->save(false));
}

TEST_CASE("a start with a world tells which file stops it", "[save][load][unread_files]") {
    clear_all_state();
    REQUIRE(g->save(false));
    const auto world = g->get_active_world()->info->world_name;
    const auto path = g->get_active_world()->info->folder_path() + "/dimension_data_held.gsav";
    put(path, "{}");
    const auto cleanup = on_out_of_scope([&] {
        fs::remove(path);
        g->get_active_world()->allow_saves();
        clear_all_state();
    });
    // Without a world the options of the data are 0, such as the most stamina. Only the data would
    // bring them back.
    const auto data_options = restore_on_out_of_scope(get_options().external_overrides);
    const auto holder = held_file(path);
    const auto start = [&] {
        // It has no world open, and lists them anew.
        world_generator->set_active_world(nullptr);
        CHECK_FALSE(g->load(world));
    };
    CHECK(popups_of(start).contains("dimension_data_held.gsav"));
}

/// A new character can have the name of one that could not be loaded.
TEST_CASE("a save replaces what it could not read only beside a copy", "[save][unread_files]") {
    const auto name = GENERATE(as<std::string>{}, ".sav", ".zones.json", "uistate.json");
    CAPTURE(name);
    // The menu of the zones writes them, and a save of the game leaves their file alone.
    const auto save = [&] {
        return name == ".zones.json" ? zone_manager::get_manager().save_zones() : g->save(false);
    };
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
        CHECK_FALSE(save());
    }
    CHECK(bytes(path) == old);
    CHECK(save());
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

namespace {

/// Counts how often a save reads a Tripoint back, which makes a new one first.
struct counted_tripoints {
    counted_tripoints() {
        auto& lua = stored_by_mod::lua();
        before = lua["Tripoint"].get<sol::object>();
        const auto make = before.as<sol::table>()["new"].get<sol::protected_function>();
        lua["Tripoint"] = lua.create_table_with("new", [this, make]() -> sol::object {
            ++made;
            return make().get<sol::object>();
        });
    }
    counted_tripoints(const counted_tripoints&) = delete;
    auto operator=(const counted_tripoints&) -> counted_tripoints& = delete;
    ~counted_tripoints() { stored_by_mod::lua()["Tripoint"] = before; }

    int made = 0;
    sol::object before;
};

auto store_tripoints(const stored_by_mod& stored, const int count) -> void {
    auto storage = stored.table();
    for (auto i = 1; i <= count; ++i) { storage[i] = tripoint(i, 0, 0); }
}

} // namespace

/// Each save had to read them all back again.
TEST_CASE("a save knows more than 50,000 objects of the last one", "[save][lua][unread_files]") {
    const auto own = saved_game();
    const auto stored = stored_by_mod();
    constexpr auto count = 50'001;
    store_tripoints(stored, count);
    const auto counted = counted_tripoints();
    CHECK(g->save(false));
    CHECK(counted.made == count);
    CHECK(g->save(false));
    CHECK(counted.made == count);
}

/// Run it by name.
TEST_CASE("the time of a save with 10,000 objects of a mod", "[.][lua_save_time]") {
    const auto own = saved_game();
    const auto stored = stored_by_mod();
    const auto time_of_save = [] {
        const auto start = std::chrono::steady_clock::now();
        CHECK(g->save(false));
        return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    };
    const auto without = time_of_save();
    store_tripoints(stored, 10'000);
    const auto first = time_of_save();
    const auto second = time_of_save();
    WARN("without: " << without << " s, first: " << first << " s, second: " << second << " s");
}

namespace {

/// Every plain file of the world, so that a new one cannot be forgotten.
auto files_of(const saved_game& own) -> std::vector<fs::path> {
    auto files = std::vector<fs::path>{};
    for (const auto& entry : fs::recursive_directory_iterator(own.place.info.folder_path())) {
        const auto name = entry.path().filename().string();
        // exp-server checks and repairs the databases itself.
        if (entry.is_regular_file() && !name.contains(".sqlite3") && entry.file_size() > 0) {
            files.push_back(entry.path());
        }
    }
    return files;
}

auto has_copy(const fs::path& path, const std::string& text) -> bool {
    return std::ranges::
        any_of(fs::directory_iterator(path.parent_path()), [&](const fs::directory_entry& entry) {
            return entry.path().string().starts_with(path.string() + ".unreadable")
                && bytes(entry.path().string()) == text;
        });
}

} // namespace

/// The zones were lost without a word. Such a file stops the load, or a save keeps a copy of it.
TEST_CASE(
    "no damaged file of a world is replaced without a word and a copy",
    "[save][load][unread_files]") {
    const auto own = saved_game();
    const auto diary = base64_encode(get_avatar().get_save_id() + "_diary") + ".json";
    put(own.file(diary),
        R"({"owner":"saved","pages":[{"text":"one","turn":1},{"text":"two","turn":2}]})");
    quickload();
    for (const auto* const line : {"The first line.", "A second line, which is longer."}) {
        records::remember_text(line, line);
    }
    const auto save = [] { return g->save(false) && zone_manager::get_manager().save_zones(); };
    REQUIRE(save());
    const auto log = bytes(own.file(".log"));
    REQUIRE(log.contains("A second line"));
    REQUIRE(bytes(own.file(diary)).contains("two"));
    const auto files = files_of(own);
    // Some of those that the game writes for each character and each world.
    for (const auto* const name :
         {".sav", ".zones.json", ".apu.json", ".ano.json", ".sfm.json", "uistate.json",
          "master.gsav", "lua_state.json", ".log", ".log.jsonl", diary.c_str()}) {
        CAPTURE(name);
        REQUIRE(
            std::ranges::contains(files, fs::path(own.file(name)).filename(), [](const auto& path) {
                return path.filename();
            }));
    }
    auto& you = get_avatar();
    for (const auto* const form : {"cut off", "another form", "empty"}) {
        auto good = std::map<fs::path, std::string>{};
        auto damaged = std::map<fs::path, std::string>{};
        for (const auto& path : files) {
            CAPTURE(form, path.filename().string());
            const auto text = bytes(path.string());
            const auto is_text = form == std::string("another form");
            // Only a start reads it. A quickload has the artifacts already, and saves them whole.
            if (is_text && path.filename() == "artifacts.gsav") { continue; }
            // The .log has no form that can be wrong. The case below damages it. The .log.jsonl can
            // have a text as a line.
            if (path == own.file(".log") || (is_text && path == own.file(".log.jsonl"))) {
                continue;
            }
            const auto bad =
                is_text ? std::string(R"("text")")
                : form == std::string("empty")
                    ? std::string{}
                    : text.substr(0, text.size() / 2);
            put(path.string(), bad);
            you.name = "playing";
            auto is_ready = false;
            auto shown = popups_of([&] {
                is_ready = g->get_active_world()->ready_to_load(you.get_save_id());
            });
            const auto name = path.filename().string();
            if (is_ready && is_text && (name.ends_with(".gsav") || name == "lua_state.json")) {
                // Only the load itself can tell that these are not what they should be.
                capture_debugmsg_during([&] { shown = popups_of(quickload); });
                // One that is refused at its end has read the character already.
                is_ready = you.name == "saved" && !shown.contains("Thegameisnotloaded");
                g->clear_failed_load_save_block();
            }
            if (is_ready) {
                good.emplace(path, text);
                damaged.emplace(path, bad);
                continue;
            }
            CHECK(shown.contains(name));
            CHECK(bytes(path.string()) == bad);
            put(path.string(), text);
        }
        // The others in one go, because a load takes long.
        you.name = "playing";
        auto shown = std::string{};
        const auto told = capture_debugmsg_during([&] { shown = popups_of(quickload); });
        CHECK(you.name == "saved");
        CHECK_FALSE(shown.contains("Thegameisnotloaded"));
        CHECK(save());
        for (const auto& [path, bad] : damaged) {
            CAPTURE(form, path.filename().string(), told, shown);
            if (bytes(path.string()) != bad) {
                const auto name = path.filename().string();
                // The .log has the lines of an empty .log.jsonl.
                const auto is_whole =
                    bad.empty() && name.ends_with(".log.jsonl") && bytes(own.file(".log")) == log;
                CHECK((is_whole || told.contains(name) || shown.contains(name)));
                // An empty file has nothing to keep.
                CHECK((bad.empty() || has_copy(path, bad)));
            }
            put(path.string(), good.at(path));
        }
        g->get_active_world()->reopen();
        REQUIRE(g->load(save_t::from_save_id(you.get_save_id())));
    }
}

/// Both files of the memorial log have the same lines.
TEST_CASE("a damaged memorial log is made again from its lines", "[save][load][unread_files]") {
    const auto own = saved_game();
    for (const auto* const line : {"The first line.", "A second line, which is longer."}) {
        records::remember_text(line, line);
    }
    REQUIRE(g->save(false));
    const auto path = own.file(".log");
    const auto log = bytes(path);
    REQUIRE(log.contains("A second line"));
    for (const auto& bad : {log.substr(0, log.size() / 2), std::string{}, std::string("junk")}) {
        CAPTURE(bad);
        put(path, bad);
        CHECK(capture_debugmsg_during(quickload).empty());
        CHECK(g->save(false));
        CHECK(bytes(path) == log);
    }
}

/// The types are checked after the load, which the damage ended before.
TEST_CASE("the zones before the damage are loaded and checked", "[save][load][unread_files]") {
    const auto own = saved_game();
    auto& zones = zone_manager::get_manager();
    const auto cleanup = on_out_of_scope([] { zone_manager::reset_manager(); });
    zone_manager::reset_manager();
    const auto at = tripoint_abs_ms(1, 2, 0);
    const auto type = zone_type_id("NO_AUTO_PICKUP");
    zones.add("first", type, faction_id("your_followers"), false, true, at, at);
    REQUIRE(zones.save_zones());
    const auto path = own.file(".zones.json");
    const auto list = bytes(path);
    const auto good = list.substr(1, list.rfind(']') - 1);
    auto unknown = good;
    unknown.replace(unknown.find(type.str()), type.str().size(), "GONE_TYPE");
    const auto damaged = "[" + good + "," + unknown + "," + good.substr(0, good.size() / 2);
    put(path, damaged);

    const auto told = capture_debugmsg_during([&] { zones.load_zones(); });
    CAPTURE(told);
    CHECK(zones.size() == 1);
    CHECK(zones.has(type, at));
    CHECK(told.contains("GONE_TYPE"));
    CHECK(told.contains(fs::path(path).filename().string()));
    CHECK(told.contains("Zones that came after the damage may be missing"));
    CHECK(zones.save_zones());
    CHECK(bytes(path + ".unreadable") == damaged);
    CHECK(capture_debugmsg_during([&] { zones.load_zones(); }).empty());
}

/// Every new world. What the game had in memory was saved into it.
TEST_CASE("a load without lists of the player has empty ones", "[save][load][unread_files]") {
    const auto own = saved_game();
    const auto state = restore_on_out_of_scope<uistatedata>(uistate);
    auto& notes = get_auto_notes_settings();
    const auto notes_before = restore_on_out_of_scope<auto_notes::auto_note_settings>(notes);
    const auto seen = string_id<map_extra>("mx_minefield");
    uistate.favorite_recipes = {recipe_id("water_clean")};
    notes.set_discovered(seen);
    for (const auto* const name : {"uistate.json", ".ano.json"}) {
        REQUIRE(fs::remove(own.file(name)));
    }
    quickload();
    CHECK(uistate.favorite_recipes.empty());
    CHECK_FALSE(notes.was_discovered(seen));
}

/// The file has only a part of the state.
TEST_CASE("the last ammo stays in its world", "[save][load][unread_files]") {
    const auto state = restore_on_out_of_scope<uistatedata>(uistate);
    const auto filters = item_filters();
    const auto own = saved_game();
    open_again();
    const auto kind = ammotype("9mm");
    uistate.lastreload[kind] = itype_id("9mm");
    uistate.construction_filter = "wall";
    filters.set("rock");
    // It is in the file, which has none.
    uistate.favorite_recipes = {recipe_id("water_clean")};
    quickload();
    CHECK(uistate.lastreload[kind] == itype_id("9mm"));
    CHECK(uistate.construction_filter == "wall");
    CHECK(filters.all_are("rock"));
    CHECK(uistate.favorite_recipes.empty());

    const auto other = saved_game();
    open_again();
    CHECK(uistate.lastreload.empty());
    CHECK(uistate.construction_filter.empty());
    CHECK(filters.all_are(""));
}

/// A deleted world and a new one can have the same name. The new one has no such file.
TEST_CASE("a world without lists takes none of its name", "[save][load][unread_files]") {
    const auto state = restore_on_out_of_scope<uistatedata>(uistate);
    const auto filters = item_filters();
    const auto own = saved_game();
    open_again();
    const auto kind = ammotype("9mm");
    uistate.favorite_recipes = {recipe_id("water_clean")};
    uistate.lastreload[kind] = itype_id("9mm");
    filters.set("rock");
    REQUIRE(fs::remove(own.file("uistate.json")));
    quickload();
    CHECK(uistate.favorite_recipes.empty());
    CHECK(uistate.lastreload.empty());
    CHECK(filters.all_are(""));
}

/// The load of the other world stops before the lists of the first one are dropped.
TEST_CASE("a failed load leaves the lists of the world before", "[save][load][unread_files]") {
    const auto state = restore_on_out_of_scope<uistatedata>(uistate);
    const auto filters = item_filters();
    const auto favorites = std::set{recipe_id("water_clean")};
    const auto kind = ammotype("9mm");
    const auto first = saved_game();
    open_again();
    uistate.favorite_recipes = favorites;
    REQUIRE(g->save(false));
    uistate.lastreload[kind] = itype_id("9mm");
    filters.set("rock");
    {
        const auto second = saved_game();
        const auto save = save_t::from_save_id(get_avatar().get_save_id());
        g->get_active_world()->reopen();
        const auto holder = held_file(second.file(".sav"));
        capture_debugmsg_during([&] { CHECK_FALSE(g->load(save)); });
    }
    open_again();
    CHECK(uistate.favorite_recipes == favorites);
    CHECK(uistate.lastreload[kind] == itype_id("9mm"));
    CHECK(filters.all_are("rock"));
}

#if defined(__unix__) || defined(__APPLE__)
/// Stands between the game and exp-server. It refuses the requests of one kind and passes on the
/// others, because a load needs a server that has the world.
class refusing_server {
public:
    explicit refusing_server(std::string method): method_(std::move(method)) {
        listener_ = socket(AF_INET, SOCK_STREAM, 0);
        auto address = loopback(0);
        auto size = socklen_t{sizeof(address)};
        REQUIRE(bind(listener_, reinterpret_cast<const sockaddr*>(&address), size) == 0);
        REQUIRE(listen(listener_, 8) == 0);
        REQUIRE(getsockname(listener_, reinterpret_cast<sockaddr*>(&address), &size) == 0);
        auto between = calculation::configured_server();
        REQUIRE(between.port != 0);
        between.port = ntohs(address.sin_port);
        calculation::use_server(between);
        accepting_ = std::jthread([this](const std::stop_token& stop) {
            auto connections = std::vector<std::jthread>{};
            while (!stop.stop_requested()) {
                if (!has_input(listener_)) { continue; }
                const auto engine = accept(listener_, nullptr, nullptr);
                connections.emplace_back([this, engine](const std::stop_token& ends) {
                    pass_on(engine, ends);
                });
            }
        });
    }
    refusing_server(const refusing_server&) = delete;
    auto operator=(const refusing_server&) -> refusing_server& = delete;
    ~refusing_server() {
        calculation::use_server(calculation::configured_server());
        accepting_.request_stop();
        accepting_.join();
        close(listener_);
    }

    std::atomic<int> refused = 0;

private:
    static auto loopback(int port) -> sockaddr_in {
        auto address = sockaddr_in{};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        address.sin_port = htons(port);
        return address;
    }
    static auto has_input(int handle) -> bool {
        auto ready = pollfd{.fd = handle, .events = POLLIN, .revents = 0};
        return poll(&ready, 1, 5) > 0;
    }
    static auto send_whole(int to, std::string_view bytes) -> void {
        while (!bytes.empty()) {
#    if defined(MSG_NOSIGNAL)
            const auto sent = send(to, bytes.data(), bytes.size(), MSG_NOSIGNAL);
#    else
            const auto sent = send(to, bytes.data(), bytes.size(), 0);
#    endif
            if (sent <= 0) { return; }
            bytes.remove_prefix(sent);
        }
    }
    static auto receive(int from, std::string& into) -> bool {
        auto buffer = std::array<char, 16384>{};
        const auto count = recv(from, buffer.data(), buffer.size(), 0);
        if (count > 0) { into.append(buffer.data(), count); }
        return count > 0;
    }

    auto refuses(const nlohmann::json& request) const -> bool {
        if (request.value("method", std::string{}) != method_) { return false; }
        // Of the files, only the one of the lists, which the load asks about in its middle.
        return method_ != "world.exists"
            || request.at("params").at("name").value("path", "") == "uistate.json";
    }

    auto pass_on(int engine, const std::stop_token& stop) -> void {
        const auto server = socket(AF_INET, SOCK_STREAM, 0);
        const auto closes = on_out_of_scope([=] {
            close(engine);
            close(server);
        });
        const auto address = loopback(calculation::configured_server().port);
        if (connect(server, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) != 0) {
            return;
        }
        auto asked = std::string{};
        while (!stop.stop_requested()) {
            // Both ends at once, so that nothing waits for the other one.
            auto ready = std::array{
                pollfd{.fd = server, .events = POLLIN, .revents = 0},
                pollfd{.fd = engine, .events = POLLIN, .revents = 0}};
            if (poll(ready.data(), ready.size(), 20) <= 0) { continue; }
            if (ready[0].revents != 0) {
                auto answer = std::string{};
                if (!receive(server, answer)) { return; }
                send_whole(engine, answer);
            }
            if (ready[1].revents == 0) { continue; }
            if (!receive(engine, asked)) { return; }
            // A request is one line, and then the document if it carries one.
            for (auto end = asked.find('\n'); end != std::string::npos; end = asked.find('\n')) {
                const auto request = nlohmann::json::parse(asked.substr(0, end));
                const auto size = end + 1 + request.value("bytes", size_t{0});
                if (asked.size() < size) { break; }
                if (refuses(request)) {
                    ++refused;
                    // world::file_exist takes every other error for a file that is there.
                    const auto code = method_ == "world.exists" ? -32002 : -32000;
                    const auto reply = nlohmann::json{
                        {"jsonrpc", "2.0"},
                        {"id", request.at("id")},
                        {"error", {{"code", code}, {"message", "the test refuses"}}}};
                    send_whole(engine, reply.dump() + "\n");
                } else {
                    send_whole(server, std::string_view(asked).substr(0, size));
                }
                asked.erase(0, size);
            }
        }
    }

    std::string method_;
    int listener_ = -1;
    std::jthread accepting_;
};

auto save_is_refused() -> void {
    CHECK(popups_of([] { CHECK_FALSE(g->save(false)); }).contains("Thegameisnotsaved"));
}

auto quickload_is_refused(const std::string& method) -> void {
    const auto own = saved_game();
    // Only a load of the world that was loaded before asks for the file of the lists.
    quickload();
    {
        const auto server = refusing_server(method);
        CHECK(popups_of(quickload).contains("thetestrefuses"));
        CHECK(server.refused == 1);
        save_is_refused();
    }
    quickload();
    CHECK(g->save(false));
}

auto menu_load_is_refused(const std::string& method) -> void {
    auto own = saved_game();
    const auto name = own.place.info.world_name;
    const auto character = get_avatar().get_save_id();
    // Only a load of the world that was loaded before asks for the file of the lists.
    quickload();
    // The menu takes a world by its name from those of the player.
    auto* const listed = (world_generator.get()->*native_member(list_world_member{}))(
        std::make_unique<WORLDINFO>(own.place.info));
    REQUIRE(listed != nullptr);
    const auto unlists = on_out_of_scope([&] {
        world_generator->delete_world(name, true);
        world_generator->set_active_world(&own.place.info);
    });
    const auto saves = listed->world_saves;
    const auto found = std::ranges::find_if(saves, [&](const save_t& save) {
        return save.decoded_name() == character;
    });
    REQUIRE(found != saves.end());
    const auto row = "entry:" + std::to_string(std::ranges::distance(saves.begin(), found));
    // The menu keeps the last world and character in a file.
    const auto writes = on_out_of_scope([] { world_generator->save_last_world_info(); });
    const auto last_world = restore_on_out_of_scope<std::string>(world_generator->last_world_name);
    const auto last_character = restore_on_out_of_scope<std::string>(
        world_generator->last_character_name);
    auto loaded = false;
    auto popups = std::string{};
    const auto load = [&] {
        const auto guard = screen_guard{};
        auto menu = main_menu{};
        auto chosen = false;
        popups.clear();
        const auto told = capture_debugmsg_during([&] {
            open_stack([&] { loaded = (menu.*native_member(refused_menu_load_member{}))(name); },
                       [&](const snapshot_t& snapshot, const ec::screen_view&) {
                           // The list of characters comes first, and any screen after it is a
                           // popup.
                           if (!std::exchange(chosen, true)) { return choose(snapshot, row); }
                           popups += top_json().dump();
                           return input_event(' ', input_event_t::keyboard);
                       });
        });
        popups = squeezed(std::move(popups));
        return told;
    };
    {
        const auto server = refusing_server(method);
        const auto told = load();
        if (method == "world.exists") {
            CHECK(popups.contains("openinanotherrunninggame"));
        } else {
            CHECK(told.contains("the test refuses"));
        }
        CHECK_FALSE(loaded);
        CHECK(server.refused == 1);
        // The menu leaves no world, and the game of the one that failed stays blocked.
        CHECK(world_generator->active_world == nullptr);
        CHECK_FALSE(g->save(false));
        world_generator->set_active_world(listed);
        save_is_refused();
    }
    CHECK(load().empty());
    REQUIRE(loaded);
    quickload();
    CHECK(g->save(false));
}

TEST_CASE("a quickload that cannot ask for the lists tells why", "[save][load][unread_files]") {
    quickload_is_refused("world.exists");
}

TEST_CASE("a quickload that cannot allow saves tells why", "[save][load][unread_files]") {
    quickload_is_refused("world.loaded");
}

TEST_CASE("a menu load that cannot ask for the lists tells why", "[save][load][unread_files]") {
    menu_load_is_refused("world.exists");
}

TEST_CASE("a menu load that cannot allow saves tells why", "[save][load][unread_files]") {
    menu_load_is_refused("world.loaded");
}
#endif
