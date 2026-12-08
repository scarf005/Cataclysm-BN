#include "../src/map/map.h"
#include "avatar.h"
#include "avatar_action.h"
#include "cached_options.h"
#include "calendar.h"
#include "cata_arena.h"
#include "cata_utility.h"
#include "catch/catch.hpp"
#include "character_functions.h"
#include "clzones.h"
#include "craft_command.h"
#include "debug.h"
#include "explosion.h"
#include "explosion_queue.h"
#include "game.h"
#include "inventory.h"
#include "item.h"
#include "item_handling_util.h"
#include "json.h"
#include "magic/magic.h"
#include "map_helpers.h"
#include "npc.h"
#include "options_helpers.h"
#include "player_activity.h"
#include "player_activity_ptr.h"
#include "player_helpers.h"
#include "requirements.h"
#include "rot_test_state.h"
#include "safe_reference.h"
#include "state_helpers.h"
#include "type_id.h"
#include "utils/path_info.h"
#include "world.h"

#include <algorithm>
#include <cstdint>
#include <fstream>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

namespace {

const auto ACT_DROP = activity_id("ACT_DROP");
const auto ACT_SPELLCASTING = activity_id("ACT_SPELLCASTING");
const auto ACT_STUDY_SPELL = activity_id("ACT_STUDY_SPELL");

const auto itype_cash_card = itype_id("cash_card");
const auto itype_dry_meat_tainted = itype_id("dry_meat_tainted");
const auto itype_flask_glass = itype_id("flask_glass");
const auto itype_light_battery_cell = itype_id("light_battery_cell");
const auto itype_meat_tainted = itype_id("meat_tainted");
const auto itype_test_mana_potion = itype_id("test_mana_potion_lesser");
const auto itype_two_way_radio = itype_id("two_way_radio");

/// Counts the items of one type that the character wears, wields or carries, contents included.
auto carried_count(const Character& who, const itype_id& type) -> int {
    return static_cast<int>(
        who.items_with([&](const item& it) { return it.typeId() == type; }).size());
}

/// Counts the items of one type on a map tile.
auto ground_count(const tripoint_bub_ms& pos, const itype_id& type) -> int {
    return static_cast<int>(std::ranges::count_if(get_map().i_at(pos), [&](const item* it) {
        return it->typeId() == type;
    }));
}

/// Gives the drop activity moves for one item. drop_activity_actor drops items while the
/// character has moves left, so it drops one item and stops.
auto drop_one_item(avatar& you) -> void {
    you.moves = 1;
    you.activity->do_turn(you);
}

/// Starts the drop activity for every carried item of the given types, as the drop menu does.
auto drop_all_of(avatar& you, const std::vector<itype_id>& types) -> void {
    auto drop = drop_locations();
    for (auto* it : you.items_with([&](const item& it) {
             return std::ranges::find(types, it.typeId()) != types.end();
         })) {
        drop.emplace_back(*it, 1);
    }
    REQUIRE_FALSE(drop.empty());
    you.drop(drop, you.bub_pos());
    REQUIRE(static_cast<bool>(you.activity));
    REQUIRE(you.activity->id() == ACT_DROP);
}

/// Reads the item ids that the drop activity writes to the save file.
auto drop_activity_item_ids(const player_activity& act) -> std::vector<uint64_t> {
    auto out = std::ostringstream();
    auto jsout = JsonOut(out);
    act.serialize(jsout);
    auto in = std::istringstream(out.str());
    auto jsin = JsonIn(in);
    const auto data = jsin.get_object();
    data.allow_omitted_members();
    const auto actor = data.get_object("actor");
    actor.allow_omitted_members();
    const auto actor_data = actor.get_object("actor_data");
    actor_data.allow_omitted_members();
    auto ids = std::vector<uint64_t>();
    for (const JsonValue value : actor_data.get_array("items")) {
        auto entry = static_cast<JsonArray>(value);
        ids.push_back(entry.next().get_uint64());
    }
    return ids;
}

/// Checks that every item of the loaded drop activity still resolves. A lost item makes the
/// activity print "Lost target item of ACT_DROP" or dereference a null item.
auto require_drop_targets_resolve(const avatar& you) -> void {
    REQUIRE(static_cast<bool>(you.activity));
    REQUIRE(you.activity->id() == ACT_DROP);
    const auto ids = drop_activity_item_ids(*you.activity);
    REQUIRE_FALSE(ids.empty());
    for (const auto id : ids) {
        CAPTURE(id);
        REQUIRE(static_cast<bool>(safe_reference<item>(id)));
    }
}

/// Saves the game as an autosave does, unloads it as "quit without saving" does
/// (game::cleanup_at_end: new avatar, cleanup_references, cleanup_arenas), and loads the save.
auto autosave_quit_and_load() -> void {
    auto& you = get_avatar();
    const auto save_id = you.get_save_id();
    REQUIRE(g->save(false));
    you = avatar();
    const auto leftover_references = capture_debugmsg_during([] { cleanup_references(); });
    INFO("a safe_reference outside the avatar was still alive when the game unloaded");
    REQUIRE(leftover_references.empty());
    cleanup_arenas();
    REQUIRE(g->load(save_t::from_save_id(save_id)));
}

/// smoker_load_food's filter for the food it moves into the rack.
auto is_non_rotten_crafting_component(const item& it) -> bool {
    return is_crafting_component(it) && !it.rotten();
}

} // namespace

