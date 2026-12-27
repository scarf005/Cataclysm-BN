#include "avatar.h"
#include "calendar.h"
#include "cata_utility.h"
#include "catacharset.h"
#include "catalua/catalua_impl.h"
#include "catalua_sol.h"
#include "catch/catch.hpp"
#include "character.h"
#include "engine_client/calculation.h"
#include "engine_client/engine_client_panels.h"
#include "event/records.h"
#include "event/records_store.h"
#include "filesystem.h"
#include "fresh_world.h"
#include "fstream_utils.h"
#include "game.h"
#include "init.h"
#include "item.h"
#include "map/map.h"
#include "mongroup.h"
#include "morale_store.h"
#include "morale_types.h"
#include "overmap/overmapbuffer.h"
#include "overmap/overmapbuffer_registry.h"
#include "state_helpers.h"
#include "type_id.h"
#include "world.h"
#include "worldfactory.h"

#include <nlohmann/json.hpp>
#include <optional>
#include <ostream>
#include <sstream>
#include <string>
#include <vector>

namespace {

using nlohmann::json;

/// A new character in a world of its own, without records.
struct new_records {
    new_records() {
        get_avatar().set_save_id("records_" + get_pid_string());
        see_own_land();
        records::clear();
    }
    new_records(const new_records&) = delete;
    auto operator=(const new_records&) -> new_records& = delete;
    ~new_records() {
        records::clear();
        clear_all_state();
    }
    static auto diary_file() -> std::string {
        return base64_encode(get_avatar().get_save_id() + "_diary") + ".json";
    }

    format_world place{save_format::V2_COMPRESSED_SQLITE3};
};

/// What the server has for the next save.
auto on_server() -> json {
    return g->get_active_world()
        ->request("records_store.open", {{"player", base64_encode(get_avatar().get_save_id())}})
        .result;
}

auto as_json(const records::pieces& now) -> json {
    return {{"diary", now.diary}, {"log", now.log}, {"lines", now.lines}};
}

/// The three files of the save folder in the same form. A missing one counts as an empty one.
auto on_disk() -> json {
    auto& world = *g->get_active_world();
    auto log = std::ostringstream{};
    auto lines = std::ostringstream{};
    auto diary = std::ostringstream{};
    world.read_from_player_file(".log", [&](std::istream& in) { log << in.rdbuf(); });
    world.read_from_player_file(".log.jsonl", [&](std::istream& in) { lines << in.rdbuf(); });
    world.read_from_file(new_records::diary_file(), [&](std::istream& in) { diary << in.rdbuf(); });
    return {{"diary", diary.str()}, {"log", log.str()}, {"lines", lines.str()}};
}

const auto nothing = json{{"diary", ""}, {"log", ""}, {"lines", ""}};

} // namespace

/// The server writes the files with the commit. The engine must not send other ones, so the commit
/// with a foreign log fails as a whole. No world-only commit may pick up its records.
TEST_CASE("the server writes the records with the save", "[records_store][save]") {
    const auto fixture = new_records();
    auto& world = *g->get_active_world();
    REQUIRE(records_store::open());
    CHECK(on_server() == nothing);
    records::remember("portal_survived");
    const auto now = as_json(records::save());
    REQUIRE_FALSE(now.at("lines").get<std::string>().empty());
    records_store::set(records::saved());
    CHECK(on_server() == now);
    CHECK(on_disk() == nothing);

    world.start_save_tx();
    world.write_to_player_file(".log", [](std::ostream& out) { out << "foreign"; });
    CHECK_THROWS(world.commit_save_tx());
    CHECK_FALSE(world.is_save_tx_active());
    CHECK(on_disk() == nothing);

    world.start_save_tx();
    world.commit_save_tx();
    CHECK(on_disk() == nothing);
    REQUIRE(g->save(false));
    CHECK(on_disk() == now);
}

