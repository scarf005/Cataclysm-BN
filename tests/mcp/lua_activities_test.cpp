#include "activity_type.h"
#include "avatar.h"
#include "bionics.h"
#include "calendar.h"
#include "cata_utility.h"
#include "catalua.h"
#include "catch/catch.hpp"
#include "debug.h"
#include "game.h"
#include "game/bodypart.h"
#include "game_client/client_memory.h"
#include "input.h"
#include "item.h"
#include "itype.h"
#include "iuse.h"
#include "json.h"
#include "magic/magic.h"
#include "map/map.h"
#include "map/mapdata.h"
#include "map_helpers.h"
#include "mcp/client_screen_support.h"
#include "mcp/lua_use_support.h"
#include "monster.h"
#include "npc.h"
#include "player_activity.h"
#include "player_helpers.h"
#include "safe_reference.h"
#include "state_helpers.h"
#include "type_id.h"

#include <algorithm>
#include <climits>
#include <format>
#include <functional>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

namespace {

const auto carcass = mtype_id("mon_test_carcass");

auto start_state() -> avatar& {
    clear_all_state();
    set_time(calendar::turn_zero + 12_hours);
    auto& you = get_avatar();
    clear_character(you);
    get_map().i_clear(you.bub_pos());
    return you;
}

/// Runs `action` while `keys` answer its prompts. Escape answers the prompts after them. Returns
/// how many keys the prompts read.
auto with_keys(const std::string& keys, const std::function<auto()->void>& action) -> std::size_t {
    const auto screen = client_screen_test::screen_guard{};
    auto reads = std::size_t{0};
    game_client::memory::set_input_provider([&](const int /*timeout*/) {
        const auto key = reads < keys.size() ? static_cast<int>(keys[reads]) : KEY_ESCAPE;
        REQUIRE(++reads < keys.size() + 5);
        return input_event(key, input_event_t::keyboard);
    });
    action();
    game_client::memory::set_input_provider({});
    return reads;
}

auto put_corpse() -> item& {
    auto& here = get_map();
    const auto pos = get_avatar().bub_pos();
    here.add_item(pos, item::make_corpse(carcass));
    auto newest = static_cast<item*>(nullptr);
    for (auto* const it : here.i_at(pos)) {
        if (it->is_corpse()) { newest = it; }
    }
    REQUIRE(newest);
    return *newest;
}

auto count_corpses() -> int {
    const auto here = get_map().i_at(get_avatar().bub_pos());
    return std::ranges::count_if(here, [](const item* it) { return it->is_corpse(); });
}

/// Starts an activity of the avatar with these targets.
auto start(const std::string& type, const int moves, const std::vector<item*>& targets)
    -> player_activity& {
    auto& you = get_avatar();
    auto act = std::make_unique<player_activity>(activity_id(type), moves);
    for (auto* const target : targets) { act->targets.emplace_back(target); }
    you.assign_activity(std::move(act), false);
    return *you.activity;
}

auto turn() -> void {
    auto& you = get_avatar();
    calendar::turn += 1_turns;
    you.moves = you.get_speed();
    you.activity->do_turn(you);
}

auto to_json(const auto& value) -> std::string {
    auto stream = std::ostringstream{};
    auto json = JsonOut(stream);
    json.write(value);
    return stream.str();
}

/// Replace the live activity with what a save would restore before finishing the work.
auto reload_activity(avatar& you) -> void {
    const auto id = you.activity->id();
    auto stream = std::istringstream(to_json(*you.activity));
    auto json = JsonIn(stream);
    you.activity = std::make_unique<player_activity>();
    you.activity->deserialize(json);
    REQUIRE(you.has_activity(id));
}

} // namespace

