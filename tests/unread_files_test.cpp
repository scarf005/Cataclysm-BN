#include "auto_pickup.h"
#include "cata_utility.h"
#include "catch/catch.hpp"
#include "color.h"
#include "debug.h"
#include "distraction_manager.h"
#include "filesystem.h"
#include "fstream_utils.h"
#include "input.h"
#include "json.h"
#include "mod_manager.h"
#include "options.h"
#include "panels.h"
#include "preload_config.h"
#include "safemode_ui.h"
#include "utils/path_info.h"
#include "utils/unread_files.h"
#include "worldfactory.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace {

namespace fs = std::filesystem;

/// A file of the player, with what the game reads and writes it with.
struct file_kind {
    std::string name;
    std::string path;
    std::function<void()> load;
    std::function<void()> save;
};

// Not write_to_file(), which follows the rule that is tested here.
auto put(const std::string& path, const std::string& text) -> void {
    auto out = std::ofstream(path, std::ios::binary | std::ios::trunc);
    out << text;
    REQUIRE(out.good());
}

auto bytes(const std::string& path) -> std::optional<std::string> {
    auto in = std::ifstream(path, std::ios::binary);
    if (!in) { return std::nullopt; }
    return std::string(std::istreambuf_iterator<char>(in), {});
}

/// As a file that another program holds.
auto lock(const std::string& path) -> void {
    fs::permissions(path, fs::perms::none);
    INFO("This test cannot run as root, who can read every file.");
    REQUIRE_FALSE(std::ifstream(path).good());
}

auto unlock(const std::string& path) -> void {
    fs::permissions(path, fs::perms::owner_read | fs::perms::owner_write);
}

/// Put the file back as it was, and read it again.
struct file_as_it_was {
    const file_kind& kind;
    std::optional<std::string> before = bytes(kind.path);

    explicit file_as_it_was(const file_kind& kind): kind(kind) {}
    file_as_it_was(const file_as_it_was&) = delete;
    auto operator=(const file_as_it_was&) -> file_as_it_was& = delete;
    ~file_as_it_was() {
        auto error = std::error_code{};
        fs::remove(kind.path, error);
        for (const auto* const number : {"", ".2", ".3"}) {
            fs::remove(kind.path + ".unreadable" + number, error);
        }
        if (before) { std::ofstream(kind.path, std::ios::binary) << *before; }
        forget_unread_file(kind.path);
        kind.load();
    }
};

/// The player reaches it with the menu of the sidebar, and it is private.
struct save_panels_member {
    using type = bool (panel_manager::*)();
    friend auto native_member(save_panels_member) -> type;
};
template <typename Tag, typename Tag::type Member> struct native_test_member {
    friend auto native_member(Tag /*tag*/) -> typename Tag::type { return Member; }
};
template struct native_test_member<save_panels_member, &panel_manager::save>;

/// The start of the game calls it, and it is private.
struct load_last_world_member {
    using type = void (worldfactory::*)();
    friend auto native_member(load_last_world_member) -> type;
};
template struct native_test_member<load_last_world_member, &worldfactory::load_last_world_info>;

/// The player reaches it with the menu of the keys, and it is private.
struct add_key_member {
    using type =
        void (input_manager::*)(const std::string&, const std::string&, const input_event&);
    friend auto native_member(add_key_member) -> type;
};
template struct native_test_member<add_key_member, &input_manager::add_input_for_action>;

/// A file of the config folder that has no public save of its own.
auto rewrite(const std::string& path) -> void {
    write_to_file(path, [](std::ostream& out) { out << "[]"; }, "");
}