/// Block a full save after the records have been sent. Travel saves only the world. All three
/// files must wait for a successful character save, including the new diary page.
TEST_CASE("travel after a failed save leaves the records alone", "[records_store][save]") {
    const auto fixture = new_records();
    auto& world = *g->get_active_world();
    const auto origin = player_reality_bubble_origin();
    const auto other = dimension_id("records_other");
    const auto diary = engine_client::diary_panel({});
    REQUIRE(diary.has_value());
    REQUIRE(
        engine_client::diary_panel(
            {.screen_id = json::parse(*diary).at("screen_id"), .action = "NEW_PAGE"})
            .has_value());
    records::remember("portal_survived");
    const auto pending = as_json(records::save());
    for (const auto& file : pending) { REQUIRE_FALSE(file.get<std::string>().empty()); }

    const auto path = world.info->folder_path() + "/lua_state.json";
    REQUIRE(assure_dir_exist(path));
    CHECK_FALSE(g->save(false));
    REQUIRE(remove_directory(path));
    REQUIRE(on_server() == pending);
    REQUIRE_FALSE(world.is_save_tx_active());
    CHECK(on_disk() == nothing);
    REQUIRE(g->travel_to_dimension(other, world_type_id("default"), std::nullopt, origin));
    CHECK(records_store::is_held());
    CHECK(on_disk() == nothing);
    REQUIRE(g->travel_to_dimension(dimension_id(), world_type_id(), std::nullopt, origin));
    CHECK(on_disk() == nothing);
    REQUIRE(g->save(false));
    CHECK(on_disk() == pending);
    g->delete_dimension(other);
}

/// Edit the memorial outside the open session. Neither travel after a failed save nor a Lua
/// hook may make those bytes the baseline for a retry.
TEST_CASE("external records edits survive travel and save hooks", "[records_store][save][lua]") {
    const auto fixture = new_records();
    auto& world = *g->get_active_world();
    records::remember("portal_survived");
    REQUIRE(g->save(false));
    const auto saved = on_disk();
    const auto path =
        world.info->folder_path() + "/" + base64_encode(get_avatar().get_save_id()) + ".log";
    REQUIRE(write_to_file(path, [](std::ostream& out) { out << "external"; }));
    auto edited = saved;
    edited["log"] = "external";
    REQUIRE(on_disk() == edited);

    SECTION("a world-only save leaves the conflict for the character save") {
        records::remember("hibernates");
        REQUIRE_FALSE(g->save(false));
        const auto other = dimension_id("records_other");
        const auto origin = player_reality_bubble_origin();
        REQUIRE(g->travel_to_dimension(other, world_type_id("default"), std::nullopt, origin));
        CHECK(on_disk() == edited);
        REQUIRE(g->travel_to_dimension(dimension_id(), world_type_id(), std::nullopt, origin));
        CHECK(on_server() == saved);
    }
    SECTION("a hook changes the character while the transaction is open") {
        auto& lua = DynamicDataLoader::get_instance().lua->lua;
        auto hooks = lua["game"]["hooks"].get<sol::table>();
        const auto previous = hooks["on_game_save"].get<sol::object>();
        const auto restore = on_out_of_scope([&] { hooks["on_game_save"] = previous; });
        REQUIRE(lua.safe_script(R"(
            game.hooks.on_game_save = { function()
                gapi.remember("hibernates")
                local hour = TimeDuration.from_minutes(60)
                gapi.get_avatar():add_morale(MoraleTypeDataId.new("morale_food_good"), 30, 100, hour, hour, false)
            end }
        )")
                    .valid());
        CHECK_FALSE(g->save(false));
        // Two equal, uncapped food bonuses combine as floor(sqrt(30 * 30 + 30 * 30)).
        CHECK(get_avatar().get_morale(MORALE_FOOD_GOOD) == 42);
        CHECK(records::saved().lines.contains("hibernates"));
        CHECK(on_server() == saved);
    }
    CHECK_FALSE(world.is_save_tx_active());
    CHECK(records_store::is_held());
    CHECK_FALSE(g->save(false));
    CHECK(on_disk() == edited);
    REQUIRE(write_to_file(path, [&](std::ostream& out) {
        out << saved.at("log").get<std::string>();
    }));
    REQUIRE(g->save(false));
    CHECK(on_disk() == as_json(records::saved()));
    CHECK(records::saved().lines.contains("hibernates"));
}

