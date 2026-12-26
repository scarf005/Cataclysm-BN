#include "active_tile_data.h"
#include "active_tile_data_def.h"
#include "auto_note.h"
#include "avatar.h"
#include "cached_options.h"
#include "calendar.h"
#include "cata_utility.h"
#include "catacharset.h"
#include "catch/catch.hpp"
#include "client_screen_support.h"
#include "engine_client/message_feed.h"
#include "filesystem.h"
#include "fork_cases.h"
#include "fresh_world.h"
#include "game.h"
#include "game/gamemode.h"
#include "iexamine.h"
#include "init.h"
#include "loading_ui.h"
#include "map/map.h"
#include "map/submap_load_manager.h"
#include "map/unread_land.h"
#include "map_helpers.h"
#include "mapgen/mapgen_async.h"
#include "messages.h"
#include "options_helpers.h"
#include "overmap/overmapbuffer.h"
#include "player_helpers.h"
#include "state_helpers.h"
#include "uistate.h"
#include "utils/path_info.h"
#include "utils/unread_files.h"
#include "world.h"
#include "worldfactory.h"

#include <algorithm>
#include <filesystem>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace {

using namespace client_screen_test;
namespace fs = std::filesystem;

/// The end of a game needs a game mode, which is private and which only a played turn makes.
struct mode_member {
    using type = std::unique_ptr<special_game> game::*;
    friend auto native_member(mode_member) -> type;
};
template <typename Tag, typename Tag::type Member> struct native_test_member {
    friend auto native_member(Tag /*tag*/) -> typename Tag::type { return Member; }
};
template struct native_test_member<mode_member, &game::gamemode>;

/// The end of a game in a test, with memorials of its own, and the world as it was after it.
struct end_of_game {
    std::string old_memorials = PATH_INFO::memorialdir();
    fs::path memorials = fs::absolute(PATH_INFO::user_dir() + "failed_save_test/");
    quit_status old_quit = g->uquit;
    bool another_follows = false; ///< Whether the test plays on with another character.

    end_of_game() {
        fs::create_directories(memorials);
        PATH_INFO::set_memorialdir(memorials.string());
        auto& mode = g.get()->*native_member(mode_member{});
        if (!mode) { mode = std::make_unique<special_game>(); }
    }
    end_of_game(const end_of_game&) = delete;
    auto operator=(const end_of_game&) -> end_of_game& = delete;
    ~end_of_game() {
        PATH_INFO::set_memorialdir(old_memorials);
        auto error = std::error_code{};
        fs::remove_all(memorials, error);
        g->uquit = old_quit;
        if (!another_follows && leave_state()) { return; }
        // The end of a game unloads the data and clears every map.
        auto ui = loading_ui(false);
        init::load_world_modfiles(ui, g->get_active_world(), SAVE_ARTIFACTS);
        get_active_overmapbuffer().clear();
        new_avatar();
        g->release_active_load_regions();
        g->m = map(g_mapsize);
        g->load_map(g->m.get_abs_sub());
        clear_all_state();
    }
};

} // namespace

/// When the world cannot be saved and the player gives up, the character is still alive in the
/// last save, but a memorial was written. A save that is already open makes the save fail here.
TEST_CASE("a death that is not saved gets no memorial", "[save][death]") {
    clear_all_state();
    g->place_player_overmap(tripoint_abs_omt::zero());
    const auto game_end = end_of_game{};

    const auto screen = screen_guard{};
    g->get_active_world()->start_save_tx();
    g->uquit = QUIT_DIED;
    auto refused = false;
    open_stack(
        [] { g->cleanup_at_end(); },
        [&](const snapshot_t&, const screen_view& top) -> input_event {
            if (std::ranges::contains(top.affordances, "NO", &engine_client::affordance::id)) {
                refused = true;
                return run_action("NO");
            }
            return input_event(KEY_ESCAPE, input_event_t::keyboard);
        });
    CHECK(refused);
    const auto files = fs::recursive_directory_iterator(game_end.memorials);
    CHECK(std::ranges::none_of(files, [](const auto& entry) {
        return entry.path().extension() == ".txt";
    }));
}

