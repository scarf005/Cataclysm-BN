#include "activity/tile_work.h"
#include "activity_type.h"
#include "avatar.h"
#include "calendar.h"
#include "catalua/catalua_impl.h"
#include "catalua_sol.h"
#include "catch/catch.hpp"
#include "engine_client/message_feed.h"
#include "game.h"
#include "init.h"
#include "item.h"
#include "json.h"
#include "map/map.h"
#include "map/mapdata.h"
#include "map_helpers.h"
#include "mcp/client_screen_support.h"
#include "messages.h"
#include "monster.h"
#include "player_activity.h"
#include "player_helpers.h"
#include "state_helpers.h"
#include "timed_event.h"
#include "type_id.h"

#include <algorithm>
#include <format>
#include <map>
#include <sstream>
#include <string>
#include <vector>

namespace {

const auto act_boltcut = activity_id("ACT_BOLTCUTTING");
const auto act_dig = activity_id("ACT_DIG");
const auto act_hacksaw = activity_id("ACT_HACKSAW");
const auto act_oxytorch = activity_id("ACT_OXYTORCH");

/// The avatar at the place that the captured saves name.
auto start_state() -> avatar& {
    clear_all_state();
    g->timed_events = timed_event_manager{};
    calendar::turn = calendar::turn_zero + 12_hours;
    auto& you = get_avatar();
    REQUIRE(you.bub_pos() == tripoint_bub_ms(60, 60, 0));
    return you;
}

auto give_tool(const std::string& id, const int charges) -> item& {
    auto& tool = get_avatar().i_add(item::spawn(itype_id(id), calendar::turn));
    if (charges > 0) { tool.ammo_set(tool.ammo_default(), charges); }
    return tool;
}

auto to_json(const auto& value) -> std::string {
    auto stream = std::ostringstream{};
    auto json = JsonOut(stream);
    json.write(value);
    return stream.str();
}

auto load_activity(const std::string& text) -> player_activity& {
    auto stream = std::istringstream(text);
    auto json = JsonIn(stream);
    auto act = std::make_unique<player_activity>();
    act->deserialize(json);
    auto& you = get_avatar();
    you.activity = std::move(act);
    you.activity->init_all_moves(you);
    return *you.activity;
}

auto do_turn() -> void {
    auto& you = get_avatar();
    calendar::turn += 1_turns;
    you.moves = you.get_speed();
    you.activity->do_turn(you);
}

/// What the original C++ engine saved for an activity in progress, around its `data`.
auto actor_save(const std::string& type, const std::string& data) -> std::string {
    return std::format(
        R"({{"type":"{0}","actor":{{"actor_type":"{0}","actor_data":{1}}},"index":0,"position":0,)"
        R"("coords":[],"coord_set":[],"name":"","targets":[],"placement":[0,0,0],"values":[],)"
        R"("str_values":[],"auto_resume":false,"monsters":[],"tools":[],"moves_total":0,)"
        R"("moves_left":0,"assistants_ids":[]}})",
        type, data);
}

auto progress(const std::string& name, const int total, const int left) -> std::string {
    return std::format(
        R"("progress":{{"moves_total":{1},"moves_left":{2},"idx":1,"total_tasks":1,)"
        R"("targets":[{{"target_name":"{0}","moves_total":{1},"moves_left":{2}}}]}})",
        name, total, left);
}

const auto east = tripoint_bub_ms(61, 60, 0);

auto run_lua(const std::string& code) -> std::string {
    auto& lua = DynamicDataLoader::get_instance().lua->lua;
    const auto result = lua.safe_script(code, sol::script_pass_on_error);
    return result.valid() ? "" : result.get<sol::error>().what();
}

// Functions, since the ids have no number before the data is loaded.
auto gate_closed() -> ter_id { return ter_id("test_t_gate_closed"); }
auto gate_open() -> ter_id { return ter_id("test_t_gate_open"); }

/// Puts a gate of two tiles behind a wall that is next to the winch, east of the avatar. Returns
/// the tiles of the gate.
auto put_gate(const std::string& winch, const ter_id& state) -> std::vector<tripoint_bub_ms> {
    auto& here = get_map();
    here.ter_set(east, ter_id(winch));
    const auto wall = east + point_south;
    here.ter_set(wall, ter_id("test_t_gate_wall"));
    const auto gate = std::vector{wall + point_south, wall + point_south + point_south};
    for (const auto& pos : gate) { here.ter_set(pos, state); }
    Messages::clear_messages();
    return gate;
}

/// Examines the winch and answers its question.
auto examine_winch(const std::string& answer) -> void {
    const auto screen = client_screen_test::screen_guard{};
    client_screen_test::open_screen(
        [] { get_map().examine(get_avatar(), east); },
        [&](const auto&) { return client_screen_test::run_action(answer); });
}

/// What the messages say about the gate, in order.
auto gate_messages() -> std::vector<std::string> {
    auto result = std::vector<std::string>{};
    for (const auto& line : Messages::feed_since({})) {
        if (line.text.starts_with("TEST ") || line.text == "Nothing happens.") {
            result.push_back(line.text);
        }
    }
    return result;
}

auto all_are(const std::vector<tripoint_bub_ms>& gate, const ter_id& state) -> bool {
    return std::ranges::all_of(gate, [&](const auto& pos) { return get_map().ter(pos) == state; });
}

} // namespace