/// The save of the player goes through the same path. A save that cannot start leaves the files as
/// they were, and the next save has the lines from before and after the failure.
TEST_CASE("a saved game leaves its records to the server", "[records_store][save]") {
    const auto fixture = new_records();
    auto& world = *g->get_active_world();
    records::remember("portal_survived");
    REQUIRE(g->save(false));
    CHECK(records_store::is_held());
    const auto first = as_json(records::saved());
    CHECK(on_disk() == first);

    records::remember("hibernates");
    world.start_save_tx();
    CHECK_FALSE(g->save(false));
    world.rollback_save_tx();
    CHECK(on_disk() == first);

    records::remember("toxic_reaction");
    REQUIRE(g->save(false));
    const auto last = as_json(records::saved());
    CHECK(on_disk() == last);
    CHECK(last.at("lines").get<std::string>().contains("hibernates"));
    CHECK(last.at("lines").get<std::string>().contains("toxic_reaction"));

    // A load takes them up again from the save.
    world.reopen();
    REQUIRE(g->load(save_t::from_save_id(get_avatar().get_save_id())));
    CHECK(records_store::is_held());
    CHECK(as_json(records::save()) == last);
}

/// A game that failed to start is made again under the same name. The server also lets go of a
/// dead character. Neither may leave its records to the next one.
TEST_CASE("records end with a failed start and with the character", "[records_store][save]") {
    const auto fixture = new_records();
    auto& world = *g->get_active_world();
    REQUIRE(records_store::open());
    records::remember("portal_survived");
    records_store::set(records::save());
    if (GENERATE(true, false)) {
        records_store::discard();
    } else {
        world.release_player_db();
    }
    CHECK_FALSE(records_store::is_held());
    world.start_save_tx();
    world.commit_save_tx();
    CHECK(on_disk() == nothing);
    REQUIRE(records_store::open());
    CHECK(on_server() == nothing);
}

/// Opening the records sends all three files in one reply. Use the real channel above its usual
/// 4 MiB limit and check the entire log without printing it on failure.
TEST_CASE("records open returns a large memorial log", "[records_store][calculation]") {
    const auto fixture = new_records();
    const auto log = std::string(4 * 1024 * 1024 + 1, 'x');
    REQUIRE(records_store::open());
    records_store::set({.log = log});
    const auto reply = on_server();
    CHECK((reply.at("log").get_ref<const std::string&>() == log));
}

/// The server moves the records with the player. Check the engine's owner before another save
/// could reopen the files under their new name.
TEST_CASE("records follow a renamed player immediately", "[records_store][save]") {
    const auto fixture = new_records();
    auto& you = get_avatar();
    records::remember("portal_survived");
    REQUIRE(g->save(false));
    const auto before = on_server();
    const auto name = you.get_save_id() + "_renamed";
    REQUIRE(g->get_active_world()->rename_player(you.get_save_id(), name));
    you.set_save_id(name);
    CHECK(records_store::is_held());
    CHECK(on_server() == before);
}

