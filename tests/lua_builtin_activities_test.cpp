#include "activity_type.h"
#include "avatar.h"
#include "calendar.h"
#include "cata_utility.h"
#include "catch/catch.hpp"
#include "coordinates.h"
#include "item.h"
#include "json.h"
#include "map/map.h"
#include "map_helpers.h"
#include "monster.h"
#include "morale_types.h"
#include "player_activity.h"
#include "state_helpers.h"
#include "type_id.h"

#include <memory>
#include <sstream>

namespace {
/// Saves and loads the activity, as a game saved in the middle of it, then runs its last turn.
auto finish_after_reload(avatar& you) -> void {
    auto saved = std::ostringstream{};
    auto json_out = JsonOut(saved);
    you.activity->serialize(json_out);
    auto loaded = std::istringstream(saved.str());
    auto json_in = JsonIn(loaded);
    you.activity = std::make_unique<player_activity>();
    you.activity->deserialize(json_in);
    you.activity->moves_left = 0;
    you.activity->do_turn(you);
    CHECK(you.activity->is_null());
}
} // namespace

/// The end of these activities is a Lua function that player_activities.jsonc names. A saved game
/// stores only the activity id, so it must still find the function after a load.
TEST_CASE("activities_that_end_in_lua", "[lua][activity]") {
    clear_all_state();
    const auto cleanup = on_out_of_scope([]() { clear_all_state(); });
    auto& you = get_avatar();
    auto& here = get_map();
    const auto near = you.bub_pos() + tripoint_rel_ms{1, 0, 0};

    SECTION("shaving and a haircut improve morale") {
        you.assign_activity(activity_id("ACT_SHAVE"), 100);
        finish_after_reload(you);
        CHECK(you.get_morale(MORALE_SHAVE) == 8);
        you.assign_activity(activity_id("ACT_HAIRCUT"), 100);
        finish_after_reload(you);
        CHECK(you.get_morale(MORALE_HAIRCUT) == 3);
    }

    SECTION("foraging searches the bush only from the next tile") {
        const auto distance = GENERATE(1, 2);
        CAPTURE(distance);
        const auto bush = you.bub_pos() + tripoint_rel_ms{distance, 0, 0};
        const auto underbrush = ter_str_id("t_underbrush");
        here.ter_set(bush, underbrush);
        calendar::turn = calendar::turn_zero + calendar::season_length() * 2;
        you.assign_activity(activity_id("ACT_FORAGE"), 100, 0);
        you.activity->placement = bub_to_abs(bush);
        finish_after_reload(you);
        CHECK(here.ter(bush).id()
              == (distance == 1 ? ter_str_id("t_underbrush_harvested_autumn") : underbrush));
    }

    SECTION("shearing gives wool and frees an animal tied for it") {
        const auto was_tied = GENERATE(false, true);
        CAPTURE(was_tied);
        auto& sheep = spawn_test_monster("mon_test_bash", near);
        sheep.add_effect(efftype_id("tied"), 1_turns);
        you.i_add(item::spawn("test_relic_tool", calendar::turn, 20));
        auto& shears =
            *you.items_with([](const item& it) {
                    return it.typeId() == itype_id("test_relic_tool");
                })
                 .front();
        const auto charges = shears.charges;
        you.assign_activity(activity_id("ACT_SHEAR"), 100, -1);
        you.activity->coords.push_back(sheep.abs_pos());
        if (!was_tied) { you.activity->str_values.emplace_back("temp_tie"); }
        you.activity->targets.emplace_back(&shears);
        finish_after_reload(you);
        CHECK(here.i_at(you.bub_pos()).size() == 22);
        CHECK(sheep.has_effect(efftype_id("sheared")));
        CHECK(sheep.has_effect(efftype_id("tied")) == was_tied);
        CHECK(shears.charges == charges - 5);
    }

    SECTION("milking an empty cow leaves it empty and free") {
        auto& cow = spawn_test_monster("mon_test_ammo_variants", near);
        cow.add_effect(efftype_id("tied"), 1_turns);
        auto& milk = cow.ammo.begin()->second;
        milk = 0;
        you.assign_activity(activity_id("ACT_MILK"), 100, -1);
        you.activity->coords.push_back(cow.abs_pos());
        you.activity->str_values.emplace_back("temp_tie");
        finish_after_reload(you);
        CHECK(milk == 0);
        CHECK_FALSE(cow.has_effect(efftype_id("tied")));
    }
}