/// One butchery takes two equal corpses, the last one first. If one of them is gone when its turn
/// comes, the butchery ends and the corpse that is left stays.
TEST_CASE("butchery works on equal corpses and stops at a lost one", "[activity][lua][butchery]") {
    const auto loses_one = GENERATE(false, true);
    CAPTURE(loses_one);
    auto& you = start_state();
    you.set_skill_level(skill_id("survival"), 10);
    you.i_add(item::spawn("test_carver"));
    auto& first = put_corpse();
    auto& last = put_corpse();
    auto& act = start("ACT_BUTCHER", 0, {&first, &last});
    act.index = 1;

    turn();
    REQUIRE(you.has_activity(activity_id("ACT_BUTCHER")));
    CHECK(you.activity->moves_left > 0);
    CHECK(count_corpses() == 2);
    if (loses_one) { last.detach(); }
    process_activity(you);

    CHECK_FALSE(you.has_activity(activity_id("ACT_BUTCHER")));
    CHECK(count_corpses() == (loses_one ? 1 : 0));
}

/// A dissection finds the implant in a corpse. It comes out whole or burnt out, but is not lost.
TEST_CASE("dissection takes the implant out of a corpse", "[activity][lua][butchery]") {
    auto& you = start_state();
    for (const auto* const skill : {"survival", "firstaid", "electronics"}) {
        you.set_skill_level(skill_id(skill), 10);
    }
    you.i_add(item::spawn("test_carver"));
    auto& corpse = put_corpse();
    corpse.put_in(item::spawn("test_bionic"));
    start("ACT_DISSECT", 0, {&corpse}).index = 1;
    process_activity(you);

    CHECK(count_corpses() == 0);
    const auto is_implant = [](const item* it) { return it->is_bionic(); };
    CHECK(std::ranges::count_if(get_map().i_at(you.bub_pos()), is_implant) == 1);
}

/// Without a tool nothing happens to the corpse.
TEST_CASE("butchery without a tool leaves the corpse", "[activity][lua][butchery]") {
    auto& you = start_state();
    auto& corpse = put_corpse();
    start("ACT_BUTCHER", 0, {&corpse}).index = 1;
    process_activity(you);
    CHECK(count_corpses() == 1);
}

/// The menu starts the method of the pressed key on all corpses, and nothing if it is canceled.
TEST_CASE("the butchery menu starts work or nothing", "[activity][lua][butchery]") {
    auto& you = start_state();
    you.i_add(item::spawn("test_carver"));
    auto& first = put_corpse();
    auto& last = put_corpse();
    const auto open = [&] { cata::run_lua_item_menu("BUTCHERY", you, {&first, &last}); };

    with_keys("", open);
    CHECK(you.activity->is_null());
    CHECK(you.activity->targets.empty());

    with_keys("B", open);
    REQUIRE(you.has_activity(activity_id("ACT_BUTCHER")));
    CHECK(you.activity->targets.size() == 2);
}

/// Quartering turns one field dressed corpse into four.
TEST_CASE("quartering gives four corpses", "[activity][lua][butchery]") {
    auto& you = start_state();
    you.i_add(item::spawn("test_carver"));
    auto& corpse = put_corpse();
    corpse.set_flag(flag_id("FIELD_DRESS"));
    start("ACT_QUARTER", 0, {&corpse}).index = 1;
    process_activity(you);
    CHECK(count_corpses() == 4);
}

/// Pulping takes every corpse of a tile. If there is none, it ends without counting one.
TEST_CASE("pulping smashes equal corpses on a tile", "[activity][lua]") {
    const auto has_corpses = GENERATE(true, false);
    auto& you = start_state();
    you.str_max = 20;
    you.reset_stats();
    if (has_corpses) {
        put_corpse();
        put_corpse();
    }
    auto& act = start("ACT_PULP", calendar::INDEFINITELY_LONG, {});
    act.index = 0;
    act.placement = you.abs_pos();
    for (auto turns = 0; turns < 5000 && you.has_activity(activity_id("ACT_PULP")); ++turns) {
        you.set_stamina(you.get_stamina_max());
        turn();
    }
    REQUIRE_FALSE(you.has_activity(activity_id("ACT_PULP")));
    for (const auto* const it : get_map().i_at(you.bub_pos())) {
        if (it->is_corpse()) { CHECK(it->has_flag(flag_id("PULPED"))); }
    }
    CHECK(count_corpses() == (has_corpses ? 2 : 0));
}