/// A cut that C++ ran goes on with its progress, tile and tool, and finishes in Lua. The saves were
/// captured from the last engine that had the C++ code; only the ids of the tools are
/// filled in.
TEST_CASE("a saved C++ cut goes on in Lua", "[activity][lua][tile_work]") {
    struct cut_save {
        activity_id type;
        std::string tool;
        int total;
        int left;
    };
    const auto saved = GENERATE(
        cut_save{act_hacksaw, "test_hacksaw_elec", 60000, 200},
        cut_save{act_boltcut, "test_boltcutter_elec", 500, 300},
        cut_save{act_oxytorch, "test_oxytorch", 900, 700});
    CAPTURE(saved.type.str());
    auto& you = start_state();
    auto& here = get_map();
    here.ter_set(east, ter_id("t_chainfence"));
    auto& tool = give_tool(saved.tool, 100);
    const auto charges = tool.ammo_remaining();

    const auto& act = load_activity(actor_save(
        saved.type.str(),
        std::format(R"({{{},"target":[61,60,0],"tool":{}}})",
                    progress("chain link fence", saved.total, saved.left),
                    to_json(safe_reference<item>(tool)))));

    REQUIRE(act.id() == saved.type);
    CHECK(act.moves_total == saved.total);
    CHECK(act.moves_left == saved.left);
    CHECK(act.name == "chain link fence");
    CHECK(act.placement == bub_to_abs(east));
    REQUIRE(act.get_tools().size() == 1);
    CHECK(&*act.get_tools().front() == &tool);
    process_activity(you);
    CHECK(here.ter(east) != ter_id("t_chainfence"));
    CHECK(tool.ammo_remaining() < charges);
}

/// The same for a dig, whose two tiles, terrain and spoil come from four fields.
TEST_CASE("a saved C++ dig goes on in Lua", "[activity][lua][tile_work]") {
    const auto channel = GENERATE(false, true);
    auto& you = start_state();
    auto& here = get_map();
    here.ter_set(you.bub_pos(), ter_id("t_dirt"));
    const auto result = std::string(channel ? "t_water_moving_sh" : "t_pit_shallow");

    const auto& act = load_activity(actor_save(
        channel ? "ACT_DIG_CHANNEL" : "ACT_DIG",
        std::format(
            R"({{{},"moves":150000,"location":[60,60,0],"result_terrain":"{}",)"
            R"("byproducts_location":[61,60,0],"byproducts_item_group":"digging_soil_loam_200L"}})",
            progress("dirt", 150000, 1000), result)));

    CHECK(act.moves_total == 150000);
    CHECK(act.moves_left == 1000);
    CHECK(act.coords == std::vector{bub_to_abs(you.bub_pos()), bub_to_abs(east)});
    CHECK(act.str_values == std::vector<std::string>{result, "digging_soil_loam_200L"});
    process_activity(you);
    CHECK(here.ter(you.bub_pos()) == ter_id(result));
    CHECK_FALSE(here.i_at(east).empty());
}

