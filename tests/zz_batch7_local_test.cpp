// Local-only regression tests for fix/small-issues-batch-7. Never commit to the PR branch.
#include "../src/map/map.h"
#include "activity_actor_definitions.h"
#include "advanced_inv_pane.h"
#include "avatar.h"
#include "avatar_functions.h"
#include "catch/catch.hpp"
#include "character_martial_arts.h"
#include "dialogue.h"
#include "game.h"
#include "game/advanced_inv_listitem.h"
#include "item.h"
#include "item/fault.h"
#include "item_category.h"
#include "magic/magic.h"
#include "map_helpers.h"
#include "martialarts.h"
#include "monster.h"
#include "npc.h"
#include "player_activity.h"
#include "player_helpers.h"
#include "requirements.h"
#include "state_helpers.h"
#include "type_id.h"
#include "vehicle/vehicle.h"
#include "vehicle/vehicle_part.h"
#include "vehicle/vpart_range.h"

auto local_technique_unavailable_reason(Character& self, Creature& target, const ma_technique& tec)
    -> std::string;

/// #7491: an autoclave mends without asking, so the non-interactive mend must pick the autoclave
/// method.
TEST_CASE("local_7491_noninteractive_mend_picks_autoclave", "[batch7]") {
    clear_all_state();
    auto& you = get_avatar();
    you.set_skill_level(skill_id("electronics"), 1);
    you.set_skill_level(skill_id("firstaid"), 3);
    you.i_add(item::spawn("fake_autoclave"));
    you.i_add(item::spawn("pouch_autoclave"));
    you.wear_item(item::spawn("backpack"), false);
    you.i_add(
        item::in_container(itype_id("jug_plastic"), item::spawn("water_clean", calendar::turn, 8)));
    auto& cbm = you.i_add(item::spawn("bio_power_storage"));
    cbm.faults.emplace("fault_bionic_nonsterile");
    REQUIRE(you.crafting_inventory().has_charges(itype_id("water_clean"), 8));

    avatar_funcs::mend_item(you, cbm, false);

    REQUIRE(you.activity->id() == activity_id("ACT_MEND_ITEM"));
    CHECK(you.activity->str_values.front() == "mend_fault_bonic_nonsterile_autoclave");
    CAPTURE(you.activity->moves_total, you.activity->moves_left,
            you.activity->speed.moves_per_turn(), you.activity->speed.total());
    auto turns = 0;
    while (you.activity && turns < 100000) {
        you.moves = 100;
        you.activity->do_turn(you);
        turns++;
    }
    CAPTURE(turns);
    CHECK(turns < 2000);
}

/// #6518: cut metal from a wall surrounded by walls must not vanish.
TEST_CASE("local_6518_oxytorch_byproducts_survive_walled_in_target", "[batch7]") {
    clear_all_state();
    auto& here = get_map();
    auto& you = get_avatar();
    // Stand in a row of cut walls: every tile within reach of the target rejects items.
    const auto stand = you.bub_pos();
    const auto target = stand + tripoint_rel_ms::west();
    for (const auto& p : here.points_in_radius(target, 3)) {
        here.ter_set(p, ter_id("t_wall_metal"));
    }
    here.ter_set(stand, ter_id("t_scrap_wall_halfway"));
    auto& torch = you.i_add(item::spawn("test_oxytorch"));
    torch.ammo_set(itype_id("oxyacetylene"), -1);
    you.wield(torch);
    auto act = std::make_unique<oxytorch_activity_actor>(target, safe_reference<item>(torch));
    act->testing = true;
    you.assign_activity(std::make_unique<player_activity>(std::move(act)));
    REQUIRE(you.activity->id() == activity_id("ACT_OXYTORCH"));
    process_activity(you);
    REQUIRE(here.ter(target) == ter_id("t_scrap_wall_halfway"));

    auto chunks = 0;
    for (const auto& p : here.points_in_radius(target, 3)) {
        for (const auto* it : here.i_at(p)) {
            if (it->typeId() == itype_id("steel_chunk")) { chunks += it->count(); }
        }
    }
    CHECK(chunks >= 12);
}

/// #10388: the manual technique menu must allow Taekwondo kicks while an item is wielded.
TEST_CASE("local_10388_taekwondo_kick_allowed_while_armed", "[batch7]") {
    clear_all_state();
    auto target = monster(mtype_id("mon_zombie"));
    auto dude = standard_npc("TestCharacter", tripoint_bub_ms(60, 60, 0), {}, 5, 8, 8, 8, 8);
    const auto style = matype_id("style_taekwondo");
    dude.martial_arts_data->add_martialart(style);
    dude.martial_arts_data->set_style(style);
    dude.set_skill_level(skill_id("unarmed"), 5);
    dude.set_primary_weapon(item::spawn("2x4"));
    REQUIRE(dude.is_armed());

    const auto reason =
        local_technique_unavailable_reason(dude, target, matec_id("tec_taekwondo_sweep").obj());
    CHECK(reason != "unarmed only");
    CHECK(reason.empty());
}