/// First aid heals the body part that the activity names and uses up the medicine. Medicine that is
/// lost during the work heals nothing and is reported.
TEST_CASE("first aid heals with its own medicine", "[activity][lua]") {
    const auto loses_it = GENERATE(false, true);
    auto& you = start_state();
    const auto torso = bodypart_id("torso");
    you.set_part_hp_cur(torso, 10);
    auto& medicine = you.i_add(item::spawn("test_salve"));
    const auto gone = safe_reference<item>(medicine);
    start("ACT_FIRSTAID", 100, {&medicine}).str_values.emplace_back("torso");
    if (loses_it) { medicine.detach(); }
    const auto message = capture_debugmsg_during([&] { process_activity(you); });
    CHECK(message.empty() == !loses_it);
    CHECK((you.get_part_hp_cur(torso) > 10) == !loses_it);
    CHECK_FALSE(gone);
}

/// A deaf avatar who knows little about mechanics gives up on a safe. Otherwise it opens.
TEST_CASE("cracking a safe needs hearing", "[activity][lua]") {
    const auto deaf = GENERATE(false, true);
    auto& you = start_state();
    auto& here = get_map();
    const auto pos = you.bub_pos() + point_east;
    here.furn_set(pos, furn_id("f_null"));
    if (deaf) { you.add_effect(efftype_id("deaf"), 1_hours); }
    start("ACT_CRACKING", 200, {}).placement = bub_to_abs(pos);
    process_activity(you);
    CHECK((here.furn(pos) == furn_id("f_safe_c")) == !deaf);
}

/// Reprogramming a robot that dies during the work changes no other robot.
TEST_CASE("a robot override ends when the robot is lost", "[activity][lua]") {
    const auto dies = GENERATE(false, true);
    auto& you = start_state();
    you.set_skill_level(skill_id("computer"), 10);
    you.int_cur = 20;
    auto& robot = spawn_test_monster("mon_eyebot", you.bub_pos() + point_east);
    auto& other = spawn_test_monster("mon_eyebot", you.bub_pos() + point_west);
    robot.friendly = 0;
    other.friendly = 0;
    start("ACT_ROBOT_CONTROL", 300, {}).monsters.emplace_back(g->shared_from(robot));
    if (dies) { robot.die(nullptr); }
    process_activity(you);
    if (!dies) { CHECK(robot.friendly != 0); }
    CHECK(other.friendly == 0);
}

/// Starting a fire where nothing burns stops at once and leaves the avatar idle.
TEST_CASE("a fire needs something to burn", "[activity][lua]") {
    auto& you = start_state();
    auto& here = get_map();
    const auto pos = you.bub_pos() + point_east;
    here.ter_set(pos, ter_id("t_dirt"));
    here.i_clear(pos);
    auto& tool = you.i_add(item::spawn("test_carver"));
    auto& act = start("ACT_START_FIRE", 10000, {});
    act.placement = bub_to_abs(pos);
    act.add_tool(&tool);
    turn();
    CHECK_FALSE(you.has_activity(activity_id("ACT_START_FIRE")));
}

