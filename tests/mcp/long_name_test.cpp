#include "avatar.h"
#include "cata_utility.h"
#include "catacharset.h"
#include "catch/catch.hpp"
#include "client_screen_support.h"
#include "engine_client/engine_client_component.h"
#include "filesystem.h"
#include "fresh_world.h"
#include "game.h"
#include "map_helpers.h"
#include "newcharacter.h"
#include "player_helpers.h"
#include "scenario.h"
#include "state_helpers.h"
#include "utils/file_name_limit.h"
#include "utils/mapsharing.h"
#include "utils/path_info.h"
#include "world.h"
#include "worldfactory.h"

#include <ranges>
#include <string>
#include <variant>

namespace {

namespace ec = engine_client;
using namespace client_screen_test;

/// The longest name of a new character in bytes.
constexpr auto longest = size_t{96};

auto hangul(const size_t letters) -> std::string {
    return std::views::repeat(std::string("나"), letters) | std::views::join
         | std::ranges::to<std::string>();
}

auto on_overview(const ec::screen_view& screen) -> bool {
    if (screen.kind != "new_character" || !screen.root) { return false; }
    const auto* const found = ec::find_component(*screen.root, "newchar:tabs");
    REQUIRE(found != nullptr);
    const auto& tabs = std::get<ec::tabs_body>(found->body).tabs;
    return std::ranges::find(tabs, true, &ec::tab_entry::selected)->id == "overview";
}

/// Leaves the avatar and the scenario as they were.
struct new_character {
    const scenario* before = g->scen;
    new_character() { clear_all_state(); }
    new_character(const new_character&) = delete;
    auto operator=(const new_character&) -> new_character& = delete;
    ~new_character() {
        g->scen = before;
        new_avatar();
        clear_all_state();
    }
};

struct creation {
    character_type type;
    std::string from_template = {};
    /// What the client enters as the name. A refused name is followed by a short one.
    std::string typed = {};
};
struct outcome {
    bool made = false;
    int refusals = 0;
    std::string message = {};
};

auto create(const creation& wanted) -> outcome {
    auto result = outcome{};
    auto name = wanted.typed;
    const auto screen_state = screen_guard{};
    open_stack([&] { result.made = get_avatar().create(wanted.type, wanted.from_template); },
               [&](const snapshot_t& snapshot, const ec::screen_view& screen) {
                   if (snapshot.context == "YESNO") { return choose(snapshot, "option:0"); }
                   if (screen.kind != "new_character") {
                       result.message = top_json().dump();
                       ++result.refusals;
                       name = "Kestrel";
                       return input_event(KEY_ESCAPE, input_event_t::keyboard);
                   }
                   if (!name.empty() && on_overview(screen)) {
                       return invoke_event(
                           screen, "newchar:set", {.row = "name", .text = std::exchange(name, {})});
                   }
                   return run_action("NEXT_TAB");
               });
    return result;
}

} // namespace

/// Such a character could be played, and every save of it failed.
TEST_CASE("a name that no save can have is refused before the game starts", "[new_character]") {
    const auto cleanup = new_character{};
    const auto create = [](const creation& wanted) {
        auto result = ::create(wanted);
        CHECK(result.message.contains("too long"));
        return result;
    };
    const auto long_name = GENERATE(std::string(longest + 1, 'a'), hangul(longest / 3 + 1));

    SECTION("typed for an own character") {
        const auto result = create({.type = character_type::CUSTOM, .typed = long_name});
        CHECK(result.refusals == 1);
        CHECK(result.made);
        CHECK(get_avatar().name == "Kestrel");
    }
    SECTION("typed for a random character") {
        const auto result = create({.type = character_type::RANDOM, .typed = long_name});
        CHECK(result.refusals == 1);
        CHECK(result.made);
        CHECK(get_avatar().name == "Kestrel");
    }
    SECTION("in a template") {
        get_avatar().name = long_name;
        get_avatar().save_template("long_name_test", points_left{});
        const auto result = create(
            {.type = character_type::TEMPLATE, .from_template = "long_name_test"});
        remove_file(PATH_INFO::templatedir() + "long_name_test.template");
        CHECK(result.refusals == 1);
        CHECK(result.made);
        CHECK(get_avatar().name == "Kestrel");
    }
    SECTION("of the user of a shared map, for a character that starts at once") {
        const auto user = MAP_SHARING::getUsername();
        const auto restore = on_out_of_scope([&] {
            MAP_SHARING::setSharing(false);
            MAP_SHARING::setUsername(user);
        });
        MAP_SHARING::setSharing(true);
        MAP_SHARING::setUsername(long_name);
        for (const auto type : {character_type::NOW, character_type::FULL_RANDOM}) {
            const auto result = create({.type = type});
            CHECK(result.refusals == 1);
            CHECK_FALSE(result.made);
        }
    }
}