/// Issue 1140: an autosave in the middle of dropping cash cards wrote a save that could not be
/// loaded. The loaded drop activity printed "item_location lost its target item during a
/// save/load cycle" and "Lost target item of ACT_DROP" in an endless loop.
/// The avatar carries 5 cash cards and drops them all. After one card is on the ground the game
/// saves, unloads like "quit without saving" and loads the save. The loaded activity must still
/// point at the 4 carried cards and drop them without errors.
TEST_CASE(
    "issue_1140_autosave_during_cash_card_drop_keeps_drop_targets",
    "[verify_closable][issue_1140]") {
    clear_all_state();
    const auto cleanup = on_out_of_scope([] { clear_all_state(); });
    auto& you = get_avatar();
    for (auto i = 0; i < 5; ++i) { you.i_add(item::spawn(itype_cash_card)); }
    REQUIRE(carried_count(you, itype_cash_card) == 5);
    const auto pos = you.bub_pos();

    drop_all_of(you, {itype_cash_card});
    drop_one_item(you);
    REQUIRE(ground_count(pos, itype_cash_card) == 1);
    REQUIRE(carried_count(you, itype_cash_card) == 4);

    autosave_quit_and_load();

    auto& loaded = get_avatar();
    REQUIRE(loaded.bub_pos() == pos);
    REQUIRE(carried_count(loaded, itype_cash_card) == 4);
    require_drop_targets_resolve(loaded);
    const auto errors = capture_debugmsg_during([&] { process_activity(loaded); });
    CHECK(errors.empty());
    CHECK_FALSE(static_cast<bool>(loaded.activity));
    CHECK(carried_count(loaded, itype_cash_card) == 0);
    CHECK(ground_count(pos, itype_cash_card) == 5);
}