/// After half an hour without sleep the avatar is asked whether to go on. "C" goes on and is not
/// asked again. Escape gets up.
TEST_CASE("trying to sleep asks whether to go on", "[activity][lua]") {
    const auto keeps_trying = GENERATE(true, false);
    auto& you = start_state();
    you.set_fatigue(-1000);
    // The answer not to ask again stays with the character.
    you.remove_value("sleep_query");
    you.add_effect(efftype_id("meth"), 1_hours);
    start("ACT_TRY_SLEEP", 1000000, {});
    calendar::turn = calendar::turn_zero + 12_hours + 30_minutes - 1_turns;
    const auto reads = with_keys(keeps_trying ? "C" : "", turn);
    CHECK(reads > 0);
    CHECK(you.has_activity(activity_id("ACT_TRY_SLEEP")) == keeps_trying);
    if (keeps_trying) {
        calendar::turn = calendar::turn_zero + 13_hours - 1_turns;
        CHECK(with_keys("", turn) == 0);
    }
}

/// An NPC next to the animal it wants to ride gets on. If the animal is gone, it goes back to what
/// it did before.
TEST_CASE("an npc rides the animal it has chosen", "[activity][lua][npc]") {
    const auto is_gone = GENERATE(false, true);
    auto& you = start_state();
    auto& rider = spawn_npc(you.bub_pos() + tripoint(3, 0, 0), "test_talker");
    auto& horse = spawn_test_monster("mon_horse", rider.bub_pos() + point_east);
    horse.friendly = -1;
    rider.chosen_mount = g->shared_from(horse);
    rider.assign_activity(activity_id("ACT_FIND_MOUNT"));
    if (is_gone) { g->remove_zombie(horse); }
    rider.set_moves(100);
    rider.activity->do_turn(rider);
    CHECK(rider.activity->is_null());
    CHECK_FALSE((is_gone && rider.is_mounted()));
    if (!is_gone && rider.can_mount(horse)) { CHECK(rider.is_mounted()); }
}

/// Reloading loads the magazine it was started with and not the one like it.
TEST_CASE("reloading loads its own magazine", "[activity][lua]") {
    const auto loses_ammo = GENERATE(false, true);
    auto& you = start_state();
    auto& loaded = you.i_add(item::spawn("glockmag_test"));
    auto& other = you.i_add(item::spawn("glockmag_test"));
    loaded.ammo_unset();
    other.ammo_unset();
    auto& ammo = you.i_add(item::spawn(loaded.ammo_default(), calendar::turn, 10));
    start("ACT_RELOAD", 100, {&loaded, &ammo}).index = 5;
    if (loses_ammo) { ammo.detach(); }
    const auto message = capture_debugmsg_during([&] { process_activity(you); });
    CHECK(message.empty() == !loses_ammo);
    CHECK(loaded.ammo_remaining() == (loses_ammo ? 0 : 5));
    CHECK(other.ammo_remaining() == 0);
}

/// A sure attempt attaches the mod. A sure failure with a sure risk damages the bow and keeps the
/// mod.
TEST_CASE("attaching a gun mod succeeds or damages the gun", "[activity][lua]") {
    const auto works = GENERATE(true, false);
    auto& you = start_state();
    auto& bow = you.i_add(item::spawn("test_compbow"));
    auto& mod = you.i_add(item::spawn("test_mod_for_bows"));
    const auto damage = bow.damage();
    start("ACT_GUNMOD_ADD", 100, {&bow, &mod}).values = {0, works ? 100 : -1, works ? 0 : 100, 0};
    process_activity(you);
    CHECK(bow.gunmods().size() == (works ? 1 : 0));
    CHECK((bow.damage() > damage) == !works);
}

/// Repairing asks how often to repeat. "2" starts attempts and escape stops the work.
TEST_CASE("repairing asks how often to repeat", "[activity][lua][repair]") {
    const auto goes_on = GENERATE(true, false);
    auto& you = start_state();
    you.set_skill_level(skill_id("fabrication"), 5);
    auto& tool = you.i_add(item::spawn("test_soldering_iron"));
    tool.ammo_set(itype_id("battery"), 10);
    auto& broken = you.i_add(item::spawn("test_ear_plugs"));
    broken.set_damage(1000);
    REQUIRE(tool.get_use("repair_metal"));
    auto& act = start("ACT_REPAIR_ITEM", 0, {&tool, &broken});
    act.str_values.emplace_back("repair_metal");

    const auto reads = with_keys(goes_on ? "2" : "", turn);
    CHECK(reads > 0);
    REQUIRE(you.has_activity(activity_id("ACT_REPAIR_ITEM")) == goes_on);
    if (goes_on) {
        CHECK(you.activity->values.at(0) == 2);
        CHECK(you.activity->moves_left == 1500);
    }
}