/// The file of the save has such a name as it is. The menu decodes it if it can, and then finds no
/// character of the name that comes out.
TEST_CASE("a name that looks like the name of a save is refused", "[new_character]") {
    const auto cleanup = new_character{};
    const auto name = std::string("#Dave");
    REQUIRE(save_t::from_base_path(save_t::from_save_id(name).base_path()).decoded_name() != name);
    const auto result = create({.type = character_type::CUSTOM, .typed = name});
    CHECK(result.refusals == 1);
    CHECK(get_avatar().name == "Kestrel");
}

TEST_CASE("the longest name of a character starts a game", "[new_character]") {
    const auto cleanup = new_character{};
    const auto name = GENERATE(std::string(longest, 'a'), hangul(longest / 3));
    const auto result = create({.type = character_type::CUSTOM, .typed = name});
    CHECK(result.refusals == 0);
    CHECK(result.made);
    CHECK(get_avatar().name == name);
}

TEST_CASE("a character with a long name is saved and opens again", "[save][load]") {
    const auto cleanup = new_character{};
    const auto check = [](const std::string& name) {
        CAPTURE(name);
        // While the avatar still has the old name, because its unsaved discoveries block this save.
        switch_character(name);
        new_avatar();
        get_avatar().name = name;
        get_avatar().set_save_id(name);
        see_own_land();
        get_avatar().cash = 4321;
        REQUIRE(g->save(false));
        get_avatar().cash = 0;
        clear_creatures();
        REQUIRE(g->load(save_t::from_save_id(name)));
        CHECK(get_avatar().name == name);
        CHECK(get_avatar().cash == 4321);
        REQUIRE(g->save(false));
    };
    SECTION("in a world of databases") {
        check(std::string(longest, 'a'));
        check(hangul(longest / 3));
        // A new character cannot have these, but older versions could save them on Linux.
        check(std::string(177, 'a'));
        check(hangul(59));
    }
    SECTION("in a world of loose files") {
        const auto place = format_world(save_format::V1);
        check(std::string(longest, 'a'));
        check(hangul(longest / 3));
    }
}

/// The debug menu changes the name of the save by this.
TEST_CASE("a save keeps its name when the new one is too long", "[world][save]") {
    const auto guard = screen_guard{};
    auto& world = *g->get_active_world();
    auto told = 0;
    auto renamed = true;
    const auto rename = [&](const std::string& to) {
        open_stack([&] { renamed = world.rename_player(get_avatar().get_save_id(), to); },
                   [&](const snapshot_t&, const ec::screen_view&) {
                       told += top_json().dump().contains("too long");
                       return input_event(KEY_ESCAPE, input_event_t::keyboard);
                   });
    };
    rename(std::string(longest + 1, 'a'));
    CHECK_FALSE(renamed);
    CHECK(told == 1);
    rename(std::string(longest, 'a'));
    CHECK(renamed);
    CHECK(told == 1);
}

