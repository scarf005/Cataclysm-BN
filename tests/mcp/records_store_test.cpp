#include "avatar.h"
#include "calendar.h"
#include "cata_utility.h"
#include "catacharset.h"
#include "catalua/catalua_impl.h"
#include "catalua_sol.h"
#include "catch/catch.hpp"
#include "engine_client/calculation.h"
#include "event/records.h"
#include "event/records_store.h"
#include "filesystem.h"
#include "fresh_world.h"
#include "game.h"
#include "init.h"
#include "morale_types.h"
#include "state_helpers.h"
#include "world.h"
#include "worldfactory.h"

#include <nlohmann/json.hpp>
#include <ostream>
#include <sstream>
#include <string>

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
/// with a foreign log fails as a whole, and the next one has the records without another set().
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
    CHECK(on_disk() == now);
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
    CHECK((reply.at("log") == log));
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

/// A save hook runs once, inside the transaction. Call the real Lua bindings and check that
/// rejected changes reach neither the save nor the next turn.
TEST_CASE(
    "save hooks cannot change held morale or records", "[records_store][morale_store][save][lua]") {
    const auto fixture = new_records();
    auto& you = get_avatar();
    you.add_morale(MORALE_FOOD_GOOD, 20, 100, 1_hours, 30_minutes);
    records::remember("portal_survived");
    auto& lua = DynamicDataLoader::get_instance().lua->lua;
    auto hooks = lua["game"]["hooks"].get<sol::table>();
    const auto previous = hooks["on_game_save"].get<sol::object>();
    const auto restore = on_out_of_scope([&] { hooks["on_game_save"] = previous; });
    const auto script = lua.safe_script(R"(
        local result = { calls = 0 }
        game.hooks.on_game_save = { function()
            result.calls = result.calls + 1
            local you = gapi.get_avatar()
            local food = MoraleTypeDataId.new("morale_food_good")
            local hour = TimeDuration.from_minutes(60)
            local function attempt(fn, ...)
                local ok, err = pcall(fn, ...)
                return ok and "accepted" or tostring(err)
            end
            result.add = attempt(you.add_morale, you, food, 30, 100, hour, hour, false)
            result.remove = attempt(you.rem_morale, you, food)
            result.clear = attempt(you.clear_morale, you)
            result.remember = attempt(gapi.remember, "hibernates")
        end }
        return result
    )");
    REQUIRE(script.valid());
    const auto result = script.get<sol::table>();
    REQUIRE(g->save(false));
    CHECK(result.get<int>("calls") == 1);
    for (const auto* action : {"add", "remove", "clear", "remember"}) {
        CAPTURE(action);
        CHECK_THAT(result.get<std::string>(action), Catch::Contains("while a save is open"));
    }
    CHECK(you.get_morale(MORALE_FOOD_GOOD) == 20);
    CHECK_FALSE(records::save().lines.contains("hibernates"));
    CHECK(on_disk() == as_json(records::saved()));
}