/// A tool with a mod-defined action keeps its subtype and target through both prompts.
/// A guaranteed success must spend one component and one charge only when work finishes.
TEST_CASE("a repair tool patches a chosen item", "[iuse][lua][lua_treatment]") {
    auto& you = start_state();
    you.set_skill_level(skill_id("fabrication"), 5);
    auto& tool = you.i_add(item::spawn("test_patch_tool"));
    tool.ammo_set(itype_id("battery"), 10);
    auto& target = you.i_add(item::spawn("test_patch_target"));
    target.set_damage(2000);
    const auto material = itype_id("test_sew_patch");
    you.i_add(item::spawn(material));
    you.i_add(item::spawn(material));
    you.invalidate_crafting_inventory();
    REQUIRE(target.type->repair.contains(tool.typeId()));
    const auto* action = tool.get_use("test_patch");
    REQUIRE(action);
    CHECK(action->get_type() == "test_patch");
    CHECK(action->get_name() == "Repair/Refit Test resin");
    const auto index = you.get_item_position(&tool);
    CHECK(lua_use_test::use({.who = you, .it = tool, .name = "test_patch"}) == 0);
    REQUIRE(you.has_activity(activity_id("ACT_REPAIR_ITEM")));
    CHECK(you.activity->str_values == std::vector<std::string>{"test_patch"});
    CHECK(you.activity->index == index);
    CHECK(you.activity->position == INT_MIN);
    REQUIRE(you.activity->targets.size() == 1);
    CHECK(&*you.activity->targets[0] == &tool);
    const auto keys = with_keys("\n2", turn);
    REQUIRE(keys >= 2);
    reload_activity(you);
    REQUIRE(you.has_activity(activity_id("ACT_REPAIR_ITEM")));
    CHECK(you.activity->moves_left == 500);
    REQUIRE(you.activity->targets.size() == 2);
    CHECK(&*you.activity->targets[1] == &target);
    CHECK(tool.ammo_remaining() == 10);
    REQUIRE(you.amount_of(material) == 2);
    for (auto i = 0; i < 20 && target.damage() == 2000; ++i) { turn(); }
    CHECK(target.damage() == 1000);
    CHECK(you.amount_of(material) == 1);
    CHECK(tool.ammo_remaining() == 9);
}