/// Issue 1548: dropping many clothes, also worn ones, on one tile gave "item_location lost its
/// target during save/load cycle". The avatar wears 5 clothes and carries 3 pairs of socks and
/// drops all 8. The game saves, quits and loads after the first item is on the ground. The
/// loaded activity must still point at the remaining clothes and put all 8 on the tile.
TEST_CASE(
    "issue_1548_autosave_during_clothing_drop_keeps_drop_targets",
    "[verify_closable][issue_1548]") {
    clear_all_state();
    const auto cleanup = on_out_of_scope([] { clear_all_state(); });
    auto& you = get_avatar();
    const auto worn_types = std::vector<itype_id>{
        itype_id("tshirt"), itype_id("jeans"), itype_id("hat_ball"), itype_id("gloves_light"),
        itype_id("sneakers")};
    const auto socks = itype_id("socks");
    for (const auto& type : worn_types) { REQUIRE(!you.wear_item(item::spawn(type), false)); }
    for (auto i = 0; i < 3; ++i) { you.i_add(item::spawn(socks)); }
    REQUIRE(you.worn.size() == worn_types.size());
    auto all_types = worn_types;
    all_types.push_back(socks);
    const auto carried_total = [&](const Character& who) {
        return std::ranges::fold_left(all_types, 0, [&](int sum, const auto& type) {
            return sum + carried_count(who, type);
        });
    };
    const auto ground_total = [&](const tripoint_bub_ms& p) {
        return std::ranges::fold_left(all_types, 0, [&](int sum, const auto& type) {
            return sum + ground_count(p, type);
        });
    };
    REQUIRE(carried_total(you) == 8);
    const auto pos = you.bub_pos();

    drop_all_of(you, all_types);
    drop_one_item(you);
    REQUIRE(ground_total(pos) > 0);
    REQUIRE(carried_total(you) > 0);

    autosave_quit_and_load();

    auto& loaded = get_avatar();
    REQUIRE(loaded.bub_pos() == pos);
    require_drop_targets_resolve(loaded);
    const auto errors = capture_debugmsg_during([&] { process_activity(loaded); });
    CHECK(errors.empty());
    CHECK(carried_total(loaded) == 0);
    CHECK(loaded.worn.empty());
    CHECK(ground_total(pos) == 8);
    CHECK(ground_count(pos, socks) == 3);
}

/// Issue 1647: after "Deposit from cash card" at an ATM emptied 18 cash cards, dropping the
/// cards left 2 cards in the inventory and dropped the radio battery instead. In debug mode the
/// drop crashed on a lost item. The test drains the cards with use_charges, the call that
/// atm_menu::do_deposit_money makes, then drops all 18 cards. All cards must be on the ground,
/// and the two-way radio and its battery must stay in the inventory.
TEST_CASE(
    "issue_1647_dropping_cash_cards_after_atm_deposit_drops_only_the_cards",
    "[verify_closable][issue_1647]") {
    clear_all_state();
    const auto cleanup = on_out_of_scope([] { clear_all_state(); });
    auto& you = get_avatar();
    for (auto i = 0; i < 18; ++i) {
        auto card = item::spawn(itype_cash_card);
        card->charges = 100;
        you.i_add(std::move(card));
    }
    auto radio = item::spawn(itype_two_way_radio);
    radio->put_in(item::spawn(itype_light_battery_cell));
    REQUIRE(radio->magazine_current() != nullptr);
    you.i_add(std::move(radio));
    REQUIRE(you.charges_of(itype_cash_card) == 1800);

    you.use_charges(itype_cash_card, 1800);
    REQUIRE(you.charges_of(itype_cash_card) == 0);
    REQUIRE(carried_count(you, itype_cash_card) == 18);
    const auto pos = you.bub_pos();

    drop_all_of(you, {itype_cash_card});
    const auto errors = capture_debugmsg_during([&] { process_activity(you); });

    CHECK(errors.empty());
    CHECK(carried_count(you, itype_cash_card) == 0);
    CHECK(ground_count(pos, itype_cash_card) == 18);
    CHECK(carried_count(you, itype_two_way_radio) == 1);
    CHECK(carried_count(you, itype_light_battery_cell) == 1);
    CHECK(ground_count(pos, itype_two_way_radio) == 0);
    CHECK(ground_count(pos, itype_light_battery_cell) == 0);
}