auto file_kinds() -> std::vector<file_kind> {
    return {
        {"options", PATH_INFO::options(), [] { get_options().load(); },
         [] { get_options().save(); }},
        {"auto pickup", PATH_INFO::autopickup(), [] { get_auto_pickup().load_global(); },
         [] { get_auto_pickup().save_global(); }},
        {"safe mode", PATH_INFO::safemode(), [] { get_safemode().load_global(); },
         [] { get_safemode().save_global(); }},
        {"distractions", PATH_INFO::distraction(), [] { get_distraction_manager().load(); },
         [] { get_distraction_manager().save(); }},
        {"keybindings", PATH_INFO::user_keybindings(), [] { inp_mngr.init(); },
         [] { inp_mngr.save(); }},
        {"colours", PATH_INFO::custom_colors(), [] { get_all_colors().load_custom(); },
         [] { rewrite(PATH_INFO::custom_colors()); }},
        {"last world", PATH_INFO::lastworld(),
         [] { (world_generator.get()->*native_member(load_last_world_member{}))(); },
         [] { world_generator->save_last_world_info(); }},
        {"default mods", PATH_INFO::mods_user_default(),
         [] { mod_management::load_mod_list(PATH_INFO::mods_user_default()); },
         [] { mod_management::save_mod_list({mod_id("bn")}, PATH_INFO::mods_user_default()); }},
        {"preload", PATH_INFO::preload(), [] { preload_config::load(); },
         [] { preload_config::save(); }},
        {"panels", PATH_INFO::panel_options(), [] { panel_manager::get_manager().init(); },
         [] { (panel_manager::get_manager().*native_member(save_panels_member{}))(); }},
    };
}

} // namespace

TEST_CASE("settings that cannot be used are not lost", "[save][unread_files]") {
    for (const auto& kind : file_kinds()) {
        CAPTURE(kind.name);
        const auto& path = kind.path;
        const auto copy = path + ".unreadable";
        const auto restore = file_as_it_was(kind);

        // Absent: nothing to keep, so it is written.
        fs::remove(path);
        kind.load();
        kind.save();
        const auto written = bytes(path);
        REQUIRE(written);

        // Held by another program: it stays for as long as that has it.
        const auto held = *written + "\n\n\n";
        put(path, held);
        lock(path);
        CHECK(capture_debugmsg_during([&] { kind.load(); }).contains(path));
        kind.save();
        unlock(path);
        CHECK(bytes(path) == held);
        CHECK_FALSE(file_exist(copy));
        // The game still has not read it, so a copy stays beside what replaces it.
        kind.save();
        CHECK(bytes(path) != held);
        CHECK(bytes(copy) == held);

        // Free again before a second look: it is as if nothing had happened.
        fs::remove(copy);
        put(path, held);
        lock(path);
        capture_debugmsg_during([&] { kind.load(); });
        unlock(path);
        kind.load();
        kind.save();
        CHECK_FALSE(file_exist(copy));

        // Deleted since.
        lock(path);
        capture_debugmsg_during([&] { kind.load(); });
        fs::remove(path);
        kind.save();
        CHECK(bytes(path));
        CHECK_FALSE(file_exist(copy));

        // Cut off, twice, and JSON of another form. The first copy stays.
        for (const auto& [text, kept] :
             {std::pair("[{ first", copy), std::pair("[{ second", copy + ".2"),
              std::pair("\"text\"", copy + ".3")}) {
            put(path, text);
            CHECK(capture_debugmsg_during([&] { kind.load(); }).contains(path));
            kind.save();
            CHECK(bytes(path) != text);
            CHECK(bytes(kept) == text);
        }
        CHECK(bytes(copy) == "[{ first");

        // An empty file has nothing to keep.
        fs::remove(copy);
        put(path, "");
        capture_debugmsg_during([&] { kind.load(); });
        kind.save();
        CHECK(bytes(path) != "");
        CHECK_FALSE(file_exist(copy));
    }
}

namespace {

auto fight_keys() -> std::vector<int> {
    auto keys = std::vector<int>{};
    for (const auto& event : inp_mngr.get_input_for_action("autoattack", "DEFAULTMODE")) {
        keys.push_back(event.get_first_input());
    }
    return keys;
}

auto add_fight_key(const char key) -> void {
    const auto event = input_event(key, input_event_t::keyboard);
    (inp_mngr.*native_member(add_key_member{}))("autoattack", "DEFAULTMODE", event);
}

} // namespace