/// A dressing defers treatment until the selected torso is ready, then returns the used
/// materials with the original birthday, flags and charge count.
TEST_CASE("first aid defers a dressing until completion", "[iuse][lua][lua_treatment]") {
    auto& you = start_state();
    you.set_skill_level(skill_id("firstaid"), 2);
    auto& medicine = lua_use_test::give(you, "test_dressing");
    medicine.set_age(3_hours);
    const auto birthday = medicine.birthday();
    const auto torso = bodypart_str_id("torso");
    you.add_effect(efftype_id("bleed"), 5_minutes, torso);
    you.add_effect(efftype_id("bite"), 5_minutes, torso);
    you.set_part_hp_cur(torso, 10);
    auto lines = std::vector<iteminfo>{};
    medicine.get_use("heal")->dump_info(medicine, lines);
    REQUIRE(lines.size() == 18);
    CHECK(lines[7].sType == "HEAL_ACT");
    CHECK(lines[7].dValue == 9);
    CHECK_FALSE(lines[7].bNewLine);
    CHECK(lines.back().dValue == 600);
    const auto select = lua_use_test::pick(torso->name_as_heading.translated());
    CHECK(
        lua_use_test::use({.who = you, .it = medicine, .name = "heal", .answers = {select}}) == 0);
    reload_activity(you);
    REQUIRE(you.has_activity(activity_id("ACT_FIRSTAID")));
    CHECK(you.activity->moves_total == 200);
    CHECK(you.activity->str_values == std::vector<std::string>{"torso"});
    REQUIRE(you.activity->targets.size() == 1);
    CHECK(&*you.activity->targets[0] == &medicine);
    CHECK(you.get_part_hp_cur(torso) == 10);
    CHECK(medicine.charges == 2);
    CHECK(you.get_moves() == 0);
    process_activity(you);
    CHECK(you.get_part_hp_cur(torso) == 19);
    CHECK(medicine.charges == 1);
    CHECK_FALSE(you.has_effect(efftype_id("bleed"), torso));
    CHECK_FALSE(you.has_effect(efftype_id("bite"), torso));
    CHECK(you.has_effect(efftype_id("took_prozac")));
    CHECK(you.has_effect(efftype_id("bandaged"), torso));
    CHECK(you.has_effect(efftype_id("disinfected"), torso));
    CHECK(you.get_part(torso).get_damage_bandaged() == you.get_part_hp_max(torso) - 19);
    CHECK(you.get_part(torso).get_damage_disinfected() == you.get_part_hp_max(torso) - 19);
    const auto rags = you.items_with([](const item& it) {
        return it.typeId() == itype_id("test_rag");
    });
    REQUIRE(rags.size() == 2);
    for (const auto* rag : rags) {
        CHECK(rag->birthday() == birthday);
        CHECK(rag->has_flag(flag_id("test_lined")));
        CHECK(rag->charges == 3);
    }
}

/// NPCs find treatment from the same JSON and prioritize an essential part without a prompt.
TEST_CASE("an NPC applies a dressing to an essential part", "[iuse][lua][lua_treatment]") {
    start_state();
    auto who = standard_npc("Medic");
    auto& medicine = lua_use_test::give(who, "test_dressing");
    const auto wanted = healing_options{.bandage = true, .infect = true};
    const auto available = who.has_healing_options(wanted);
    CHECK(available.bandage);
    CHECK(available.infect);
    REQUIRE(&who.get_healing_item(wanted) == &medicine);
    const auto head = bodypart_str_id("head");
    const auto arm = bodypart_str_id("arm_l");
    who.mod_part_hp_cur(head, -10);
    who.mod_part_hp_cur(arm, -15);
    who.add_effect(efftype_id("infected"), 5_minutes, head);
    CHECK(lua_use_test::use({.who = who, .it = medicine, .name = "heal"}) == 1);
    CHECK(who.activity->is_null());
    CHECK(who.has_effect(efftype_id("bandaged"), head));
    CHECK_FALSE(who.has_effect(efftype_id("bandaged"), arm));
    CHECK_FALSE(who.has_effect(efftype_id("infected"), head));
    CHECK(who.get_effect_dur(efftype_id("recover")) == 5_minutes);
}

/// A person takes out a bionic. The work ends without the bionic after a sure success.
TEST_CASE("an operation takes a bionic out", "[activity][lua][bionics]") {
    auto& you = start_state();
    const auto bionic = bionic_id("test_bionic");
    you.add_bionic(bionic);
    REQUIRE(you.has_bionic(bionic));
    auto& act = start("ACT_OPERATION", to_moves<int>(20_minutes), {});
    act.values = {1, 50, 0, 10, 0};
    act.str_values = {"uninstall", bionic.str(), "", "false"};
    you.add_effect(efftype_id("under_operation"), 1_hours);

    turn();
    CHECK(you.has_bionic(bionic));
    CHECK(you.has_effect(efftype_id("narcosis")));
    you.activity->moves_left = to_moves<int>(9_minutes);
    turn();
    CHECK_FALSE(you.has_bionic(bionic));
    process_activity(you);
    CHECK_FALSE(you.has_effect(efftype_id("under_operation")));
}