/// #1081: Millyficent's topics must list each reply once. Run with --mods=aftershock.
TEST_CASE("local_1081_millyficent_replies_listed_once", "[.][batch7_aftershock]") {
    clear_all_state();
    auto& you = get_avatar();
    const auto model_id = get_map().place_npc(
        you.bub_pos() + point(5, 0), string_id<npc_template>("test_talker"), true);
    g->load_npcs();
    auto d = dialogue();
    d.alpha = &you;
    d.beta = g->find_npc(model_id);
    REQUIRE(d.beta != nullptr);
    for (const auto* topic : {"TALK_Millyficent_1", "TALK_millyficent_place"}) {
        d.responses.clear();
        d.gen_responses(talk_topic(topic));
        auto texts = std::set<std::string>();
        for (auto& r : d.responses) {
            r.create_option_line(d, ' ');
            texts.insert(r.text);
        }
        CAPTURE(topic, d.responses.size());
        CHECK(texts.size() == d.responses.size());
        CHECK(d.responses.size() > 1);
    }
}

/// #10117: a hacked card reader must open the whole row of locked doors, as an ID card does.
TEST_CASE("local_10117_hacking_opens_whole_door_row", "[batch7]") {
    clear_all_state();
    auto& here = get_map();
    auto& you = get_avatar();
    you.set_skill_level(skill_id("computer"), 10);
    const auto panel = you.bub_pos() + tripoint_rel_ms::north();
    for (auto x = 1; x <= 6; x++) {
        here.ter_set(panel + tripoint_rel_ms(x, 0, 0), ter_id("t_door_metal_locked"));
    }
    // Hacking can fail at random; retry until the panel breaks open.
    for (auto i = 0; i < 20 && here.ter(panel) != ter_id("t_card_reader_broken"); i++) {
        here.ter_set(panel, ter_id("t_card_science"));
        auto act = std::make_unique<player_activity>(std::make_unique<hacking_activity_actor>());
        act->placement = bub_to_abs(panel);
        you.assign_activity(std::move(act));
        process_activity(you);
    }
    REQUIRE(here.ter(panel) == ter_id("t_card_reader_broken"));
    for (auto x = 1; x <= 6; x++) {
        CAPTURE(x);
        CHECK(here.ter(panel + tripoint_rel_ms(x, 0, 0)) == ter_id("t_door_metal_c"));
    }
}

/// #9811: a light on an empty battery must turn off on the next power update.
TEST_CASE("local_9811_light_off_when_battery_empty", "[batch7]") {
    clear_all_state();
    build_test_map(ter_id("t_pavement"));
    auto& here = get_map();
    auto* veh = here.add_vehicle(
        vproto_id("bicycle_electric_test"), tripoint_bub_ms(10, 10, 0), 0_degrees, 0, 0);
    REQUIRE(veh != nullptr);
    veh->discharge_battery(veh->fuel_left(itype_id("battery")));
    REQUIRE(veh->fuel_left(itype_id("battery")) == 0);
    auto lights = veh->get_avail_parts("CONE_LIGHT");
    REQUIRE(lights.begin() != lights.end());
    auto& light = (*lights.begin()).part();
    auto still_on = 0;
    for (auto i = 0; i < 20; i++) {
        light.enabled = true;
        veh->power_parts();
        still_on += light.enabled ? 1 : 0;
    }
    CHECK(still_on == 0);
}

/// #9811 review: a running reactor with no battery must keep powering the light.
TEST_CASE("local_9811_reactor_keeps_light_on", "[batch7]") {
    clear_all_state();
    build_test_map(ter_id("t_pavement"));
    auto* veh = get_map().add_vehicle(
        vproto_id("zz_local_reactor_light"), tripoint_bub_ms(10, 10, 0), 0_degrees, 0, 0);
    REQUIRE(veh != nullptr);
    REQUIRE(veh->fuel_left(itype_id("battery")) == 0);
    auto& reactor = veh->part(veh->reactors.front());
    reactor.ammo_set(itype_id("plut_cell"), 100);
    reactor.enabled = true;
    auto lights = veh->get_avail_parts("CONE_LIGHT");
    auto& light = (*lights.begin()).part();
    light.enabled = true;
    for (auto i = 0; i < 20; i++) { veh->power_parts(); }
    CHECK(light.enabled);
}

/// #7460: in a list shorter than a page, Page Down goes to the last entry and Page Up to the first.
TEST_CASE("local_7460_page_keys_in_short_list", "[batch7]") {
    clear_all_state();
    auto rocks = std::vector<item*>{};
    for (auto i = 0; i < 3; i++) { rocks.push_back(item::spawn_temporary("rock")); }
    auto pane = advanced_inventory_pane();
    pane.items.emplace_back(&item_category_id("other").obj());
    for (auto i = 0; i < 3; i++) { pane.items.emplace_back(rocks[i], i, 1, AIM_SOUTH, false); }
    pane.index = 1;
    pane.scroll_by(+20);
    CHECK(pane.index == 3);
    pane.scroll_by(-20);
    CHECK(pane.index == 1);
    // A page key at an end stays there.
    pane.scroll_by(-20);
    CHECK(pane.index == 1);
    pane.index = 3;
    pane.scroll_by(+20);
    CHECK(pane.index == 3);
}

/// #7233: regaining a spell-granting mutation must not raise the spell past its level or max.
TEST_CASE("local_7233_mutation_spell_level_capped", "[batch7]") {
    clear_all_state();
    auto& you = get_avatar();
    for (auto i = 0; i < 3; i++) {
        you.magic->on_mutation_gain(trait_id("ZZ_LOCAL_SPELL_TRAIT"), you);
        you.magic->on_mutation_gain(trait_id("ZZ_LOCAL_SPELL_TRAIT_LOW"), you);
    }
    CHECK(you.magic->get_spell(spell_id("zz_local_spell_max1")).get_level() == 1);
    CHECK(you.magic->get_spell(spell_id("test_spell_pew")).get_level() == 2);
}
