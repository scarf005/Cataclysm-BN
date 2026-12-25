#include "auto_note.h"
#include "avatar.h"
#include "cata_utility.h"
#include "catch/catch.hpp"
#include "client_screen_support.h"
#include "clzones.h"
#include "faction.h"
#include "fresh_world.h"
#include "game.h"
#include "game/mission.h"
#include "game/start_rollback.h"
#include "map/map.h"
#include "map/unread_land.h"
#include "map_helpers.h"
#include "npc.h"
#include "options_helpers.h"
#include "output.h"
#include "overmap/overmapbuffer.h"
#include "overmap/overmapbuffer_registry.h"
#include "rng.h"
#include "state_helpers.h"
#include "type_id.h"
#include "uistate.h"
#include "units.h"
#include "utils/unread_files.h"
#include "world.h"

#include <filesystem>
#include <set>
#include <string>

namespace {

/// The rows a client sends to answer a yes/no question.
constexpr auto yes_row = "option:0";
constexpr auto no_row = "option:1";

/// `game::start_game` is private; the explicit instantiation reaches it without changing the game's
/// headers, as client_interaction_test.cpp does.
struct start_game_member {
    using type = auto (game::*)() -> bool;
    friend auto native_member(start_game_member) -> type;
};
template <typename Tag, typename Tag::type Member> struct native_test_member {
    friend auto native_member(Tag /*tag*/) -> typename Tag::type { return Member; }
};
template struct native_test_member<start_game_member, &game::start_game>;
/// Writes the record of the world, which `start_game` reads back.
struct save_master_member {
    using type = auto (game::*)() -> bool;
    friend auto native_member(save_master_member) -> type;
};
template struct native_test_member<save_master_member, &game::save_factions_missions_npcs>;

auto save_master() -> void {
    g->get_active_world()->start_save_tx();
    REQUIRE((g.get()->*native_member(save_master_member{}))());
    g->get_active_world()->commit_save_tx();
}

/// A start that fails, by default the boarded one that finds no place. Restores the avatar and the
/// world.
struct failing_start {
    explicit failing_start(
        const std::string& at = "test_sloc_unplaced", const vproto_id& vehicle = {}) {
        you.start_location = start_location_id(at);
        you.starting_vehicle = vehicle;
        you.random_start_location = false;
    }
    failing_start(const failing_start&) = delete;
    auto operator=(const failing_start&) -> failing_start& = delete;
    ~failing_start() {
        you.start_location = location;
        you.starting_vehicle = own_vehicle;
        you.random_start_location = random;
        // The start dropped every square and failed before it loaded the map again.
        get_map().load(get_map().get_abs_sub(), false);
        clear_all_state();
        ACTIVE_OVERMAP_BUFFER.clear();
        save_master();
    }

    avatar& you = get_avatar();
    const start_location_id location = you.start_location;
    const vproto_id own_vehicle = you.starting_vehicle;
    const bool random = you.random_start_location;
};

} // namespace

/// No overmap has the terrain of this boarded start and no special places it, so the game asks to
/// try again. The retry used to prepare a map at the invalid place first, which reads outside the
/// map caches of a boarded start. Answer "yes" once and "no" once: the game must ask twice and
/// give up. A note of the first attempt, as map generation makes them, must not be on the map of
/// the second one, which is made after the game dropped the first. A unique special that the world
/// has placed before must stay recorded, or it could be placed a second time. Only the overmap of
/// the start is made twice here. generates_the_same_overmaps_on_every_run does that with more.
TEST_CASE("a boarded start that finds no place tries again", "[new_game][start_location][slow]") {
    using namespace client_screen_test;
    clear_all_state();
    const auto place = format_world(save_format::V2_COMPRESSED_SQLITE3);
    save_empty_overmaps_around_start();
    const auto placed = overmap_special_id("test_special_args");
    ACTIVE_OVERMAP_BUFFER.clear();
    ACTIVE_OVERMAP_BUFFER.claim_unique_specials({placed});
    save_master();
    // Only the saved record can bring it back.
    ACTIVE_OVERMAP_BUFFER.clear();
    const auto start = failing_start();

    constexpr auto noted = tripoint_abs_omt(33, 47, 0);
    auto questions = 0;
    auto held_out_after_retry = true;
    auto started = true;
    {
        const auto screen = screen_guard{};
        open_stack(
            [&] {
                ACTIVE_OVERMAP_BUFFER.add_note(noted, "from the failed start");
                started = (g.get()->*native_member(start_game_member{}))();
            },
            [&](const snapshot_t& snapshot, const screen_view&) {
                // The other popups only report that no place was found.
                if (snapshot.context != "YESNO") {
                    return input_event(KEY_ESCAPE, input_event_t::keyboard);
                }
                // A square of the first map could not be read.
                if (++questions == 1) {
                    unread_land::note_held_out();
                } else {
                    held_out_after_retry = unread_land::any_held_out();
                }
                return choose(snapshot, questions == 1 ? yes_row : no_row);
            });
    }

    CHECK_FALSE(held_out_after_retry);
    CHECK_FALSE(started);
    CHECK(questions == 2);
    // The second search made this overmap again and asked the server for its notes.
    ACTIVE_OVERMAP_BUFFER.get_om_global(noted);
    CHECK_FALSE(ACTIVE_OVERMAP_BUFFER.has_note(noted));
    CHECK(ACTIVE_OVERMAP_BUFFER.contains_unique_special(placed));
}

