#include "activity_type.h"
#include "avatar.h"
#include "calendar.h"
#include "cata_utility.h"
#include "catch/catch.hpp"
#include "character_martial_arts.h"
#include "coordinates.h"
#include "game.h"
#include "item.h"
#include "json.h"
#include "magic/magic.h"
#include "map/map.h"
#include "map/mapdata.h"
#include "map_helpers.h"
#include "monster.h"
#include "morale_types.h"
#include "player_activity.h"
#include "state_helpers.h"
#include "type_id.h"
#include "vehicle/vehicle.h"

#include <memory>
#include <sstream>
#include <vector>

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

    SECTION("digging tires the avatar and goes back to the work on many tiles") {
        const auto resumes = GENERATE(false, true);
        CAPTURE(resumes);
        here.ter_set(near, ter_str_id("t_rock"));
        you.i_add(item::spawn("test_relic_tool", calendar::turn, 20));
        auto& tool =
            *you.items_with([](const item& it) {
                    return it.typeId() == itype_id("test_relic_tool");
                })
                 .front();
        if (resumes) { you.assign_activity(activity_id("ACT_MULTIPLE_MINE")); }
        you.assign_activity(activity_id("ACT_PICKAXE"), to_moves<int>(1_hours));
        you.activity->placement = bub_to_abs(near);
        you.activity->add_tool(&tool);
        you.activity->moves_left = 0;
        const auto fatigue = you.get_fatigue();
        you.activity->do_turn(you);
        CHECK(here.ter(near).id() != ter_str_id("t_rock"));
        CHECK(you.get_fatigue() == fatigue + 20);
        CHECK(tool.charges == 20 - tool.ammo_required());
        CHECK(you.activity->id()
              == (resumes ? activity_id("ACT_MULTIPLE_MINE") : activity_id::NULL_ID()));
        CHECK(you.backlog.empty());
    }

    SECTION("playing with a pet that is gone still improves morale") {
        const auto gone = GENERATE(false, true);
        CAPTURE(gone);
        auto& pet = spawn_test_monster("mon_test_bash", near);
        pet.add_effect(efftype_id("ai_waiting"), 1_hours);
        you.assign_activity(activity_id("ACT_PLAY_WITH_PET"), 100);
        you.activity->monsters.push_back(g->shared_from(pet));
        you.activity->str_values.emplace_back("pet");
        if (gone) { you.activity->monsters.front().reset(); }
        you.activity->moves_left = 0;
        you.activity->do_turn(you);
        CHECK(you.get_morale(MORALE_PLAY_WITH_PET) >= 3);
        CHECK(pet.has_effect(efftype_id("ai_waiting")) == gone);
    }

    SECTION("filling a pit and pulling nails follow the terrain data") {
        here.ter_set(near, ter_str_id("t_pit"));
        you.assign_activity(activity_id("ACT_FILL_PIT"), 100);
        you.activity->placement = bub_to_abs(near);
        finish_after_reload(you);
        CHECK(here.ter(near).id() == ter_str_id("t_pit_shallow"));

        const auto boards = ter_str_id("t_window_boarded");
        here.ter_set(near, boards);
        you.assign_activity(activity_id("ACT_PRY_NAILS"), 100);
        you.activity->placement = bub_to_abs(near);
        finish_after_reload(you);
        CHECK(here.ter(near).id() == boards->nail_pull_result);
        CHECK(here.i_at(you.bub_pos()).size() == 2);
    }

    SECTION("waiting for stamina ends once the avatar has it") {
        const auto rested = GENERATE(false, true);
        CAPTURE(rested);
        you.set_stamina(rested ? 3000 : 1000);
        you.assign_activity(activity_id("ACT_WAIT_STAMINA"), 90000);
        you.activity->values.push_back(2000);
        you.activity->do_turn(you);
        CHECK(you.activity->is_null() == rested);
        if (!rested) { CHECK(you.activity->values == std::vector{2000, 1000}); }
    }

    SECTION("hotwiring by a master unlocks the vehicle and leaves the alarm off") {
        auto* const veh = here.add_vehicle(vproto_id("quad_bike_test"), near, 0_degrees, 100, 0);
        REQUIRE(veh != nullptr);
        veh->is_locked = true;
        const auto pos = bub_to_abs(near);
        you.assign_activity(activity_id("ACT_HOTWIRE_CAR"), 100);
        you.activity->values = {pos.x(), pos.y(), 7};
        finish_after_reload(you);
        CHECK_FALSE(veh->is_locked);
        CHECK_FALSE(veh->is_alarm_on);
    }
}