/// Issue 1499: tainted meat put into a smoking rack from a tile 10 steps away vanished, with a
/// crafting radius of 30. After smoking, the tainted meat was gone too.
/// The test sets PICKUP_RANGE to 30 and puts 1 tainted meat 10 tiles east of the avatar. It runs
/// the calls that smoker_load_food makes after its menus (form_from_map, select_item_component,
/// consume_items, map::add_item on the rack). Then it fires the rack as smoker_activate does
/// and lets the smoke timer run out through map::process_items.
/// The meat must leave the far tile and be in the rack, and after 6 hours the rack must hold
/// dehydrated tainted meat.
TEST_CASE(
    "issue_1499_smoking_rack_keeps_tainted_meat_loaded_from_a_far_tile",
    "[verify_closable][issue_1499]") {
    const auto rack_type = GENERATE(as<std::string>{}, "f_smoking_rack", "f_metal_smoking_rack");
    CAPTURE(rack_type);
    const auto state = rot_test_state(1_hours);
    const auto range = restore_on_out_of_scope(PICKUP_RANGE);
    PICKUP_RANGE = 30;
    auto& here = get_map();
    auto& you = get_avatar();
    const auto rack = you.bub_pos() + tripoint_east;
    const auto far_tile = you.bub_pos() + tripoint_rel_ms(10, 0, 0);
    here.furn_set(rack, furn_str_id(rack_type));
    here.add_item(far_tile, item::spawn(itype_meat_tainted, calendar::turn));
    REQUIRE(carried_count(you, itype_meat_tainted) == 0);
    REQUIRE(ground_count(far_tile, itype_meat_tainted) == 1);

    // The calls of smoker_load_food after the player picks the food and the amount.
    const auto comps = std::vector<item_comp>{item_comp(itype_meat_tainted, 1)};
    auto inv = inventory();
    inv.form_from_map(you.bub_pos(), PICKUP_RANGE, &you);
    const auto selected =
        you.select_item_component(comps, 1, inv, true, is_non_rotten_crafting_component);
    REQUIRE(selected.use_from == usage_from::map);
    auto moved = you.consume_items(selected, 1, is_non_rotten_crafting_component);
    REQUIRE(moved.size() == 1);
    for (auto& food : moved) { here.add_item(rack, std::move(food)); }

    CHECK(ground_count(far_tile, itype_meat_tainted) == 0);
    REQUIRE(ground_count(rack, itype_meat_tainted) == 1);

    // smoker_activate: flag the food and start the 6 hour smoke timer.
    here.furn_set(rack, furn_str_id(rack_type + "_active"));
    for (auto* food : here.i_at(rack)) {
        if (food->has_flag(flag_id("SMOKABLE"))) { food->set_flag(flag_id("PROCESSING")); }
    }
    auto timer = item::spawn(itype_id("fake_smoke_plume"), calendar::turn);
    timer->activate();
    timer->set_counter(to_turns<int>(6_hours));
    here.add_item(rack, std::move(timer));
    calendar::turn += 6_hours;
    here.process_items();

    CHECK(here.furn(rack) == furn_str_id(rack_type));
    CHECK(ground_count(rack, itype_meat_tainted) == 0);
    CHECK(ground_count(rack, itype_dry_meat_tainted) == 1);
}