/// The server refuses to drop its notes, here because a save is open. The retry would give the new
/// overmaps the notes of the dropped ones, so the game says why and gives up the start.
TEST_CASE("a start whose notes cannot be dropped is given up", "[new_game][start_location][slow]") {
    using namespace client_screen_test;
    clear_all_state();
    const auto place = format_world(save_format::V2_COMPRESSED_SQLITE3);
    save_empty_overmaps_around_start();
    const auto start = failing_start();

    auto questions = 0;
    auto messages = std::string{};
    auto started = true;
    {
        const auto screen = screen_guard{};
        const auto close = on_out_of_scope([] { g->get_active_world()->rollback_save_tx(); });
        open_stack([&] { started = (g.get()->*native_member(start_game_member{}))(); },
                   [&](const snapshot_t& snapshot, const screen_view&) {
                       if (snapshot.context != "YESNO") {
                           messages += top_json().dump();
                           return input_event(KEY_ESCAPE, input_event_t::keyboard);
                       }
                       ++questions;
                       g->get_active_world()->start_save_tx();
                       return choose(snapshot, yes_row);
                   });
    }

    CHECK_FALSE(started);
    CHECK(questions == 1);
    CAPTURE(messages);
    CHECK(messages.find("no note changes while a save is open") != std::string::npos);
}

