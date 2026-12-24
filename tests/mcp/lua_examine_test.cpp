#include "avatar.h"
#include "calendar.h"
#include "catalua/catalua_impl.h"
#include "catalua_sol.h"
#include "catch/catch.hpp"
#include "game.h"
#include "game_client/client_memory.h"
#include "iexamine.h"
#include "init.h"
#include "input.h"
#include "item.h"
#include "map/map.h"
#include "map/mapdata.h"
#include "map_helpers.h"
#include "mcp/client_screen_support.h"
#include "options_helpers.h"
#include "player_helpers.h"
#include "state_helpers.h"
#include "timed_event.h"
#include "type_id.h"

#include <algorithm>
#include <string>

namespace {

/// Examines the tile east of the avatar, pressing `keys` at its prompts and then refusing.
auto examine(const std::string& keys) -> tripoint_bub_ms {
    auto& you = get_avatar();
    const auto pos = you.bub_pos() + point_east;
    const auto screen = client_screen_test::screen_guard{};
    auto reads = std::size_t{0};
    game_client::memory::set_input_provider([&](const int /*timeout*/) {
        const auto key = reads < keys.size() ? keys[reads] : 'N';
        REQUIRE(++reads < keys.size() + 3);
        return input_event(key, input_event_t::keyboard);
    });
    get_map().examine(you, pos);
    game_client::memory::set_input_provider({});
    return pos;
}

auto put_ter(const std::string& id) -> void {
    get_map().ter_set(get_avatar().bub_pos() + point_east, ter_id(id));
}

} // namespace

TEST_CASE("an examine name without a C++ function runs the Lua one", "[examine][lua]") {
    for (const auto* id : {"t_test_pit", "t_test_pit_copy"}) {
        const auto& ter = ter_id(id).obj();
        CHECK(ter.examine == &iexamine::lua_examine);
        CHECK(ter.examine_action_id == "pit");
    }
    const auto& sack = furn_id("f_test_egg_sack").obj();
    CHECK(sack.examine == &iexamine::lua_examine);
    CHECK(sack.examine_action_id == "egg_sackws");
}

TEST_CASE("a lower case y does not put a plank over a pit", "[examine][lua]") {
    clear_all_state();
    const auto option = override_option{"FORCE_CAPITAL_YN", "true"};
    auto& you = get_avatar();
    you.wield(item::spawn("2x4"));
    put_ter("t_test_pit");

    const auto pos = examine("yN");
    CHECK(get_map().ter(pos) == ter_id("t_test_pit"));
    CHECK(you.has_amount(itype_id("2x4"), 1));

    examine("Y");
    // Only the pits of the base game have a covered form, but the plank is used.
    CHECK_FALSE(you.has_amount(itype_id("2x4"), 1));
}

TEST_CASE("a switch of the temple raises rock and wakes it", "[examine][lua]") {
    clear_all_state();
    g->timed_events = timed_event_manager{};
    auto& here = get_map();
    put_ter("t_test_switch");
    const auto below = get_avatar().bub_pos() + point(1, 2);
    here.ter_set(below, ter_id("t_rock_red"));

    examine("N");
    CHECK(here.ter(below) == ter_id("t_rock_red"));
    CHECK_FALSE(g->timed_events.queued(TIMED_EVENT_TEMPLE_SPAWN));

    examine("Y");
    // This switch has no color of its own, so only the temple answers.
    CHECK(here.ter(below) == ter_id("t_rock_red"));
    const auto* const event = g->timed_events.get(TIMED_EVENT_TEMPLE_SPAWN);
    REQUIRE(event);
    CHECK(event->when == calendar::turn + 3_turns);
}

TEST_CASE("a harvested egg sack ruptures and gives eggs", "[examine][lua]") {
    clear_all_state();
    auto& here = get_map();
    const auto pos = get_avatar().bub_pos() + point_east;
    here.furn_set(pos, furn_id("f_test_egg_sack"));

    const auto things_around = [&]() {
        auto count = get_avatar().items_with([](const item&) { return true; }).size();
        for (const auto& p : here.points_in_radius(get_avatar().bub_pos(), 1)) {
            count += here.i_at(p).size();
        }
        return count;
    };
    const auto before = things_around();

    examine("Y");

    CHECK(here.furn(pos) == furn_id("f_egg_sacke"));
    CHECK(things_around() > before);
}

TEST_CASE("lua timed events refuse unknown options", "[lua]") {
    clear_all_state();
    g->timed_events = timed_event_manager{};
    auto& lua = DynamicDataLoader::get_instance().lua->lua;
    const auto run = [&](const std::string& options) {
        return lua.safe_script("gapi.add_timed_event(" + options + ")", sol::script_pass_on_error)
            .valid();
    };

    CHECK_FALSE(run("{ type = 'dim', delay = TimeDuration.from_turns(2), when = 1 }"));
    CHECK_FALSE(run("{ type = 'no_such_event', delay = TimeDuration.from_turns(2) }"));
    CHECK_FALSE(g->timed_events.queued(TIMED_EVENT_DIM));
    CHECK(run("{ type = 'dim', delay = TimeDuration.from_turns(2) }"));
    CHECK(g->timed_events.queued(TIMED_EVENT_DIM));
}

TEST_CASE("a harvest too heavy to carry lands on the ground", "[examine][lua]") {
    clear_all_state();
    calendar::turn = calendar::turn_zero + 12_hours;
    auto& you = get_avatar();
    auto& here = get_map();
    const auto pos = you.bub_pos() + point_east;
    here.furn_set(pos, furn_id("f_test_cactus"));
    you.clear_mutations();
    you.wield(item::spawn("test_harvest_ballast"));
    you.i_add(item::spawn("test_harvest_ballast"));
    you.i_add(item::spawn("test_harvest_ballast"));
    REQUIRE_FALSE(you.can_pick_weight(1_gram, true));
    REQUIRE(here.i_at(you.bub_pos()).empty());

    examine("Y");

    CHECK(here.furn(pos) == f_null);
    CHECK_FALSE(here.i_at(you.bub_pos()).empty());
}

TEST_CASE("a lua sound needs no source", "[lua]") {
    clear_all_state();
    auto& lua = DynamicDataLoader::get_instance().lua->lua;

    CHECK(
        lua.safe_script(
               "gapi.sound({ pos = TripointBubMs.new(60, 60, 0), volume = 50, category = 'combat', text = 'a test' })",
               sol::script_pass_on_error)
            .valid());
}

TEST_CASE("a lua volume is text in dB or a plain number", "[lua]") {
    clear_all_state();
    auto& lua = DynamicDataLoader::get_instance().lua->lua;
    const auto heard = [&](const std::string& volume) {
        return lua.safe_script(
            "return gapi.get_heard_volume(TripointBubMs.new(62, 60, 0), " + volume + ")",
            sol::script_pass_on_error);
    };

    const auto text = heard("'60 dB'");
    const auto number = heard("60");
    REQUIRE(text.valid());
    REQUIRE(number.valid());
    CHECK(text.get<int>() == number.get<int>());
    CHECK(heard("'90 dB'").get<int>() > text.get<int>());

    for (const auto* const wrong :
         {"'60'", "'60dB'", "'60 dBA'", "'loud'", "60.5", "99999", "nil"}) {
        CAPTURE(wrong);
        CHECK_FALSE(heard(wrong).valid());
    }
}