namespace {

/// The jobs of the map loader are private.
auto& death_map_jobs(submap_load_manager& loader);
template <auto Member> struct open_death_map_jobs {
    friend auto& death_map_jobs(submap_load_manager& loader) { return loader.*Member; }
};
template struct open_death_map_jobs<&submap_load_manager::lazy_omt_futures_>;

/// Adds a job that does this once the loader waits for it.
template <typename Key, typename Result>
auto add_job(std::map<Key, std::future<Result>>& jobs, const Key& key, std::function<void()> work)
    -> void {
    jobs.emplace(key, std::async(std::launch::deferred, [work = std::move(work)] {
                     work();
                     return Result{};
                 }));
}

} // namespace

/// A death walked the people and the missions while map jobs still ran.
TEST_CASE("a death waits for the map jobs before it touches the world", "[save][death]") {
    clear_all_state();
    g->place_player_overmap(tripoint_abs_omt::zero());
    const auto game_end = end_of_game{};
    const auto keep_world = override_option("WORLD_END", "keep");
    spawn_test_monster("mon_zombie", g->u.bub_pos() + tripoint_rel_ms(5, 0, 0));
    REQUIRE(g->num_creatures() > 1);
    auto creatures_at_job = size_t{0};
    add_job(death_map_jobs(submap_loader),
            {g->m.get_bound_dimension(), g->u.abs_omt_pos() + tripoint_rel_omt(40, 40, 0)},
            [&] { creatures_at_job = g->num_creatures(); });

    const auto screen = screen_guard{};
    g->uquit = QUIT_DIED;
    open_stack([] { g->cleanup_at_end(); },
               [](const snapshot_t&, const screen_view&) {
                   return input_event(KEY_ESCAPE, input_event_t::keyboard);
               });

    CHECK(creatures_at_job > 1);
}

namespace {
struct burial {
    std::string id;
    std::string name;
    bool another_follows = false;
};

/// Saves the avatar under these names and lets it die. Returns the start of the name that its
/// memorial and its grave have, and removes the grave.
auto bury(const burial& options) -> std::string {
    const auto& [id, name, another_follows] = options;
    auto game_end = end_of_game{};
    game_end.another_follows = another_follows;
    const auto keep_world = override_option("WORLD_END", "keep");
    switch_character(id);
    g->u.name = name;
    REQUIRE(g->save(false));
    const auto save = g->get_active_world()->info->folder_path() + "/" + base64_encode(id) + ".sav";
    REQUIRE(file_exist(save));

    const auto screen = screen_guard{};
    g->uquit = QUIT_DIED;
    open_stack([] { g->cleanup_at_end(); },
               [](const snapshot_t&, const screen_view&) {
                   return input_event(KEY_ESCAPE, input_event_t::keyboard);
               });
    CHECK_FALSE(file_exist(save));
    auto memorial = std::string{};
    for (const auto& entry : fs::recursive_directory_iterator(game_end.memorials)) {
        if (entry.path().extension() == ".txt") { memorial = entry.path().stem().string(); }
    }
    REQUIRE_FALSE(memorial.empty());
    const auto grave = PATH_INFO::graveyarddir() + memorial + "/";
    CHECK(file_exist(grave + base64_encode(id) + ".sav"));
    remove_tree(grave);
    constexpr auto time = std::string_view("-2000-01-01-00-00-00");
    return memorial.substr(0, memorial.size() - time.size());
}
} // namespace

/// The name of the character can be longer than that of the save. No folder of the graveyard and no
/// memorial could have it, so the dead character stayed in the world.
TEST_CASE("a dead character with a very long name gets a grave", "[save][death]") {
    clear_all_state();
    g->place_player_overmap(tripoint_abs_omt::zero());
    auto letters = std::string{};
    for (auto i = 0; i < 100; ++i) { letters += "나"; }
    auto start = bury({.id = "long_death_" + get_pid_string(), .name = letters});
    REQUIRE(start.ends_with('~'));
    start.pop_back();
    // Whole letters only.
    CHECK(start.size() > 150);
    CHECK(start.size() % 3 == 0);
    CHECK(letters.starts_with(start));
}