/// An autodoc without its couch fails and hurts the patient.
TEST_CASE("an operation away from the autodoc fails", "[activity][lua][bionics]") {
    auto& you = start_state();
    auto& act = start("ACT_OPERATION", to_moves<int>(20_minutes), {});
    act.values = {1, 50, 0, 10, 0};
    act.str_values = {"install", "test_bionic", "", "true"};
    you.add_effect(efftype_id("under_operation"), 1_hours);
    const auto hp = you.get_part_hp_cur(bodypart_id("torso"));

    turn();
    CHECK_FALSE(you.has_activity(activity_id("ACT_OPERATION")));
    CHECK_FALSE(you.has_effect(efftype_id("under_operation")));
    CHECK(you.has_effect(efftype_id("bleed"), bodypart_str_id("torso")));
    CHECK(you.get_part_hp_cur(bodypart_id("torso")) < hp);
}

/// Studying a known spell gives experience in the light and stops in the dark.
TEST_CASE("studying a spell needs light", "[activity][lua][magic]") {
    const auto lit = GENERATE(true, false);
    auto& you = start_state();
    const auto id = spell_id("test_spell_pew");
    you.magic->learn_spell(id, you, true);
    const auto before = you.magic->get_spell(id).xp();
    if (!lit) { you.add_effect(efftype_id("blind"), 1_hours); }
    auto& act = start("ACT_STUDY_SPELL", to_moves<int>(5_minutes), {});
    act.name = id.str();
    act.values = {0, 0, 0};
    act.str_values = {"", "study"};
    process_activity(you);
    CHECK((you.magic->get_spell(id).xp() > before) == lit);
}

/// The roots need as many turns as the activity says before the trees answer.
TEST_CASE("tree communion starts with rooting", "[activity][lua]") {
    auto& you = start_state();
    start("ACT_TREE_COMMUNION", calendar::INDEFINITELY_LONG, {}).values = {2};
    turn();
    REQUIRE(you.has_activity(activity_id("ACT_TREE_COMMUNION")));
    CHECK(you.activity->values.at(0) == 1);
    turn();
    CHECK(you.activity->values.at(0) == 0);
}

/// An enchanting that C++ ran goes on with its progress, item and furniture.
TEST_CASE("a saved C++ enchanting goes on in Lua", "[activity][lua][enchantment]") {
    auto& you = start_state();
    auto& target = you.i_add(item::spawn("test_rock"));
    const auto text = std::format(
        R"({{"type":"ACT_ENCHANT","actor":{{"actor_type":"ACT_ENCHANT","actor_data":{{)"
        R"("progress":{{"moves_total":9000,"moves_left":700,"idx":1,"total_tasks":1,"targets":)"
        R"([{{"target_name":"Enchant rock","moves_total":9000,"moves_left":700}}]}},)"
        R"("target_obj":{},"furn":"f_null","enchanter_id":"test"}}}},"index":0,"position":0,)"
        R"("coords":[],"coord_set":[],"name":"","targets":[],"placement":[0,0,0],"values":[],)"
        R"("str_values":[],"auto_resume":false,"monsters":[],"tools":[],"moves_total":0,)"
        R"("moves_left":0,"assistants_ids":[]}})",
        to_json(safe_reference<item>(target)));
    auto stream = std::istringstream(text);
    auto json = JsonIn(stream);
    auto act = player_activity{};
    act.deserialize(json);

    REQUIRE(act.id() == activity_id("ACT_ENCHANT"));
    CHECK(act.moves_total == 9000);
    CHECK(act.moves_left == 700);
    CHECK(act.str_values == std::vector<std::string>{"f_null", "test"});
    REQUIRE(act.get_tools().size() == 1);
    CHECK(&*act.get_tools().front() == &target);
}