/// Such a file stopped the start of the game.
TEST_CASE("damaged keybindings leave the default keys", "[save][keybindings][unread_files]") {
    const auto keys = file_kind{
        "keybindings", PATH_INFO::user_keybindings(), [] { inp_mngr.init(); },
        [] { inp_mngr.save(); }};
    const auto& path = keys.path;
    const auto copy = path + ".unreadable";
    const auto first =
        std::string(R"([{"id":"autoattack","category":"DEFAULTMODE","bindings":[)")
        + R"({"input_method":"keyboard","key":"z"}]},)";
    // Cut off after a key that the player had changed, and JSON that has no keys.
    const auto damaged = GENERATE_COPY(
        first + R"({"id":"LE)", first + R"({"bindings":[]}])", std::string("{}"),
        std::string("[1]"));
    const auto can_copy = GENERATE(true, false);
    CAPTURE(damaged, can_copy);
    const auto restore = file_as_it_was(keys);
    fs::remove(path);
    keys.load();
    const auto tab = std::vector{inp_mngr.get_keycode("TAB")};
    REQUIRE(fight_keys() == tab);

    const auto folder = fs::path(path).parent_path();
    const auto open_folder = on_out_of_scope([&] {
        fs::permissions(folder, fs::perms::owner_all);
    });
    put(path, damaged);
    if (!can_copy) { fs::permissions(folder, fs::perms::owner_read | fs::perms::owner_exec); }
    const auto told = capture_debugmsg_during([&] { keys.load(); });
    CAPTURE(told);
    CHECK(told.contains(path));
    CHECK(told.contains(copy) == can_copy);
    CHECK(fight_keys() == tab);
    if (can_copy) {
        CHECK(bytes(copy) == damaged);
        CHECK_FALSE(bytes(path));
        // The next start has nothing to tell.
        CHECK(capture_debugmsg_during([&] { keys.load(); }).empty());
        add_fight_key('q');
        keys.save();
    } else {
        add_fight_key('q');
        keys.save();
        CHECK(bytes(path) == damaged);
        CHECK_FALSE(bytes(copy));
        fs::permissions(folder, fs::perms::owner_all);
        keys.save();
        CHECK(bytes(copy) == damaged);
    }
    CHECK(capture_debugmsg_during([&] { keys.load(); }).empty());
    CHECK(fight_keys() == std::vector{tab.front(), static_cast<int>('q')});
    CHECK(bytes(copy) == damaged);
    CHECK_FALSE(bytes(copy + ".2"));
}

/// As after a power cut. The message came at each start and told of a copy that was never made.
TEST_CASE("an empty file of keys is as good as none", "[save][keybindings][unread_files]") {
    const auto keys = file_kind{
        "keybindings", PATH_INFO::user_keybindings(), [] { inp_mngr.init(); },
        [] { inp_mngr.save(); }};
    const auto restore = file_as_it_was(keys);
    put(keys.path, "");
    CHECK(capture_debugmsg_during([&] { keys.load(); }).empty());
    CHECK(fight_keys() == std::vector{inp_mngr.get_keycode("TAB")});
    CHECK_FALSE(is_unread_file(keys.path));
    add_fight_key('q');
    keys.save();
    CHECK(bytes(keys.path)->contains("autoattack"));
    CHECK_FALSE(bytes(keys.path + ".unreadable"));
}

TEST_CASE("a reader of JSON has to read to the end", "[json][unread_files]") {
    using reader = std::function<void(JsonIn&)>;
    const auto whole_list = reader([](JsonIn& json) {
        json.start_array();
        while (!json.end_array()) { json.skip_value(); }
    });
    const auto first_only = reader([](JsonIn& json) {
        json.start_array();
        json.get_int();
    });
    const auto object = reader([](JsonIn& json) { json.get_object().allow_omitted_members(); });
    const auto nothing = reader([](JsonIn&) {});
    struct sample {
        std::string text;
        reader read;
        bool is_whole;
    };
    for (
        const auto& [text, read, is_whole] : std::vector<sample>{
            {"[1,2]", whole_list, true},
            {" [ 1 , 2 ] \r\n\t\n", whole_list, true},
            {"/* a */ [ 1, // b\n 2 /* c */ ] // d\n", whole_list, true},
            {R"({"a":1})", object, true},
            {"{\"a\":1}\n\n", object, true},
            // It knows the length of its list.
            {"[1]", first_only, true},
            {"[ 1 \n ]\n", first_only, true},
            {"[1,2]", first_only, false},
            {"[1]", nothing, false},
            {R"("text")", nothing, false},
            {R"({"a":1})", nothing, false},
            {"[1", first_only, false},
            {"[1,", first_only, false},
            {"[1,[2]", first_only, false},
            {"", nothing, false},
            {" \n", nothing, false},
            {"[1,2] junk", whole_list, false}}) {
        CAPTURE(text);
        auto in = std::istringstream(text);
        auto json = JsonIn(in, "sample.json");
        const auto load = [&] {
            read(json);
            check_read_to_end(in, "sample.json");
        };
        if (is_whole) {
            CHECK_NOTHROW(load());
        } else {
            CHECK_THROWS_AS(load(), JsonError);
        }
    }
}