/// Older versions could make a save with a name of up to 177 bytes.
TEST_CASE("a memorial keeps the name of a character with a long save", "[save][death]") {
    clear_all_state();
    g->place_player_overmap(tripoint_abs_omt::zero());
    CHECK(bury({.id = std::string(177, 'a'), .name = "Kestrel"}) == "Kestrel");
}

/// A new character cannot have such a name, but one of an older version can.
TEST_CASE("a character whose name starts with a number sign lives on", "[save][load][death]") {
    clear_all_state();
    g->place_player_overmap(tripoint_abs_omt::zero());
    const auto name = std::string("#Annie");
    switch_character(name);
    g->u.name = name;
    see_own_land();
    REQUIRE(g->save(false));
    clear_creatures();
    REQUIRE(g->load(save_t::from_save_id(name)));
    CHECK(g->u.name == name);
    REQUIRE(g->save(false));
    const auto other = "Annie_" + get_pid_string();
    REQUIRE(g->get_active_world()->rename_player(name, other));
    CHECK(bury({.id = name, .name = name, .another_follows = true}) == name);
    g->place_player_overmap(tripoint_abs_omt::zero());
    CHECK(bury({.id = other, .name = name}) == name);
}

/// The next character of the world has them. The death saved the world without them.
TEST_CASE("a favourite recipe outlives the character", "[save][death]") {
    clear_all_state();
    g->place_player_overmap(tripoint_abs_omt::zero());
    const auto state = restore_on_out_of_scope<uistatedata>(uistate);
    const auto game_end = end_of_game{};
    const auto keep_world = override_option("WORLD_END", "keep");
    uistate = uistatedata{};
    switch_character("favourite_" + get_pid_string());
    REQUIRE(g->save(false));
    const auto path = g->get_active_world()->info->folder_path() + "/uistate.json";
    REQUIRE_FALSE(whole_file(path).contains("water_clean"));
    uistate.favorite_recipes = {recipe_id("water_clean")};

    const auto screen = screen_guard{};
    g->uquit = QUIT_DIED;
    open_stack([] { g->cleanup_at_end(); },
               [](const snapshot_t&, const screen_view&) {
                   return input_event(KEY_ESCAPE, input_event_t::keyboard);
               });
    CHECK(whole_file(path).contains("water_clean"));
}

/// The death save is a save of its own, which the game must refuse beside an unread square too.
TEST_CASE("a death beside an unread square is not saved", "[save][death][unread]") {
    clear_all_state();
    g->place_player_overmap(tripoint_abs_omt::zero());
    const auto game_end = end_of_game{};
    const auto standing = on_out_of_scope([] { unread_land::new_game(); });
    unread_land::stand_on();

    const auto screen = screen_guard{};
    g->uquit = QUIT_DIED;
    auto told = false;
    auto asked = false;
    open_stack(
        [] { g->cleanup_at_end(); },
        [&](const snapshot_t&, const screen_view& top) -> input_event {
            const auto shown = top_json().dump();
            told = told || shown.find("Part of the saved map") != std::string::npos;
            // Trying again cannot help, so that is not asked. The end of a world asks its own
            // question.
            asked = asked || shown.find("The world is not saved") != std::string::npos;
            if (std::ranges::contains(top.affordances, "NO", &engine_client::affordance::id)) {
                return run_action("NO");
            }
            return input_event(KEY_ESCAPE, input_event_t::keyboard);
        });
    CHECK(told);
    CHECK_FALSE(asked);
    const auto files = fs::recursive_directory_iterator(game_end.memorials);
    CHECK(std::ranges::none_of(files, [](const auto& entry) {
        return entry.path().extension() == ".txt";
    }));
}

