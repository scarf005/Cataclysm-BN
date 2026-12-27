#include "avatar.h"
#include "calendar.h"
#include "catacharset.h"
#include "catch/catch.hpp"
#include "engine_client/calculation.h"
#include "faction.h"
#include "filesystem.h"
#include "fresh_world.h"
#include "game.h"
#include "item.h"
#include "json.h"
#include "map/map.h"
#include "map_helpers.h"
#include "morale_store.h"
#include "morale_types.h"
#include "npc.h"
#include "player_helpers.h"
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

/// A new character in a world of its own, without morale.
struct new_mood {
    new_mood() {
        clear_all_state();
        get_avatar().set_save_id("morale_" + get_pid_string());
        see_own_land();
    }
    new_mood(const new_mood&) = delete;
    auto operator=(const new_mood&) -> new_mood& = delete;
    ~new_mood() { clear_all_state(); }

    format_world place{save_format::V2_COMPRESSED_SQLITE3};
};

auto cheer(Character& who, const int bonus) -> void {
    who.add_morale(MORALE_FOOD_GOOD, bonus, 100, 1_hours, 30_minutes);
}

auto request(const std::string& method, json params = json::object()) -> json {
    params["player"] = base64_encode(get_avatar().get_save_id());
    return g->get_active_world()->request("morale_store." + method, params).result;
}

/// The points that the server has, without the changes that the engine has not sent.
auto on_server() -> json {
    return request("step", {{"changes", json::array()}, {"save", true}}).at("mood").at("points");
}

/// The bonus of the food in a list of points, or 0.
auto food_in(const json& points) -> int {
    for (const auto& point : points) {
        if (point.at("type").get<std::string>() == MORALE_FOOD_GOOD.str()) {
            return point.at("bonus");
        }
    }
    return 0;
}

/// `player.morale` of the last save, or null without a save.
auto on_disk() -> json {
    auto text = std::ostringstream{};
    g->get_active_world()->read_from_player_file(".sav", [&](std::istream& in) {
        text << in.rdbuf();
    });
    const auto all = text.str();
    const auto start = all.find('{');
    return start == std::string::npos
             ? json{}
             : json::parse(all.substr(start)).at("player").at("morale");
}

/// What the engine writes for a character.
template <typename T> auto written(const T& who) -> json {
    auto text = std::ostringstream{};
    auto out = JsonOut(text);
    who.serialize(out);
    return json::parse(text.str());
}

auto spawn_follower() -> npc& {
    auto& follower = spawn_npc(get_avatar().bub_pos() + point(2, 0), "test_talker");
    follower.set_fac(faction_id("your_followers"));
    follower.set_attitude(NPCATT_FOLLOW);
    g->add_npc_follower(follower.getID());
    return follower;
}

} // namespace

/// The server takes over the points that the character already has. Later changes reach it with the
/// next read, and it can still tell which clothes cause lasting morale.
TEST_CASE("the server takes over the mood of the avatar", "[morale_store][morale]") {
    const auto fixture = new_mood();
    auto& you = get_avatar();
    cheer(you, 20);
    CHECK_THROWS(on_server());

    REQUIRE(morale_store::open());
    CHECK(you.get_morale(MORALE_FOOD_GOOD) == 20);
    CHECK(food_in(on_server()) == 20);
    cheer(you, 30);
    CHECK(food_in(on_server()) == 20);
    const auto both = you.get_morale(MORALE_FOOD_GOOD);
    CHECK(both > 30);
    CHECK(food_in(on_server()) == both);
    // A second call keeps what the server has.
    REQUIRE(morale_store::open());
    CHECK(you.get_morale(MORALE_FOOD_GOOD) == both);

    // The engine loads points with a step. This checks the request that replaces only them.
    const auto points = on_server();
    you.rem_morale(MORALE_FOOD_GOOD);
    CHECK(you.get_morale_level() == 0);
    CHECK(food_in(on_server()) == 0);
    CHECK(food_in(request("set", {{"points", points}}).at("mood").at("points")) == both);
}