/// Issue 1587: the avatar was teleported to a bandit NPC that a burning garage hurt, with the
/// debug message "map::unboard_vehicle: vehicle not found". The old blast code took every
/// player-class creature, NPCs too, as the flung player and called g->update_map on it, which
/// moved the reality bubble to the NPC (#6720, fixed by #6721).
/// The test puts an NPC 24 tiles (2 submaps) east of the avatar and sets off a 400 damage
/// explosion next to it. In the new system the blast flings the NPC. In both systems the NPC
/// must take damage, and the avatar position and the map origin must not change.
TEST_CASE(
    "issue_1587_explosion_hurting_an_npc_does_not_move_the_avatar",
    "[verify_closable][issue_1587]") {
    const auto old_explosions = GENERATE(as<std::string>{}, "false", "true");
    CAPTURE(old_explosions);
    clear_all_state();
    const auto cleanup = on_out_of_scope([] { clear_all_state(); });
    const auto opt = override_option("OLD_EXPLOSIONS", old_explosions);
    clear_map();
    auto& you = get_avatar();
    const auto avatar_abs = you.abs_pos();
    const auto avatar_bub = you.bub_pos();
    const auto map_origin = get_map().get_abs_sub();

    auto& bandit = spawn_npc(avatar_bub + tripoint_rel_ms(24, 0, 0), "test_talker");
    // Enough hp to survive the blast, so the new system flings it instead of killing it.
    for (const auto& bp : bandit.get_all_body_parts()) {
        bandit.set_part_hp_max(bp, 5000);
        bandit.set_part_hp_cur(bp, 5000);
    }
    const auto bandit_start = bandit.abs_pos();
    const auto torso = bodypart_id("torso");

    explosion_handler::get_explosion_queue().clear();
    explosion_handler::explosion(
        bandit.bub_pos() + tripoint_west, explosion_data{.damage = 400, .radius = 3.0f}, nullptr);
    explosion_handler::get_explosion_queue().execute();

    REQUIRE(bandit.get_part_hp_cur(torso) < 5000);
    if (old_explosions == "false") { REQUIRE(bandit.abs_pos() != bandit_start); }
    CHECK(you.abs_pos() == avatar_abs);
    CHECK(you.bub_pos() == avatar_bub);
    CHECK(get_map().get_abs_sub() == map_origin);
}

/// Issue 2951: studying a known spell from a book gave "You start regenerating mana!" instead
/// of spell experience. The auto drink zone held a mana potion, and the auto-needs step of the
/// study activity drank it.
/// The avatar is thirsty, has light, knows test_line_spell and studies it with ACT_STUDY_SPELL
/// for 100 turns while an AUTO_DRINK zone holds a flask of a copy of mana_potion_lesser.
/// The potion must stay in the flask, the activity must stay ACT_STUDY_SPELL (drinking assigns
/// ACT_SPELLCASTING), mana must not rise by the potion's 250, and the spell must gain
/// experience. A second section puts a jar of water in the zone instead: the same steps drink
/// it, which shows that the auto-needs step ran.
TEST_CASE(
    "issue_2951_studying_a_spell_does_not_auto_drink_mana_potions",
    "[verify_closable][issue_2951]") {
    clear_all_state();
    zone_manager::reset_manager();
    const auto cleanup = on_out_of_scope([] {
        zone_manager::reset_manager();
        clear_all_state();
    });
    auto& here = get_map();
    auto& you = get_avatar();
    const auto studied = spell_id("test_line_spell");
    you.magic->learn_spell(studied, you, true);
    REQUIRE(you.magic->knows_spell(studied));
    you.magic->set_mana(0);
    you.set_stored_kcal(you.max_stored_kcal());
    you.set_thirst(700);
    you.i_add(item::spawn("atomic_lamp"));
    REQUIRE(character_funcs::can_see_fine_details(you));

    const auto origin = you.abs_pos();
    const auto size = tripoint_rel_ms(3, 3, 0);
    zone_manager::get_manager()
        .add("drink", zone_type_id("AUTO_DRINK"), faction_id("your_followers"), false, true,
             origin - size, origin + size);
    const auto drink_pos = you.bub_pos() + tripoint_east;

    const auto study_for_100_turns = [&]() {
        auto study = std::make_unique<player_activity>(ACT_STUDY_SPELL, to_moves<int>(30_minutes));
        // Same fields as learn_spell_actor::use sets for "study" of a known spell.
        study->str_values = {"", "study"};
        study->values = {0, 0, 0};
        study->name = studied.str();
        you.assign_activity(std::move(study), false);
        for (auto turn = 0; turn < 100 && you.activity && you.activity->id() == ACT_STUDY_SPELL;
             ++turn) {
            you.moves = you.get_speed();
            you.activity->do_turn(you);
        }
    };

    SECTION("mana potion stays in the zone") {
        here.add_item(drink_pos, item::in_its_container(item::spawn(itype_test_mana_potion)));
        REQUIRE(ground_count(drink_pos, itype_flask_glass) == 1);
        const auto xp_before = you.magic->get_spell(studied).xp();

        study_for_100_turns();

        REQUIRE(static_cast<bool>(you.activity));
        CHECK(you.activity->id() == ACT_STUDY_SPELL);
        CHECK(you.activity->id() != ACT_SPELLCASTING);
        CHECK(you.magic->available_mana() < 250);
        CHECK(you.magic->get_spell(studied).xp() > xp_before);
        REQUIRE(ground_count(drink_pos, itype_flask_glass) == 1);
        const auto& flask = **here.i_at(drink_pos).begin();
        REQUIRE_FALSE(flask.is_container_empty());
        CHECK(flask.contents.front().typeId() == itype_test_mana_potion);
        CHECK(flask.contents.front().charges == 1);
    }

    SECTION("water in the same zone is drunk") {
        here.add_item(
            drink_pos, item::in_container(itype_id("jar_3l_glass"), item::spawn("water_clean")));
        const auto water_in_jar = [&]() {
            const auto& jar = **here.i_at(drink_pos).begin();
            return jar.is_container_empty() ? 0 : jar.contents.front().charges;
        };
        const auto water_before = water_in_jar();
        REQUIRE(water_before > 0);

        study_for_100_turns();

        CHECK(water_in_jar() < water_before);
        CHECK(you.get_thirst() < 700);
    }
}

