#include "avatar.h"
#include "calendar.h"
#include "catch/catch.hpp"
#include "game.h"
#include "game/map_constants.h"
#include "game/world_type.h"
#include "map/map.h"
#include "map_helpers.h"
#include "state_helpers.h"
#include "timed_event.h"
#include "type_id.h"
#include "weather/weather.h"

/// A case reads what an earlier one left unless clear_all_state() puts it back, and then whether it
/// passes depends on the order.
TEST_CASE("clear_all_state leaves the same state whatever ran before", "[state]") {
    clear_all_state();
    const auto at = tripoint_bub_ms(g_half_mapsize * SEEX, g_half_mapsize * SEEY, 0);
    const auto beside = at + tripoint_east;
    const auto light = get_map().ambient_light_at(beside);

    auto& you = get_avatar();
    g->timed_events.add(TIMED_EVENT_ARTIFACT_LIGHT, calendar::turn + 3_minutes);
    get_weather().weather_id = weather_type_id("rain");
    get_weather().weather_override = weather_type_id("rain");
    set_time(calendar::turn_zero + 12_hours);
    disable_mapgen = false;
    you.setpos(at + tripoint(7, 7, 0));
    you.view_offset = tripoint_rel_ms(5, 0, 0);
    you.add_effect(efftype_id("blind"), 1_days, bodypart_str_id::NULL_ID());
    you.recalc_sight_limits();
    const auto dimension = dimension_id("state_reset");
    REQUIRE(g->travel_to_dimension(
        dimension, world_type_id("default"), std::nullopt, player_reality_bubble_origin()));

    clear_all_state();

    CHECK_FALSE(g->timed_events.queued(TIMED_EVENT_ARTIFACT_LIGHT));
    CHECK(calendar::turn == calendar::turn_zero);
    CHECK(get_weather().weather_id == weather_type_id("clear"));
    CHECK_FALSE(get_weather().weather_override);
    CHECK(get_map().ambient_light_at(beside) == light);
    CHECK(disable_mapgen);
    CHECK(you.bub_pos() == at);
    CHECK(you.view_offset == tripoint_rel_ms::zero());
    CHECK_FALSE(you.has_effect(efftype_id("blind")));
    CHECK(g->get_current_dimension_id().is_empty());
    g->delete_dimension(dimension);
}