/// A handover must bring the causes along, not only the points. Otherwise taking off a gown from
/// before the handover would not end its bonus.
TEST_CASE("causes of morale survive a handover", "[morale_store][morale]") {
    const auto fixture = new_mood();
    auto& you = get_avatar();
    const auto before = you.get_morale_level();
    you.wear_item(item::spawn("test_ballgown"), false);
    REQUIRE(you.get_morale_level() > before);
    const auto dressed = you.get_morale_level();
    const auto back_again = GENERATE(false, true);
    REQUIRE(morale_store::open());
    if (back_again) { morale_store::discard(); }
    CHECK(you.get_morale_level() == dressed);
    CHECK(you.check_and_recover_morale());
    auto taken_off = std::vector<detached_ptr<item>>{};
    REQUIRE(you.takeoff(you.i_at(-2), &taken_off));
    CHECK(you.get_morale_level() == before);
    CHECK(you.check_and_recover_morale());
}

/// The save has the morale from the server. The engine leaves it out only for the held avatar and
/// only in a save. An NPC and a character that nobody opened must always have it.
TEST_CASE("only the save of a held avatar lacks its morale", "[morale_store][morale][save]") {
    const auto fixture = new_mood();
    auto& world = *g->get_active_world();
    auto& you = get_avatar();
    auto& other = spawn_npc(you.bub_pos() + point(2, 0), "test_talker");
    cheer(you, 20);
    cheer(other, 10);
    const auto held = GENERATE(true, false);
    if (held) { REQUIRE(morale_store::open()); }
    CHECK(food_in(written(you).at("morale")) == 20);
    world.start_save_tx();
    CHECK(written(you).contains("morale") == !held);
    CHECK(food_in(written(other).at("morale")) == 10);
    world.rollback_save_tx();
    CHECK(food_in(written(you).at("morale")) == 20);
}

/// The save of the game and a load of it go through the server. A mood that is only in the queue of
/// the engine must be in the save, too.
TEST_CASE("a saved game has the morale of the server", "[morale_store][morale][save]") {
    const auto fixture = new_mood();
    auto& world = *g->get_active_world();
    cheer(get_avatar(), 20);
    REQUIRE(g->save(false));
    CHECK(food_in(on_disk()) == 20);
    CHECK(on_disk() == on_server());
    cheer(get_avatar(), 30);
    REQUIRE(g->save(false));
    const auto saved = on_disk();
    CHECK(food_in(saved) > 30);
    CHECK(saved == on_server());

    // What was not saved ends with a load.
    get_avatar().rem_morale(MORALE_FOOD_GOOD);
    REQUIRE(get_avatar().get_morale(MORALE_FOOD_GOOD) == 0);
    world.reopen();
    REQUIRE(g->load(save_t::from_save_id(get_avatar().get_save_id())));
    CHECK(get_avatar().get_morale(MORALE_FOOD_GOOD) == food_in(saved));
    CHECK(food_in(on_server()) == food_in(saved));
}

/// The server refuses changes while a save is open. They wait in the engine, and a failed save
/// loses neither them nor the ones before it.
TEST_CASE("a failed save keeps the morale for the next one", "[morale_store][morale][save]") {
    const auto fixture = new_mood();
    auto& world = *g->get_active_world();
    auto& you = get_avatar();
    REQUIRE(g->save(false));
    const auto first = on_disk();
    cheer(you, 20);

    world.start_save_tx();
    cheer(you, 30);
    CHECK(you.get_morale(MORALE_FOOD_GOOD) == 20);
    // Morale from anyone else fails the save as a whole.
    world.write_to_player_file(".sav", [](std::ostream& out) {
        out << R"({"player":{"morale":[]}})";
    });
    CHECK_THROWS(world.commit_save_tx());
    CHECK_FALSE(world.is_save_tx_active());
    CHECK(on_disk() == first);

    const auto both = you.get_morale(MORALE_FOOD_GOOD);
    CHECK(both > 30);
    REQUIRE(g->save(false));
    CHECK(food_in(on_disk()) == both);
}

/// After a failed start or the release of the character, the server has nothing of it, and the body
/// keeps its mood. The next character of that name must start without it.
TEST_CASE("the avatar gets its mood back from the server", "[morale_store][morale]") {
    const auto fixture = new_mood();
    auto& you = get_avatar();
    REQUIRE(morale_store::open());
    cheer(you, 20);
    if (GENERATE(true, false)) {
        morale_store::discard();
    } else {
        g->get_active_world()->release_player_db();
    }
    CHECK_THROWS(on_server());
    CHECK(you.get_morale(MORALE_FOOD_GOOD) == 20);
    CHECK(food_in(request("open").at("mood").at("points")) == 0);
}