/// The same for the gate, the lock and the card reader. A lock can be picked by an item or by a
/// bionic, which the save holds as a whole item.
TEST_CASE("a saved C++ gate, lock or hack goes on in Lua", "[activity][lua][tile_work]") {
    auto& you = start_state();
    auto& here = get_map();
    SECTION("gate") {
        here.ter_set(east, ter_id("t_gates_mech_control"));
        here.ter_set(east + point_south, ter_id("t_wall"));
        const auto door = east + point_south + point_south;
        here.ter_set(door, ter_id("t_door_metal_locked"));
        load_activity(actor_save(
            "ACT_TOGGLE_GATE",
            std::format(R"({{{},"moves":1800,"placement":[61,60,0]}})",
                        progress("gate", 1800, 1500))));
        process_activity(you);
        CHECK(here.ter(door) != ter_id("t_door_metal_locked"));
    }
    SECTION("lock and item") {
        you.set_skill_level(skill_id("mechanics"), 20);
        here.ter_set(east, ter_id("t_door_locked"));
        auto& pick = give_tool("test_lockpick", 0);
        const auto& act = load_activity(actor_save(
            "ACT_LOCKPICK",
            std::format(
                R"({{{},"moves_total":23600,"lockpick":{},"fake_lockpick":{{"typeid":"null",)"
                R"("melee_damage_bonus":[],"ranged_damage_bonus":[]}},"target":{}}})",
                progress("closed wood door", 23600, 400), to_json(safe_reference<item>(pick)),
                to_json(bub_to_abs(east)))));
        CHECK(act.placement == bub_to_abs(east));
        process_activity(you);
        CHECK(here.ter(east) == ter_id("t_door_c"));
    }
    SECTION("lock and bionic") {
        here.ter_set(east, ter_id("t_door_locked"));
        load_activity(actor_save(
            "ACT_LOCKPICK",
            std::format(
                R"({{{},"moves_total":500,"lockpick":0,"fake_lockpick":)"
                R"({{"typeid":"test_bionic_lockpick","bday":43200,"item_vars":)"
                R"({{"magazine_converted":"1"}},"melee_damage_bonus":[],"ranged_damage_bonus":[]}},)"
                R"("target":{}}})",
                progress("closed wood door", 500, 384), to_json(bub_to_abs(east)))));
        process_activity(you);
        CHECK(here.ter(east) == ter_id("t_door_c"));
    }
    SECTION("hack") {
        const auto bionic = GENERATE(false, true);
        here.ter_set(east, ter_id("t_card_science"));
        const auto& act = load_activity(actor_save(
            "ACT_HACKING",
            std::format(R"({{{},"using_bionic":{}}})", progress("", 30000, 29607), bionic)));
        CHECK(act.moves_left == 29607);
        CHECK(act.values == std::vector<int>{bionic});
    }
}

/// Saves without the progress of the actor cannot go on. They end instead of failing to load.
TEST_CASE("a saved C++ activity without progress is cancelled", "[activity][lua][tile_work]") {
    start_state();
    const auto* const data = GENERATE("null", R"({"using_bionic":true})");
    CHECK(
        load_activity(actor_save("ACT_HACKING", data)).id() == activity_id("ACT_MIGRATION_CANCEL"));
}