/// Mapgen of this start makes an NPC with a mission and a zone, and the boat finds no water, so the
/// game asks to try again. The missions, faction members and zones of the dropped map stayed in
/// the new game. Answer "yes" once and "no" once: what is there then is from the second map alone.
/// The mission and the zone from before the start stay.
TEST_CASE("a retried start drops the people of the first map", "[new_game][start_location][slow]") {
    using namespace client_screen_test;
    clear_all_state();
    const auto place = format_world(save_format::V2_COMPRESSED_SQLITE3);
    // Both tries read this overmap from the save. They find the place at once, and no water near
    // it.
    constexpr auto at = tripoint_abs_omt(90, 90, 0);
    for (const auto& near : closest_points_first(at, 31)) {
        ACTIVE_OVERMAP_BUFFER.ter_set(near, oter_id("field"));
    }
    ACTIVE_OVERMAP_BUFFER.ter_set(at, oter_id("test_start_people"));
    g->get_active_world()->start_save_tx();
    ACTIVE_OVERMAP_BUFFER.save(dimension_id());
    g->get_active_world()->commit_save_tx();
    const auto before = start_rollback();
    const auto tidy = on_out_of_scope([&] { before.restore(); });
    const auto start = failing_start("test_sloc_people", vproto_id("test_start_boat"));
    const auto restore_mapgen = restore_on_out_of_scope(disable_mapgen);
    disable_mapgen = false;
    const auto npcs = override_option("STATIC_NPC", "true");
    const auto members = faction_id("test_faction");
    auto& zones = zone_manager::get_manager();
    const auto investigate = zone_type_id("NPC_NO_INVESTIGATE");
    zones.add("older", investigate, members, false, true, {}, {});
    const auto older_zones = zones.get_zones(members).size();
    const auto older_mission =
        mission::reserve_new(mission_type_id("TEST_MISSION_PLACE"), character_id())->get_id();
    save_master();
    // The second try drops all squares, this vehicle's too.
    auto& here = get_map();
    {
        const auto same_tries = restore_on_out_of_scope(rng_get_engine());
        REQUIRE(here.add_vehicle(vproto_id("test_start_boat"), {60, 60, 0}, 0_degrees, 0, 0)
                != nullptr);
    }

    auto questions = 0;
    auto started = true;
    {
        const auto screen = screen_guard{};
        open_stack([&] { started = (g.get()->*native_member(start_game_member{}))(); },
                   [&](const snapshot_t& snapshot, const screen_view&) {
                       if (snapshot.context != "YESNO") {
                           return input_event(KEY_ESCAPE, input_event_t::keyboard);
                       }
                       return choose(snapshot, ++questions == 1 ? yes_row : no_row);
                   });
    }
    CHECK_FALSE(started);
    REQUIRE(questions == 2);
    CHECK(here.access_cache(0).vehicle_list.empty());
    flush_deferred_zones();

    auto offered = 0;
    auto is_older_there = false;
    for (const auto* const job : mission::get_all_active()) {
        if (job->get_id() == older_mission) {
            is_older_there = true;
        } else if (job->get_npc_id().is_valid()) {
            ++offered;
            CHECK(ACTIVE_OVERMAP_BUFFER.find_npc(job->get_npc_id()) != nullptr);
        }
    }
    CHECK(offered == 1);
    CHECK(is_older_there);
    for (const auto& [id, name] : g->faction_manager_ptr->get(members)->members) {
        CAPTURE(name.first);
        CHECK(ACTIVE_OVERMAP_BUFFER.find_npc(id) != nullptr);
    }
    CHECK(zones.get_zones(members).size() == older_zones + 1);
}

/// The favourites of one world were saved into every world that was started after it. The start
/// fails here, after it has read what the world has.
TEST_CASE("a start takes no favourites from the world before", "[new_game][save][slow]") {
    using namespace client_screen_test;
    clear_all_state();
    const auto state = restore_on_out_of_scope<uistatedata>(uistate);
    auto& notes = get_auto_notes_settings();
    const auto notes_before = restore_on_out_of_scope<auto_notes::auto_note_settings>(notes);
    const auto favorite = recipe_id("water_clean");
    const auto hidden = recipe_id("cudgel");
    const auto seen = string_id<map_extra>("mx_minefield");
    const auto start = [] {
        save_empty_overmaps_around_start();
        const auto failing = failing_start();
        const auto screen = screen_guard{};
        open_stack([] { CHECK_FALSE((g.get()->*native_member(start_game_member{}))()); },
                   [](const snapshot_t& snapshot, const screen_view&) {
                       return snapshot.context == "YESNO"
                                ? choose(snapshot, no_row)
                                : input_event(KEY_ESCAPE, input_event_t::keyboard);
                   });
    };
    const auto first = format_world(save_format::V2_COMPRESSED_SQLITE3);
    uistate = uistatedata{};
    uistate.favorite_recipes = {favorite};
    uistate.hidden_recipes = {hidden};
    notes.set_discovered(seen);
    REQUIRE(g->save(false));
    {
        const auto second = format_world(save_format::V2_COMPRESSED_SQLITE3);
        start();
        CHECK(uistate.favorite_recipes.empty());
        CHECK(uistate.hidden_recipes.empty());
        CHECK_FALSE(notes.was_discovered(seen));
        REQUIRE(g->save(false));
        const auto written = whole_file(second.info.folder_path() + "/uistate.json");
        CHECK_FALSE(written.contains(favorite.str()));
    }
    // Another character of the first world has its favourites, but has seen nothing yet.
    start();
    CHECK(uistate.favorite_recipes == std::set{favorite});
    CHECK(uistate.hidden_recipes == std::set{hidden});
    CHECK_FALSE(notes.was_discovered(seen));
    // Deleted and made again, the world has the same name and no favourites.
    REQUIRE(std::filesystem::remove(first.info.folder_path() + "/uistate.json"));
    start();
    CHECK(uistate.favorite_recipes.empty());
    CHECK(uistate.hidden_recipes.empty());
}