/// The save of a journey has no document of the character. The server cannot make the first one, so
/// a new character with morale could not leave before its first save.
TEST_CASE(
    "a new character with morale can travel before its first save",
    "[morale_store][morale][save]") {
    const auto fixture = new_mood();
    auto& you = get_avatar();
    const auto origin = player_reality_bubble_origin();
    const auto id = dimension_id("morale_other");
    REQUIRE(morale_store::open());
    cheer(you, 20);
    CHECK(g->travel_to_dimension(id, world_type_id("default"), std::nullopt, origin));
    CHECK(you.get_morale(MORALE_FOOD_GOOD) == 20);
    CHECK(g->travel_to_dimension(dimension_id(), world_type_id(), std::nullopt, origin));
    g->delete_dimension(id);
    REQUIRE(g->save(false));
    CHECK(food_in(on_disk()) == you.get_morale(MORALE_FOOD_GOOD));
}

/// The mood belongs to the body and the save to the avatar. So the server gets the mood of the new
/// body, and the old body takes its own along as an NPC.
TEST_CASE("the server follows the avatar into another body", "[morale_store][morale][control]") {
    const auto fixture = new_mood();
    auto& you = get_avatar();
    auto& follower = spawn_follower();
    const auto guard = control_npc_guard(follower);
    REQUIRE(morale_store::open());
    cheer(you, 20);
    cheer(follower, 7);

    you.control_npc(follower);
    CHECK(you.get_morale(MORALE_FOOD_GOOD) == 7);
    CHECK(follower.get_morale(MORALE_FOOD_GOOD) == 20);
    CHECK(food_in(on_server()) == 7);
    cheer(follower, 40);
    CHECK(follower.get_morale(MORALE_FOOD_GOOD) > 20);
    CHECK(food_in(on_server()) == 7);

    you.control_npc(follower);
    CHECK(you.get_morale(MORALE_FOOD_GOOD) > 20);
    CHECK(food_in(on_server()) == you.get_morale(MORALE_FOOD_GOOD));
}

/// A new save name moves the mood on the server, and the avatar keeps the same one.
TEST_CASE("a renamed character keeps its held mood", "[morale_store][morale][save]") {
    const auto fixture = new_mood();
    auto& you = get_avatar();
    cheer(you, 20);
    REQUIRE(g->save(false));
    const auto name = you.get_save_id() + "_renamed";
    cheer(you, 30);
    const auto both = you.get_morale(MORALE_FOOD_GOOD);
    REQUIRE(g->get_active_world()->rename_player(you.get_save_id(), name));
    you.set_save_id(name);
    CHECK(food_in(on_server()) == both);
    REQUIRE(g->save(false));
    CHECK(food_in(on_disk()) == both);
}

/// A journey saves maps only. Try a queued bonus and one already sent by a read. In either case
/// the previous character must stay intact until the next full save.
TEST_CASE("dimension travel leaves saved morale alone", "[morale_store][morale][save]") {
    const auto fixture = new_mood();
    auto& you = get_avatar();
    const auto origin = player_reality_bubble_origin();
    const auto id = dimension_id("morale_other");
    cheer(you, 20);
    REQUIRE(g->save(false));
    const auto saved = on_disk();
    cheer(you, 30);
    if (GENERATE(false, true)) { REQUIRE(you.get_morale(MORALE_FOOD_GOOD) > 30); }
    REQUIRE(g->travel_to_dimension(id, world_type_id("default"), std::nullopt, origin));
    CHECK(on_disk() == saved);
    const auto both = you.get_morale(MORALE_FOOD_GOOD);
    REQUIRE(both > 30);
    CHECK(food_in(on_server()) == both);
    REQUIRE(g->travel_to_dimension(dimension_id(), world_type_id(), std::nullopt, origin));
    CHECK(on_disk() == saved);
    REQUIRE(g->save(false));
    CHECK(food_in(on_disk()) == both);
    g->delete_dimension(id);
}