/// Call the real effect and clothing bindings with and without pcall. A downed character must
/// go prone on the first call and put on the gown on the second. Both changes must survive reload.
TEST_CASE(
    "save hooks finish character changes in the same save",
    "[records_store][morale_store][save][lua]") {
    const auto fixture = new_records();
    auto& world = *g->get_active_world();
    auto& you = get_avatar();
    const auto downed = efftype_id("downed");
    const auto gown = itype_id("test_ballgown");
    auto& dress = you.i_add(item::spawn(gown));
    REQUIRE_FALSE(you.has_effect(downed));
    REQUIRE(you.get_movement_mode() != CMM_PRONE);
    REQUIRE_FALSE(you.is_wearing(gown));
    const auto before = you.get_morale_level();
    REQUIRE(records_store::open());
    REQUIRE(morale_store::open());
    const auto protect = GENERATE(false, true);
    CAPTURE(protect);
    {
        auto& lua = DynamicDataLoader::get_instance().lua->lua;
        auto hooks = lua["game"]["hooks"].get<sol::table>();
        const auto previous = hooks["on_game_save"].get<sol::object>();
        const auto restore = on_out_of_scope([&] { hooks["on_game_save"] = previous; });
        const auto script = lua.safe_script(R"(
            return function(dress, protect)
                local result = { calls = 0 }
                local function call(fn, ...)
                    if protect then
                        local ok, value = pcall(fn, ...)
                        return ok and value ~= false
                    end
                    return fn(...) ~= false
                end
                game.hooks.on_game_save = {
                    function()
                        result.calls = result.calls + 1
                        if result.calls ~= 1 then return end
                        local you = gapi.get_avatar()
                        local hour = TimeDuration.from_minutes(60)
                        result.effect = call(you.add_effect, you, EffectTypeId.new("downed"), hour)
                    end,
                    function()
                        if result.calls ~= 2 then return end
                        local you = gapi.get_avatar()
                        result.worn = call(you.wear, you, dress, false)
                    end
                }
                return result
            end
        )");
        REQUIRE(script.valid());
        const auto result = script.get<sol::function>()(&dress, protect).get<sol::table>();
        REQUIRE(g->save(false));
        CHECK(result.get<int>("calls") == 2);
        CHECK(result.get_or("effect", false));
        CHECK(result.get_or("worn", false));
    }
    const auto check = [&] {
        CHECK(you.has_effect(downed));
        CHECK(you.get_movement_mode() == CMM_PRONE);
        CHECK(you.is_wearing(gown));
        CHECK(you.get_morale_level() > before);
        CHECK(you.check_and_recover_morale());
        CHECK(records_store::is_held());
        // Flush the removal before closing this world. Only this session saw the gown go on.
        auto removed = std::vector<detached_ptr<item>>{};
        REQUIRE(you.takeoff(you.i_at(-2), &removed));
        CHECK(you.get_morale_level() == before);
    };
    check();
    world.reopen();
    REQUIRE(g->load(save_t::from_save_id(you.get_save_id())));
    check();
}

/// Direct morale and memorial edits also belong to this save. The world transaction stays
/// open throughout the hook, so neither a nested save nor a horde edit can slip through.
TEST_CASE(
    "save hooks update the character inside the transaction",
    "[records_store][morale_store][save][lua]") {
    const auto fixture = new_records();
    auto& world = *g->get_active_world();
    auto& you = get_avatar();
    you.add_morale(MORALE_FOOD_GOOD, 20, 100, 1_hours, 30_minutes);
    REQUIRE(g->save(false));
    {
        auto& lua = DynamicDataLoader::get_instance().lua->lua;
        auto hooks = lua["game"]["hooks"].get<sol::table>();
        const auto previous = hooks["on_game_save"].get<sol::object>();
        const auto restore = on_out_of_scope([&] { hooks["on_game_save"] = previous; });
        const auto script = lua.safe_script(R"(
            game.hooks.on_game_save = { function()
                local you = gapi.get_avatar()
                local food = MoraleTypeDataId.new("morale_food_good")
                local hour = TimeDuration.from_minutes(60)
                you:rem_morale(food)
                you:clear_morale()
                you:add_morale(food, 30, 100, hour, hour, false)
                gapi.remember("hibernates")
            end }
        )");
        REQUIRE(script.valid());
        auto calls = 0;
        hooks["on_game_save"][2] = [&](sol::table /*params*/) {
            ++calls;
            CHECK(world.is_save_tx_active());
            CHECK_FALSE(g->save(false));
            auto group = mongroup(mongroup_id("GROUP_ZOMBIE"), you.abs_sm_pos(), 1, 7);
            group.horde = true;
            CHECK_THROWS_WITH(get_primary_overmapbuffer().create_horde(group),
                              Catch::Contains("while a save is open"));
        };
        REQUIRE(g->save(false));
        CHECK(calls == 2);
    }
    CHECK(you.get_morale(MORALE_FOOD_GOOD) == 30);
    CHECK(records::saved().lines.contains("hibernates"));
    CHECK(on_disk() == as_json(records::saved()));
    CHECK(on_server() == on_disk());
    world.reopen();
    REQUIRE(g->load(save_t::from_save_id(you.get_save_id())));
    CHECK(you.get_morale(MORALE_FOOD_GOOD) == 30);
    CHECK(records::save().lines.contains("hibernates"));
}