TEST_CASE("a world whose name no folder can have is refused", "[world]") {
    const auto guard = screen_guard{};
    auto told = 0;
    auto taken = true;
    open_stack([&] { taken = world_generator->valid_worldname(std::string(256, 'a')); },
               [&](const snapshot_t&, const ec::screen_view&) {
                   told += top_json().dump().contains("too long");
                   return input_event(KEY_ESCAPE, input_event_t::keyboard);
               });
    CHECK_FALSE(taken);
    CHECK(told == 1);
    CHECK_FALSE(world_generator->valid_worldname(std::string(256, 'a'), true));
    CHECK(world_generator->valid_worldname(std::string(255, 'a')));
    CHECK(world_generator->valid_worldname(hangul(32)));
}

TEST_CASE("a template whose name no file can have is refused", "[new_character]") {
    const auto guard = screen_guard{};
    auto told = 0;
    open_stack([&] { get_avatar().save_template(hangul(100), points_left{}); },
               [&](const snapshot_t&, const ec::screen_view&) {
                   told += top_json().dump().contains("too long");
                   return input_event(KEY_ESCAPE, input_event_t::keyboard);
               });
    CHECK(told == 1);
    get_avatar().save_template(hangul(70), points_left{});
    const auto file = PATH_INFO::templatedir() + hangul(70) + ".template";
    CHECK(file_exist(file));
    remove_file(file);
}

/// Windows counts the whole path, in units of UTF-16.
TEST_CASE("names fit into the paths of Windows", "[world][save]") {
    using namespace file_name_limit;
    const auto at = [](const size_t folder) {
        auto path = "C:/" + std::string(folder - 4, 'u') + "/";
        return place{.folder = std::move(path), .name = 255, .path = 259, .utf16 = true};
    };
    // The longest user name and the longest name of a world: C:/Users/<20>/AppData/Local/
    // Cataclysm-exp/compat/save/<32>/ has 103 units.
    CHECK(fitting_character(std::string(200, 'a'), at(103)).size() == longest);
    CHECK(fitting_character(hangul(60), at(103)) == hangul(longest / 3));
    CHECK(fitting_character(std::string(200, 'a'), at(104)).size() == longest - 3);
    CHECK(fitting_character(std::string(200, 'a'), at(4)).size() == longest);
    // A letter of three bytes is one unit, and one of four bytes is two.
    CHECK(fitting_world(hangul(80), at(70)) == hangul(32));
    CHECK(fitting_world(std::string(31, 'a') + "🐕", at(70)) == std::string(31, 'a'));
    CHECK(fitting_world(std::string(30, 'a') + "🐕", at(70)) == std::string(30, 'a') + "🐕");
    const auto id = std::string(96, 'a');
    const auto start =
        fitting_memorial(id, {.save_id = id, .memorials = at(60), .graveyard = at(60)});
    // 60 of the folder, 21 of the time, a separator and 140 of the file leave 37.
    CHECK(start == std::string(37, 'a'));
}

/// The graveyard of the longest user name, C:/Users/<20>/AppData/Local/Cataclysm-exp/compat/
/// graveyard/, has 75 units. A save of an older version can have a longer name than a new one.
TEST_CASE("the longest saves that fit a grave of Windows shorten the memorial", "[death][save]") {
    using namespace file_name_limit;
    const auto windows = [](const size_t folder) {
        auto path = "C:/" + std::string(folder - 4, 'u') + "/";
        return place{.folder = std::move(path), .name = 255, .path = 259, .utf16 = true};
    };
    const auto name_for = [&](const std::string& id) {
        return fitting_memorial(
            "Kestrel", {.save_id = id, .memorials = windows(75), .graveyard = windows(75)});
    };
    // 75, 21 of the time, a separator, 11 of the ending and 149 of the name leave 2.
    CHECK(name_for(hangul(37)) == "Ke");
    CHECK(name_for(std::string(111, 'a')) == "Ke");
    // No name leaves room for this one, so the memorial keeps its own.
    CHECK(name_for(std::string(112, 'a')) == "Kestrel");
}