/// Saving in the middle keeps the progress, tile and tool, and the loaded work ends as usual.
TEST_CASE("a cut survives a save in the middle", "[activity][lua][tile_work]") {
    auto& you = start_state();
    auto& here = get_map();
    here.ter_set(east, ter_id("t_chainfence"));
    auto& tool = give_tool("test_boltcutter_elec", 100);
    tile_work::start_cut(you, {.type = act_boltcut, .kind = "boltcut", .pos = east, .tool = tool});
    do_turn();
    const auto left = you.activity->moves_left;
    REQUIRE(left < you.activity->moves_total);

    const auto& act = load_activity(to_json(*you.activity));

    CHECK(act.moves_left == left);
    CHECK(act.placement == bub_to_abs(east));
    REQUIRE(act.get_tools().size() == 1);
    CHECK(&*act.get_tools().front() == &tool);
    process_activity(you);
    CHECK(here.ter(east) != ter_id("t_chainfence"));
}

/// Two equal fences side by side: a cut of one must not take over the progress of the other, and
/// must leave the other standing.
TEST_CASE("work on one of two equal tiles stays there", "[activity][lua][tile_work]") {
    auto& you = start_state();
    auto& here = get_map();
    const auto other = east + point_south;
    here.ter_set(east, ter_id("t_chainfence"));
    here.ter_set(other, ter_id("t_chainfence"));
    auto& tool = give_tool("test_hacksaw_elec", 100);
    auto& second_tool = give_tool("test_hacksaw_elec", 100);
    const auto cut = [&](const activity_id& type, const tripoint_bub_ms& pos, item& with) {
        const auto* const kind = type == act_boltcut ? "boltcut" : "hacksaw";
        tile_work::start_cut(you, {.type = type, .kind = kind, .pos = pos, .tool = with});
    };
    const auto type = GENERATE(act_hacksaw, act_boltcut);
    CAPTURE(type.str());
    cut(type, east, tool);
    do_turn();
    const auto left = you.activity->moves_left;
    you.cancel_activity();

    SECTION("the other tile") {
        cut(type, other, tool);
        CHECK(you.activity->moves_left == you.activity->moves_total);
        CHECK(you.activity->placement == bub_to_abs(other));
        you.activity->moves_left = 100;
        process_activity(you);
        CHECK(here.ter(east) == ter_id("t_chainfence"));
        CHECK(here.ter(other) != ter_id("t_chainfence"));
    }
    SECTION("the same tile") {
        cut(type, east, tool);
        CHECK(you.activity->moves_left == left);
        you.activity->moves_left = 100;
        process_activity(you);
        CHECK(here.ter(east) != ter_id("t_chainfence"));
        CHECK(here.ter(other) == ter_id("t_chainfence"));
    }
    SECTION("the same tile with an equal tool") {
        // The bolt cutters must be the same ones. Any hacksaw continues, with the first one.
        cut(type, east, second_tool);
        const auto resumed = type == act_hacksaw;
        CHECK((you.activity->moves_left == left) == resumed);
        CHECK(&*you.activity->get_tools().front() == (resumed ? &tool : &second_tool));
    }
}

/// A dig goes on only for the same tile and the same tile for the spoil.
TEST_CASE("a dig resumes only with both tiles unchanged", "[activity][lua][tile_work]") {
    auto& you = start_state();
    const auto pos = bub_to_abs(you.bub_pos());
    const auto dig = [&](const tripoint_abs_ms& deposit) {
        auto act = std::make_unique<player_activity>(act_dig, 100000, -1, INT_MIN, "dirt");
        act->coords = {pos, deposit};
        act->str_values = {"t_pit_shallow", "digging_soil_loam_200L"};
        you.assign_activity(std::move(act));
    };
    dig(bub_to_abs(east));
    do_turn();
    const auto left = you.activity->moves_left;
    REQUIRE(left < 100000);
    you.cancel_activity();
    const auto same = GENERATE(true, false);
    dig(same ? bub_to_abs(east) : pos);
    CHECK(you.activity->moves_left == (same ? left : 100000));
}