/// Issue 2951, second report: drinking a mana potion that is not in the inventory printed
/// "did not found item mana potion to remove it!" and left the flask at -2/1 potions.
/// The test puts a flask with a copy of mana_potion_lesser next to the avatar and drinks it
/// with avatar_action::eat, as the eat menu does for an item on the ground. The potion casts
/// its spell through ACT_SPELLCASTING. After the cast the flask must be empty and still on the
/// ground, mana must have risen, and no debug message may appear.
TEST_CASE(
    "issue_2951_drinking_a_mana_potion_from_the_ground_empties_the_flask",
    "[verify_closable][issue_2951]") {
    clear_all_state();
    const auto cleanup = on_out_of_scope([] { clear_all_state(); });
    auto& here = get_map();
    auto& you = get_avatar();
    you.magic->set_mana(0);
    you.set_stored_kcal(you.max_stored_kcal() / 2);
    you.set_thirst(200);
    const auto pos = you.bub_pos() + tripoint_east;
    here.add_item(pos, item::in_its_container(item::spawn(itype_test_mana_potion)));
    REQUIRE(ground_count(pos, itype_flask_glass) == 1);
    auto& flask = **here.i_at(pos).begin();
    REQUIRE_FALSE(flask.is_container_empty());
    auto& potion = flask.contents.front();
    REQUIRE(potion.typeId() == itype_test_mana_potion);

    const auto drink_errors = capture_debugmsg_during([&] { avatar_action::eat(you, &potion); });
    CHECK(drink_errors.empty());
    REQUIRE(static_cast<bool>(you.activity));
    REQUIRE(you.activity->id() == ACT_SPELLCASTING);
    const auto cast_errors = capture_debugmsg_during([&] { process_activity(you); });

    CHECK(cast_errors.empty());
    CHECK(you.magic->available_mana() > 0);
    CHECK(ground_count(pos, itype_test_mana_potion) == 0);
    REQUIRE(here.i_at(pos).size() == 1);
    const auto& flask_after = **here.i_at(pos).begin();
    CHECK(flask_after.typeId() == itype_flask_glass);
    CHECK(flask_after.is_container_empty());
}

