#include "avatar.h"
#include "cata_utility.h"
#include "catch/catch.hpp"
#include "client_screen_support.h"
#include "game.h"
#include "map/map.h"
#include "output.h"
#include "overmap/overmapbuffer.h"
#include "overmap/overmapbuffer_registry.h"
#include "state_helpers.h"
#include "type_id.h"
#include "world.h"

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

} // namespace

/// No overmap has the terrain of this boarded start and no special places it, so the game asks to
/// try again. The retry used to prepare a map at the invalid place first, which reads outside the
/// map caches of a boarded start. Answer "yes" once and "no" once: the game must ask twice and
/// give up. A note of the first attempt, as map generation makes them, must not be on the map of
/// the second one, which is made after the game dropped the first. A unique special that the world
/// has placed before must stay recorded, or it could be placed a second time.
TEST_CASE("a boarded start that finds no place tries again", "[new_game][start_location][slow]") {
    using namespace client_screen_test;
    clear_all_state();
    auto& you = get_avatar();
    const auto location = you.start_location;
    const auto random = you.random_start_location;
    const auto restore = on_out_of_scope([&] {
        you.start_location = location;
        you.random_start_location = random;
        // The start dropped every square and failed before it loaded the map again.
        get_map().load(get_map().get_abs_sub(), false);
        clear_all_state();
        ACTIVE_OVERMAP_BUFFER.clear();
        save_master();
    });
    const auto placed = overmap_special_id("test_special_args");
    ACTIVE_OVERMAP_BUFFER.clear();
    ACTIVE_OVERMAP_BUFFER.claim_unique_specials({placed});
    save_master();
    // Only the saved record can bring it back.
    ACTIVE_OVERMAP_BUFFER.clear();
    you.start_location = start_location_id("test_sloc_unplaced");
    you.random_start_location = false;

    constexpr auto noted = tripoint_abs_omt(33, 47, 0);
    auto questions = 0;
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
                return choose(snapshot, ++questions == 1 ? yes_row : no_row);
            });
    }

    CHECK_FALSE(started);
    CHECK(questions == 2);
    // The second search made this overmap again and asked the server for its notes.
    ACTIVE_OVERMAP_BUFFER.get_om_global(noted);
    CHECK_FALSE(ACTIVE_OVERMAP_BUFFER.has_note(noted));
    CHECK(ACTIVE_OVERMAP_BUFFER.contains_unique_special(placed));
}