/// An empty tool stops the work, which goes on once it is charged. Before, a tool that vanished
/// crashed the game; now the work ends, and new work on the tile starts afresh.
TEST_CASE("a cut stops when its tool is empty or gone", "[activity][lua][tile_work]") {
    auto& you = start_state();
    auto& here = get_map();
    here.ter_set(east, ter_id("t_chainfence"));
    auto& tool = give_tool("test_boltcutter_elec", 2);
    const auto cut = [&](item& with) {
        tile_work::
            start_cut(you, {.type = act_boltcut, .kind = "boltcut", .pos = east, .tool = with});
    };
    cut(tool);
    SECTION("empty") {
        do_turn();
        do_turn();
        REQUIRE(*you.activity);
        do_turn();
        CHECK_FALSE(*you.activity);
        REQUIRE(you.backlog.size() == 1);
        const auto left = you.backlog.front()->moves_left;
        tool.ammo_set(tool.ammo_default(), 100);
        cut(tool);
        CHECK(you.activity->moves_left == left);
        process_activity(you);
        CHECK(here.ter(east) != ter_id("t_chainfence"));
    }
    SECTION("gone") {
        do_turn();
        tool.detach();
        do_turn();
        CHECK_FALSE(*you.activity);
        CHECK(here.ter(east) == ter_id("t_chainfence"));
    }
    SECTION("gone while the work waits") {
        do_turn();
        you.cancel_activity();
        tool.detach();
        cut(give_tool("test_boltcutter_elec", 100));
        CHECK(you.activity->moves_left == you.activity->moves_total);
    }
}

/// A tile that turned into something the tool cannot cut stays as it is; one that turned into
/// something else it can cut is cut as what it is now.
TEST_CASE("a cut ends by what the tile is then", "[activity][lua][tile_work]") {
    auto& you = start_state();
    auto& here = get_map();
    here.ter_set(east, ter_id("t_chainfence"));
    auto& tool = give_tool("test_boltcutter_elec", 100);
    tile_work::start_cut(you, {.type = act_boltcut, .kind = "boltcut", .pos = east, .tool = tool});
    do_turn();
    SECTION("vanished") {
        here.ter_set(east, ter_id("t_dirt"));
        process_activity(you);
        CHECK(here.ter(east) == ter_id("t_dirt"));
        CHECK(here.i_at(east).empty());
    }
    SECTION("changed") {
        const auto gate = ter_id("t_chaingate_l");
        here.ter_set(east, gate);
        process_activity(you);
        CHECK(here.ter(east) == gate->boltcut->result().id());
    }
}

/// The new functions say which option they do not know. One police call waits at a time.
TEST_CASE("tile work bindings check their options", "[activity][lua][tile_work]") {
    auto& you = start_state();
    CHECK(run_lua("gapi.get_map():scatter_item_group({ grup = 'grave' })")
              .contains("Map:scatter_item_group: unknown option 'grup'"));
    CHECK(run_lua("gapi.add_timed_event({ type = 'wanted', onse = true })")
              .contains("gapi.add_timed_event: unknown option 'onse'"));
    const auto call = std::string(
        "gapi.add_timed_event({ type = 'wanted', delay = TimeDuration.from_minutes(30),"
        " pos = gapi.get_avatar():abs_pos():to_sm(), once = true })");
    CHECK(run_lua(call) == "");
    const auto* const event = g->timed_events.get(TIMED_EVENT_WANTED);
    REQUIRE(event);
    CHECK(event->map_point == you.abs_sm_pos());
    calendar::turn += 1_minutes;
    CHECK(run_lua(call) == "");
    CHECK(g->timed_events.next_event_time() == calendar::turn + 29_minutes);
}