/// Issue 2951, data part: the Magical Nights potions are mod data, which tests do not load.
/// find_auto_consume skips comestibles with UNSAFE_CONSUME or a use action, and the tests above
/// use a copy of mana_potion_lesser. This reads data/mods/MagicalNights/items/potions.json and
/// checks that every potion there, with its copy-from parents, keeps both.
TEST_CASE(
    "issue_2951_magical_nights_potions_are_unsafe_to_auto_consume",
    "[verify_closable][issue_2951]") {
    struct potion_entry {
        std::string copy_from;
        std::optional<bool> unsafe;
        bool has_use = false;
    };
    auto potions = std::map<std::string, potion_entry>();
    auto fin = std::ifstream(PATH_INFO::moddir() + "MagicalNights/items/potions.json");
    REQUIRE(fin.good());
    auto jsin = JsonIn(fin);
    for (JsonObject jo : jsin.get_array()) {
        jo.allow_omitted_members();
        if (jo.get_string("type") != "COMESTIBLE") { continue; }
        auto entry = potion_entry{
            .copy_from = jo.get_string("copy-from", ""),
            .unsafe = std::nullopt,
            .has_use = jo.has_member("use_action")};
        if (jo.has_array("flags")) {
            const auto flags = jo.get_tags("flags");
            entry.unsafe = flags.contains("UNSAFE_CONSUME");
        }
        potions[jo.get_string("id")] = entry;
    }
    REQUIRE(potions.contains("mana_potion_lesser"));
    REQUIRE(potions.contains("mana_potion"));
    REQUIRE(potions.contains("mana_potion_greater"));

    for (const auto& [id, entry] : potions) {
        CAPTURE(id);
        auto unsafe = entry.unsafe;
        auto has_use = entry.has_use;
        auto parent = entry.copy_from;
        while (!parent.empty() && potions.contains(parent)) {
            const auto& base = potions.at(parent);
            if (!unsafe) { unsafe = base.unsafe; }
            has_use = has_use || base.has_use;
            parent = base.copy_from;
        }
        CHECK(unsafe.value_or(false));
        CHECK(has_use);
    }
}

/// Issue 1509: in the UndeadPeople tileset (gfx/MSX++UnDeadPeopleEdition), dojos, hunting
/// supply stores and recycle centers used the generic city building sprite on the overmap.
/// This reads the tileset's tile_config.json and checks that each of these overmap terrains has
/// its own tile, with a sprite other than the generic_city_building ones.
/// Only the original request is checked. Comments on the issue list more terrains without
/// sprites (central_lab_entrance, bridges, necropolis), and those are still missing.
TEST_CASE(
    "issue_1509_undead_people_overmap_has_sprites_for_dojo_hunting_store_and_recycle_center",
    "[verify_closable][issue_1509]") {
    auto fin = std::ifstream(PATH_INFO::gfxdir() + "MSX++UnDeadPeopleEdition/tile_config.json");
    REQUIRE(fin.good());
    auto jsin = JsonIn(fin);
    auto fg_by_id = std::map<std::string, int>();
    const auto config = jsin.get_object();
    config.allow_omitted_members();
    for (JsonObject sheet : config.get_array("tiles-new")) {
        sheet.allow_omitted_members();
        for (JsonObject tile : sheet.get_array("tiles")) {
            tile.allow_omitted_members();
            if (!tile.has_int("fg")) { continue; }
            const auto fg = tile.get_int("fg");
            if (tile.has_array("id")) {
                for (const std::string id : tile.get_array("id")) { fg_by_id[id] = fg; }
            } else {
                fg_by_id[tile.get_string("id")] = fg;
            }
        }
    }
    REQUIRE(fg_by_id.contains("generic_city_building"));
    REQUIRE(fg_by_id.contains("generic_city_building_no_sidewalk"));
    const auto generic = std::vector<int>{
        fg_by_id.at("generic_city_building"), fg_by_id.at("generic_city_building_no_sidewalk")};

    for (const auto* id :
         {"dojo", "dojo_1", "s_hunting", "recyclecenter", "recyclecenter_1", "recyclecenter_2"}) {
        CAPTURE(id);
        REQUIRE(fg_by_id.contains(id));
        CHECK(std::ranges::find(generic, fg_by_id.at(id)) == generic.end());
    }
    CHECK(fg_by_id.at("dojo") != fg_by_id.at("s_hunting"));
    CHECK(fg_by_id.at("dojo") != fg_by_id.at("recyclecenter"));
    CHECK(fg_by_id.at("s_hunting") != fg_by_id.at("recyclecenter"));
}