namespace {
auto give(avatar& you, const std::string& id) -> item& {
    you.i_add(item::spawn(id, calendar::turn));
    return *you.items_with([&](const item& it) { return it.typeId() == itype_id(id); }).front();
}
} // namespace

TEST_CASE("planting_training_and_chopping_end_in_lua", "[lua][activity]") {
    clear_all_state();
    const auto cleanup = on_out_of_scope([]() { clear_all_state(); });
    auto& you = get_avatar();
    auto& here = get_map();
    const auto near = you.bub_pos() + tripoint_rel_ms{1, 0, 0};

    SECTION("planting puts the seed in the soil, and nothing once the seed is gone") {
        const auto has_seed = GENERATE(false, true);
        CAPTURE(has_seed);
        here.ter_set(near, ter_str_id("t_dirtmound"));
        if (has_seed) { give(you, "test_harvest_default"); }
        you.assign_activity(activity_id("ACT_PLANT_SEED"), 100);
        you.activity->placement = bub_to_abs(near);
        you.activity->str_values.emplace_back("test_harvest_default");
        finish_after_reload(you);
        CHECK(here.i_at(near).size() == (has_seed ? 1 : 0));
        CHECK(here.furn(near).id() == furn_str_id(has_seed ? "f_plant_seed" : "f_null"));
        CHECK(here.ter(near).id() == ter_str_id(has_seed ? "t_dirt" : "t_dirtmound"));
    }

    SECTION("fishing without water stops, and zone work tidies up") {
        const auto in_zone = GENERATE(false, true);
        CAPTURE(in_zone);
        if (in_zone) { you.assign_activity(activity_id("ACT_MULTIPLE_FISH")); }
        you.assign_activity(activity_id("ACT_FISH"), to_moves<int>(1_hours));
        you.activity->placement = bub_to_abs(near);
        you.activity->do_turn(you);
        CHECK(
            you.activity->id() == (in_zone ? activity_id("ACT_TIDY_UP") : activity_id::NULL_ID()));
        CHECK(you.backlog.empty());
    }

    SECTION("felling a tree leaves a stump and tires the avatar") {
        here.ter_set(near, ter_str_id("t_tree"));
        you.assign_activity(activity_id("ACT_MULTIPLE_CHOP_TREES"));
        you.assign_activity(activity_id("ACT_CHOP_TREE"), 100);
        you.activity->placement = bub_to_abs(near);
        you.activity->add_tool(&give(you, "test_relic_tool"));
        const auto fatigue = you.get_fatigue();
        you.activity->moves_left = 0;
        you.activity->do_turn(you);
        CHECK(here.ter(near).id() == ter_str_id("t_stump"));
        CHECK(you.get_fatigue() > fatigue);
    }

    SECTION("engines of a vehicle that is gone start nothing") {
        you.controlling_vehicle = true;
        you.assign_activity(activity_id("ACT_START_ENGINES"), 100);
        you.activity->placement = bub_to_abs(near);
        you.activity->values.push_back(1);
        finish_after_reload(you);
        CHECK(you.controlling_vehicle);
    }

    SECTION("training teaches the skill, martial art or spell that the teacher named") {
        const auto finish_training = [&](const std::string& name) {
            you.assign_activity(activity_id("ACT_TRAIN"), 100, -1, 0, name);
            you.activity->values.push_back(1);
            finish_after_reload(you);
        };
        finish_training("fabrication");
        CHECK(you.get_skill_level(skill_id("fabrication")) == 1);
        finish_training("test_style_ma1");
        CHECK(you.martial_arts_data->has_martialart(matype_id("test_style_ma1")));
        const auto spell = spell_id("test_spell_pew");
        finish_training(spell.str());
        REQUIRE(you.magic->knows_spell(spell));
        const auto xp = you.magic->get_spell(spell).xp();
        finish_training(spell.str());
        CHECK(you.magic->get_spell(spell).xp() > xp);
    }

    SECTION("a stand-in tool is removed when an activity that ends in Lua ends") {
        const auto tool = safe_reference<item>(g->add_fake_item(item::spawn("test_relic_tool")));
        you.assign_activity(activity_id("ACT_SHAVE"), 100);
        you.activity->add_tool(&*tool);
        you.activity->moves_left = 0;
        you.activity->do_turn(you);
        CHECK_FALSE(tool);
    }
}