/// The handle turns for many turns, and the gate moves only at the end.
TEST_CASE("a gate opens and closes after its handle turned", "[examine][lua][tile_work][gate]") {
    auto& you = start_state();
    const auto opens = GENERATE(true, false);
    CAPTURE(opens);
    const auto before = opens ? gate_closed() : gate_open();
    const auto gate = put_gate("test_t_gate_winch", before);
    examine_winch("YES");
    REQUIRE(you.activity->id() == activity_id("ACT_TOGGLE_GATE"));
    CHECK(you.activity->moves_total == 1800);
    CHECK(gate_messages() == std::vector<std::string>{"TEST handle turns"});
    do_turn();
    CHECK(all_are(gate, before));

    SECTION("to the end") {
        auto turns = 1;
        for (; *you.activity && turns < 100; ++turns) { do_turn(); }
        CHECK(turns > 10);
        CHECK(turns < 25);
        CHECK(all_are(gate, opens ? gate_open() : gate_closed()));
        CHECK(
            gate_messages()
            == std::vector<
                std::string>{"TEST handle turns", opens ? "TEST gate opens" : "TEST gate closes"});
    }
    SECTION("over a save") {
        const auto left = you.activity->moves_left;
        CHECK(load_activity(to_json(*you.activity)).moves_left == left);
        process_activity(you);
        CHECK(all_are(gate, opens ? gate_open() : gate_closed()));
    }
    SECTION("until the avatar stops") {
        you.cancel_activity();
        CHECK_FALSE(*you.activity);
        CHECK(all_are(gate, before));
        CHECK(gate_messages() == std::vector<std::string>{"TEST handle turns"});
    }
}

TEST_CASE(
    "a winch without a gate turns before nothing happens", "[examine][lua][tile_work][gate]") {
    auto& you = start_state();
    get_map().ter_set(east, ter_id("test_t_gate_winch"));
    Messages::clear_messages();
    SECTION("yes") {
        examine_winch("YES");
        CHECK(gate_messages() == std::vector<std::string>{"TEST handle turns"});
        REQUIRE(*you.activity);
        process_activity(you);
        CHECK(gate_messages() == std::vector<std::string>{"TEST handle turns", "Nothing happens."});
    }
    SECTION("no") {
        examine_winch("NO");
        CHECK_FALSE(*you.activity);
        CHECK(gate_messages().empty());
    }
}

/// The gate stays open as a whole if one of its tiles cannot close.
TEST_CASE("a soft gate stops for what is in the way", "[examine][lua][tile_work][gate]") {
    auto& you = start_state();
    const auto gate = put_gate("test_t_gate_soft_winch", gate_open());
    SECTION("a creature") { spawn_test_monster("mon_test_bash", gate.back()); }
    SECTION("an item") {
        get_map().add_item(gate.back(), item::spawn(itype_id("test_rock"), calendar::turn));
    }
    examine_winch("YES");
    process_activity(you);
    CHECK(all_are(gate, gate_open()));
    CHECK(gate_messages() == std::vector<std::string>{"TEST handle turns", "TEST gate is stuck"});
}

/// A gate that hits hard does not stop for items.
TEST_CASE("a hard gate closes over an item", "[examine][lua][tile_work][gate]") {
    auto& you = start_state();
    const auto gate = put_gate("test_t_gate_winch", gate_open());
    get_map().add_item(gate.back(), item::spawn(itype_id("test_rock"), calendar::turn));
    examine_winch("YES");
    process_activity(you);
    CHECK(all_are(gate, gate_closed()));
    CHECK(gate_messages() == std::vector<std::string>{"TEST handle turns", "TEST gate closes"});
}

/// An activity type cannot compare what does not exist.
TEST_CASE("resume_if_same rejects unknown parts", "[activity][lua][tile_work]") {
    CHECK(player_activity::is_comparable_part("coords"));
    auto stream = std::istringstream(
        R"({"id":"ACT_TEST_PARTS","type":"activity_type","verb":"testing","resume_if_same":["tile"]})");
    auto json = JsonIn(stream);
    CHECK_THROWS_WITH(
        activity_type::load(json.get_object()), Catch::Contains("unknown part 'tile'"));
}