/// exp-server shows the last eight lines that are not empty. The error quotes the lines around it.
TEST_CASE("the end of the reason names the damaged files", "[unread_files]") {
    auto in = std::istringstream("[\n1,\n2,\n3,\n4,\nbad,\n5,\n6,\n7\n]\n");
    auto json = JsonIn(in, "master.gsav");
    auto reason = std::string("The game is not loaded:\n\n/save/master.gsav\n");
    try {
        json.skip_value();
        FAIL("the text is damaged");
    } catch (const JsonError& err) { reason += err.what(); }
    reason += "\n\nLoad again.";
    const auto count = GENERATE(1, 6, 9);
    auto files = std::vector<std::string>{};
    for (auto i = 0; i < count; ++i) { files.push_back("/save/" + std::to_string(i)); }
    auto lines = std::vector<std::string>{};
    auto text = std::istringstream(reason_for_server(reason, files));
    for (auto line = std::string{}; std::getline(text, line);) {
        if (line.find_first_not_of(' ') != std::string::npos) { lines.push_back(line); }
    }
    REQUIRE(lines.size() > 8);
    lines.erase(lines.begin(), lines.end() - 8);
    CAPTURE(lines);
    CHECK(std::ranges::contains(lines, "The game is not loaded because of:"));
    CHECK(std::ranges::contains(lines, "/save/0"));
    CHECK(std::ranges::contains(lines, "and 3 more") == (count == 9));
    CHECK(reason_for_server(reason, {}) == reason);
}

/// A new file needs an entry in file_kinds(), so that the case above asks what damage to it does.
TEST_CASE("each settings file of the game is one that is tested", "[save][unread_files]") {
    const auto kinds = file_kinds();
    auto before = std::vector<std::unique_ptr<file_as_it_was>>{};
    for (const auto& kind : kinds) {
        before.push_back(std::make_unique<file_as_it_was>(kind));
        kind.save();
    }
    for (const auto& entry : fs::directory_iterator(PATH_INFO::config_dir())) {
        const auto name = entry.path().filename();
        // The game writes the colors of the terminal only if there are none.
        if (name.extension() != ".json" || name == "base_colors.json") { continue; }
        CAPTURE(name.string());
        CHECK(std::ranges::any_of(kinds, [&](const file_kind& kind) {
            return fs::path(kind.path).filename() == name;
        }));
    }
}

/// The name of the copy leaves no room for that of its temporary file.
TEST_CASE("a damaged file stays if it cannot be copied", "[save][unread_files]") {
    const auto folder = PATH_INFO::savedir() + "unread_copies_" + get_pid_string() + "/";
    REQUIRE(assure_dir_exist(folder));
    const auto cleanup = on_out_of_scope([&] { CHECK(remove_tree(folder)); });
    // Every system counts at most 255 in a name. ".<pid>.temp" adds 7 to 13 to it, so that the
    // temporary file of this name fits, and with ".unreadable" before that no longer does.
    const auto path = folder + std::string(240, 'k');
    put(path, "[{ broken");
    note_unread_file(path);
    CHECK_THROWS(write_to_file(path, [](std::ostream& out) { out << "new"; }));
    CHECK(bytes(path) == "[{ broken");
    forget_unread_file(path);
}