/// Map squares that are still queued at death can add auto notes. The server takes no note while a
/// save is open, so they load before the death save opens one.
TEST_CASE("auto notes of queued squares are taken at death", "[save][death][notes]") {
    clear_all_state();
    g->place_player_overmap(tripoint_abs_omt::zero());
    const auto game_end = end_of_game{};
    const auto keep_world = override_option("WORLD_END", "keep");
    const auto notes = override_option("AUTO_NOTES", "true");
    const auto extra_notes = override_option("AUTO_NOTES_MAP_EXTRAS", "true");
    const auto extra = string_id<map_extra>("mx_test_path_cost");
    auto& enabled = get_auto_notes_settings();
    const auto was_enabled = enabled.has_auto_note_enabled(extra);
    const auto restore_extra = on_out_of_scope([&] {
        enabled.set_auto_note_status(extra, was_enabled);
    });
    enabled.set_auto_note_status(extra, true);
    switch_character("death_note_" + get_pid_string());
    REQUIRE(g->save(false));

    const auto dim = get_map().get_bound_dimension();
    const auto omt = project_to<coords::omt>(get_avatar().abs_pos()) + tripoint_rel_omt(40, 40, 0);
    const auto begin = project_to<coords::sm>(omt.xy());
    const auto queued = submap_loader.request_load(
        load_request_source::lazy_border, dim, begin, begin + point_rel_sm(2, 2));
    const auto release = on_out_of_scope([&] { submap_loader.release_load(queued); });
    // The loader starts queued squares at most once a turn.
    calendar::turn += 1_turns;
    submap_loader.update(false);
    push_deferred_autonote({.dim = dim, .omt_pos = omt, .extra_id = "mx_test_path_cost"});

    const auto screen = screen_guard{};
    g->uquit = QUIT_DIED;
    auto refused = false;
    open_stack([] { g->cleanup_at_end(); },
               [&](const snapshot_t&, const screen_view&) -> input_event {
                   refused = refused || top_json().dump().contains("The note was not changed");
                   return input_event(KEY_ESCAPE, input_event_t::keyboard);
               });
    CHECK_FALSE(refused);
}

/// Stepping through a portal said so before it was known whether the travel works. A save that is
/// open refuses the travel here; the second section goes to a place in the same dimension.
TEST_CASE("a portal tells of the step only after the travel", "[iexamine][dimension]") {
    const auto cleanup = on_out_of_scope([] { clear_all_state(); });
    clear_all_state();
    auto& here = get_map();
    auto& you = get_avatar();
    const auto at = you.bub_pos() + tripoint_rel_ms::east();
    here.furn_set(at, furn_str_id("t_dimensional_portal"));
    auto* const portal = active_tiles::furn_at<portal_tile>(bub_to_abs(at));
    REQUIRE(portal != nullptr);
    portal->linked = true;
    portal->dynamic_special = overmap_special_id();
    portal->target_pos = you.abs_pos() + tripoint_rel_ms(3, 0, 0);
    const auto start = you.abs_pos();
    const auto told = [] {
        return std::ranges::contains(
            Messages::feed_since({}), "You step through the portal.", &Messages::feed_entry::text);
    };
    Messages::clear_messages();

    const auto screen = screen_guard{};
    const auto examine = [&] {
        open_stack([&] { iexamine::portal(you, at); },
                   [](const snapshot_t&, const screen_view&) { return run_action("YES"); });
    };
    SECTION("refused") {
        portal->target_dim_id = dimension_id("pocket_dimension");
        g->get_active_world()->start_save_tx();
        const auto end_save = on_out_of_scope([] { g->get_active_world()->rollback_save_tx(); });
        examine();
        CHECK(you.abs_pos() == start);
        CHECK_FALSE(told());
    }
    SECTION("done") {
        portal->target_dim_id = here.get_bound_dimension();
        examine();
        CHECK(you.abs_pos() == start + tripoint_rel_ms(3, 0, 0));
        CHECK(told());
    }
}
