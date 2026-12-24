#include "avatar.h"
#include "cata_utility.h"
#include "catch/catch.hpp"
#include "client_screen_support.h"
#include "game.h"
#include "output.h"
#include "state_helpers.h"
#include "type_id.h"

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

} // namespace

/// No overmap has the terrain of this boarded start and no special places it, so the game asks to
/// try again. The retry used to prepare a map at the invalid place first, which reads outside the
/// map caches of a boarded start. Answer "yes" once and "no" once: the game must ask twice and
/// give up.
TEST_CASE("a boarded start that finds no place tries again", "[new_game][start_location][slow]") {
    using namespace client_screen_test;
    clear_all_state();
    auto& you = get_avatar();
    const auto location = you.start_location;
    const auto random = you.random_start_location;
    const auto restore = on_out_of_scope([&] {
        you.start_location = location;
        you.random_start_location = random;
        clear_all_state();
    });
    you.start_location = start_location_id("test_sloc_unplaced");
    you.random_start_location = false;

    auto questions = 0;
    auto started = true;
    {
        const auto screen = screen_guard{};
        open_stack([&] { started = (g.get()->*native_member(start_game_member{}))(); },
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
}
