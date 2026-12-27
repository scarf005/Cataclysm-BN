#include "active_tile_data_def.h"
#include "avatar.h"
#include "calendar.h"
#include "cata_utility.h"
#include "catch/catch.hpp"
#include "client_screen_support.h"
#include "coordinates.h"
#include "debug_log_capture.h"
#include "dialogue.h"
#include "filesystem.h"
#include "fresh_world.h"
#include "game.h"
#include "game/map_constants.h"
#include "game/mission.h"
#include "game/world_type.h"
#include "game_client/client_memory.h"
#include "iexamine.h"
#include "input.h"
#include "item.h"
#include "iuse.h"
#include "json.h"
#include "map/map.h"
#include "map/mapbuffer.h"
#include "map/mapbuffer_registry.h"
#include "map/submap.h"
#include "map_iterator.h"
#include "mcp/lua_use_copy.h"
#include "npc.h"
#include "overmap/overmap.h"
#include "overmap/overmap_place.h"
#include "overmap/overmap_special.h"
#include "overmap/overmapbuffer.h"
#include "overmap/overmapbuffer_registry.h"
#include "start_location.h"
#include "state_helpers.h"
#include "type_id.h"

#include <algorithm>
#include <cstddef>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace {

const auto two_tiles = overmap_special_id("test_special_args");
const auto first_tile = oter_str_id("test_special_args_a");
const auto second_tile = oter_str_id("test_special_args_b");

/// A special that this engine has and exp-server does not, so every request with it fails.
auto unknown_to_server() -> overmap_special_id {
    static const auto id = overmap_specials::create_building_from(oter_type_str_id("crater"));
    return id;
}

/// Field, where the test specials can stand.
auto lay_field(overmapbuffer& buffer, const tripoint_abs_omt& center, const int radius) -> void {
    for (const auto& p : tripoint_range<tripoint_abs_omt>(
             center - point_rel_omt(radius, radius), center + point_rel_omt(radius, radius))) {
        buffer.ter_set(p, oter_id("field"));
    }
}

auto save_of(const overmap& om) -> std::string {
    auto out = std::ostringstream{};
    om.serialize(out);
    return out.str();
}

/// The answers to the questions that the code under test asks, in this order. Escape after them.
struct answers {
    std::vector<int> keys;
    std::size_t asked = 0;

    explicit answers(std::vector<int> given): keys(std::move(given)) {
        game_client::memory::set_input_provider([this](const int /*timeout*/) {
            const auto key = asked < keys.size() ? keys[asked] : KEY_ESCAPE;
            ++asked;
            return input_event(key, input_event_t::keyboard);
        });
    }
    answers(const answers&) = delete;
    auto operator=(const answers&) -> answers& = delete;
    ~answers() { game_client::memory::set_input_provider({}); }
};

} // namespace

/// Asks for the place of a mission that needs a tile of a special which is nowhere near. Checks
/// that the special stands in the ring, that the mission gets the named tile of it, that the
/// overmap knows the special, and that a save right after it brings everything back.
TEST_CASE("a mission gets a new special", "[overmap][mission]") {
    clear_all_state();
    auto& buffer = ACTIVE_OVERMAP_BUFFER;
    const auto center = get_avatar().abs_omt_pos();
    lay_field(buffer, center, 30);

    const auto target = mission_util::get_om_terrain_pos({
        .overmap_terrain = second_tile.str(),
        .offset = std::nullopt,
        .overmap_special = two_tiles,
        .min_distance = 15,
        .search_range = 30,
    });
    const auto distance = square_dist(center.xy(), target.xy());
    CHECK(distance >= 15);
    CHECK(distance <= 30);
    CHECK(buffer.ter(target) == second_tile.id());
    CHECK(buffer.ter(target + tripoint_west) == first_tile.id());
    CHECK(buffer.overmap_special_at(target) == two_tiles);
    REQUIRE(buffer.mapgen_args(target) != nullptr);
    CHECK(buffer.mapgen_args(target) == buffer.mapgen_args(target + tripoint_west));

    const auto dim = g->get_current_dimension_id();
    g->get_active_world()->start_save_tx();
    buffer.save(dim);
    g->get_active_world()->commit_save_tx();
    buffer.clear();
    CHECK(buffer.ter(target) == second_tile.id());
    CHECK(buffer.overmap_special_at(target) == two_tiles);
    CHECK(buffer.mapgen_args(target) != nullptr);
    buffer.clear();
}

/// There is only water around the player, where the special cannot stand. The mission must not
/// start, because nobody could finish it. Once there is land, the same mission starts.
TEST_CASE("a mission without a place does not start", "[overmap][mission]") {
    clear_all_state();
    auto& buffer = ACTIVE_OVERMAP_BUFFER;
    auto& you = get_avatar();
    const auto center = you.abs_omt_pos();
    const auto lay = [&](const oter_id& terrain) {
        for (const auto& p : tripoint_range<tripoint_abs_omt>(
                 center - point_rel_omt(30, 30), center + point_rel_omt(30, 30))) {
            buffer.ter_set(p, terrain);
        }
    };
    // Without an ID, the player counts as the one who has the mission already.
    you.setID(g->assign_npc_id(), true);
    const auto cleanup = on_out_of_scope([&] { you.setID(character_id(), true); });
    REQUIRE(mission_type_id("MISSION_REACH_REFUGEE_CENTER")->find_target);
    const auto kind = mission_type_id("TEST_MISSION_PLACE");
    auto* const job = mission::reserve_new(kind, {});
    REQUIRE(job != nullptr);
    const auto active = you.get_active_missions().size();

    lay(oter_id("lake_surface"));
    auto is_started = true;
    const auto errors = capture_debug_errors_during([&] { is_started = job->assign(you); });
    CHECK_FALSE(is_started);
    CHECK(errors.empty());
    CHECK_FALSE(job->in_progress());
    CHECK_FALSE(job->is_assigned());
    CHECK(you.get_active_missions().size() == active);

    auto giver = standard_npc("Giver");
    giver.chatbin.missions.push_back(job);
    giver.chatbin.mission_selected = job;
    auto d = dialogue{};
    d.alpha = &you;
    d.beta = &giver;
    const auto count = mission::get_all_active().size();
    const auto offer = [&](const std::string& text) {
        auto input = std::istringstream(text);
        auto reader = JsonIn(input);
        auto effect = talk_effect_t(reader.get_object());
        effect.opinion.trust = 1;
        return effect.apply(d).id;
    };
    const auto trust = giver.op_of_u.trust;
    constexpr auto selected = R"({"effect":"assign_mission","topic":"TALK_MISSION_ACCEPTED"})";
    CHECK(offer(selected) == "TALK_NONE");
    CHECK(offer(R"({"effect":{"assign_mission":"TEST_MISSION_PLACE"},"topic":"NEXT"})")
          == "TALK_NONE");
    CHECK(
        offer(R"({"effect":{"add_mission":"TEST_MISSION_PLACE"},"topic":"NEXT"})") == "TALK_NONE");
    CHECK(giver.op_of_u.trust == trust);
    CHECK(giver.chatbin.missions_assigned.empty());
    CHECK(std::ranges::contains(giver.chatbin.missions, job));
    CHECK(mission::get_all_active().size() == count);

    lay(oter_id("field"));
    CHECK(offer(selected) == "TALK_MISSION_ACCEPTED");
    CHECK(giver.op_of_u.trust == trust + 1);
    CHECK(std::ranges::contains(giver.chatbin.missions_assigned, job));
    CHECK(job->in_progress());
    CHECK(buffer.ter(job->get_target()) == second_tile.id());
    CHECK(you.get_active_missions().size() == active + 1);
}

/// The only place for the special gets a map. While that map is in memory, and after it was saved
/// and forgotten, nothing may stand there. Once it is gone without a save, there is room.
TEST_CASE("no special comes up where a map is", "[overmap]") {
    clear_all_state();
    const auto restore_mapgen = restore_on_out_of_scope(disable_mapgen);
    disable_mapgen = false;
    auto& buffer = ACTIVE_OVERMAP_BUFFER;
    // The world keeps what one section saves, so each has its own overmap.
    const auto is_saved = GENERATE(true, false);
    const auto om_pos = point_abs_om(-6, is_saved ? -5 : -7);
    const auto place = project_combine(om_pos, tripoint_om_omt(10, 20, 0));
    lay_field(buffer, place, 3);
    const auto is_placed = [&] {
        return buffer
            .place_special_near(
                {.center = place + tripoint_rel_omt(2, 0, 0),
                 .max_radius = 3,
                 .special = overmap_special_id("test_exact_origin")})
            .has_value();
    };
    REQUIRE(MAPBUFFER.generate_omt(place, {}).is_generated());
    CHECK_FALSE(is_placed());
    if (is_saved) {
        auto* const square = MAPBUFFER.lookup_submap_in_memory(project_to<coords::sm>(place));
        REQUIRE(square != nullptr);
        // A square that mapgen can make again does not have to be saved.
        square->is_uniform = false;
        square->set_ter({1, 1}, ter_id("t_floor"));
        MAPBUFFER.save();
    }
    MAPBUFFER.unload_omt(place, false);
    CHECK(is_placed() != is_saved);
    buffer.clear();
}

/// The special fits, but its only target is on another level. Nothing should be left behind.
TEST_CASE("a missing target level leaves no special", "[overmap][mission]") {
    clear_all_state();
    auto& buffer = ACTIVE_OVERMAP_BUFFER;
    const auto pos = point_abs_om(9, 8);
    const auto center = project_combine(pos, tripoint_om_omt(50, 50, 0));
    lay_field(buffer, center, 10);
    auto search = special_search{
        .center = center,
        .max_radius = 10,
        .special = two_tiles,
        .terrain = std::pair{second_tile.str(), ot_match_type::type},
        .level = -1,
    };
    const auto& om = buffer.get(pos);
    const auto before = save_of(om);
    CHECK_FALSE(buffer.place_special_near(search));
    CHECK(save_of(om) == before);
    search.level = 0;
    const auto placed = buffer.place_special_near(search);
    REQUIRE(placed);
    REQUIRE(placed->found);
    CHECK(buffer.ter(*placed->found) == second_tile.id());
    buffer.clear();
}

/// exp-server refuses a special that it does not know. The player reads why, and the overmap is as
/// before.
TEST_CASE("a special that cannot be placed changes nothing", "[overmap]") {
    clear_all_state();
    auto& buffer = ACTIVE_OVERMAP_BUFFER;
    const auto place = project_combine(point_abs_om(6, 6), tripoint_om_omt(50, 50, 0));
    auto& om = buffer.get(point_abs_om(6, 6));
    const auto before = save_of(om);
    const auto errors = capture_debug_errors_during([&] {
        CHECK_FALSE(buffer.place_special_at({.special = unknown_to_server(), .places = {place}}));
        CHECK_FALSE(buffer.place_special_near(
            {.center = place, .max_radius = 20, .special = unknown_to_server()}));
    });
    CHECK(errors.contains("overmap.place/1"));
    CHECK(save_of(om) == before);
}

/// The scenario with a wall around the world asks for one special on every level.
TEST_CASE("one request places a special on all levels", "[overmap]") {
    clear_all_state();
    auto& buffer = ACTIVE_OVERMAP_BUFFER;
    const auto pos = point_abs_om(7, 6);
    auto walls = special_spot{.special = overmap_special_id("world"), .places = {}};
    for (auto z = -OVERMAP_DEPTH; z <= OVERMAP_HEIGHT; ++z) {
        walls.places.push_back(project_combine(pos, tripoint_om_omt(0, 0, z)));
    }
    const auto placed = buffer.place_special_at(walls);
    REQUIRE(placed);
    const auto parts = walls.special->footprint();
    CHECK(placed->tiles.size() == parts.size() * OVERMAP_LAYERS);
    for (const auto& place : walls.places) {
        for (const auto& part : parts) {
            REQUIRE(buffer.overmap_special_at(place + part) == walls.special);
            REQUIRE(buffer.ter(place + part)->get_type_id().id()
                    == walls.special->get_terrain_at(part)->get_type_id().id());
        }
    }
    buffer.clear();
}

/// A new portal places its destination when somebody examines it. If that fails, it has none, so
/// that nobody can walk into nothing.
TEST_CASE("a portal places its destination", "[overmap][portal]") {
    clear_all_state();
    const auto guard = client_screen_test::screen_guard{};
    const auto is_known = GENERATE(true, false);
    CAPTURE(is_known);
    const auto dim = dimension_id("portal_test_" + get_pid_string());
    const auto pos = get_avatar().bub_pos() + point_east;
    const auto split = project_remain<coords::sm>(bub_to_abs(pos));
    const auto inside = split.remainder;
    auto* const square = MAPBUFFER.lookup_submap(split.quotient_tripoint);
    REQUIRE(square != nullptr);
    auto tile = std::make_unique<portal_tile>();
    tile->target_dim_id = dim;
    tile->dynamic_special = is_known ? two_tiles : unknown_to_server();
    auto& portal = *tile;
    square->active_furniture[inside].reset(tile.release());
    const auto cleanup = on_out_of_scope([&] {
        square->active_furniture.erase(inside);
        unload_overmapbuffer_dimension(dim);
    });

    // Yes to the unknown destination, no to the step through it.
    const auto keys = answers({'Y', 'N'});
    const auto errors = capture_debug_errors_during([&] { iexamine::portal(get_avatar(), pos); });
    CHECK(errors.empty() == is_known);
    CHECK(portal.linked == is_known);
    CHECK(keys.asked == (is_known ? 2 : 1));
    if (is_known) {
        const auto at = project_to<coords::omt>(portal.target_pos);
        CHECK(get_overmapbuffer(dim).ter(at) == first_tile.id());
        CHECK(get_overmapbuffer(dim).ter(at + tripoint_east) == second_tile.id());
    }
}

/// An item with a pocket dimension places the inside when somebody enters it for the first time. If
/// that fails, the player stays outside, the dimension does not exist, and the item is as before.
TEST_CASE("a pocket dimension places its inside", "[overmap][dimension]") {
    clear_all_state();
    auto& you = get_avatar();
    g->place_player_overmap(tripoint_abs_omt::zero());
    const auto home = g->get_current_dimension_id();
    const auto start = you.abs_pos();
    auto key = item::spawn(itype_id("test_pocket_key"));
    const auto& action = lua_use_test::only_use("test_pocket_key");
    const auto use = [&](const overmap_special_id& special) {
        const auto copy = lua_use_test::load_copy(
            "test_pocket_key", action.type,
            R"({"lifetime_hours":0.5,"entry_mapgen":")" + special.str() + R"("})");
        return capture_debug_errors_during([&] { copy->use(you, *key, false, you.bub_pos()); });
    };
    const auto origin = player_reality_bubble_origin();
    const auto cleanup = on_out_of_scope([&] {
        g->travel_to_dimension(home, world_type_id(), std::nullopt, origin);
        you.setpos(start);
        g->update_map(you);
        if (key->pocket_dim) { g->delete_dimension(key->pocket_dim->id); }
        clear_all_state();
    });

    CHECK_FALSE(use(unknown_to_server()).empty());
    REQUIRE(key->pocket_dim);
    const auto dim = key->pocket_dim->id;
    CHECK(g->get_current_dimension_id() == home);
    CHECK(you.abs_pos() == start);
    CHECK_FALSE(key->pocket_dim->pocket_info->terrain_generated);
    CHECK_FALSE(MAPBUFFER_REGISTRY.is_registered(dim));
    CHECK_FALSE(has_any_overmapbuffer(dim));
    CHECK(MAPBUFFER.lookup_submap_in_memory(project_to<coords::sm>(start)) != nullptr);

    use(overmap_special_id("no such special"));
    CHECK(g->get_current_dimension_id() == home);
    CHECK_FALSE(key->pocket_dim->pocket_info->terrain_generated);
    CHECK_FALSE(MAPBUFFER_REGISTRY.is_registered(dim));

    CHECK(use(two_tiles).empty());
    CHECK(g->get_current_dimension_id() == dim);
    CHECK(key->pocket_dim->pocket_info->terrain_generated);
    const auto entry = project_to<coords::omt>(you.abs_pos());
    CHECK(get_overmapbuffer(dim).overmap_special_at(entry) == two_tiles);

    // A temporary key starts its timer only on exit. A return visit reuses the same pocket.
    auto& pocket = *key->pocket_dim->pocket_info;
    REQUIRE(pocket.lifetime == 30_minutes);
    CHECK_FALSE(pocket.last_player_exit);
    CHECK(use(two_tiles).empty());
    REQUIRE(g->get_current_dimension_id() == home);
    CHECK(pocket.last_player_exit == calendar::turn);
    CHECK(use(two_tiles).empty());
    REQUIRE(g->get_current_dimension_id() == dim);
    CHECK_FALSE(pocket.last_player_exit);
    CHECK(use(two_tiles).empty());
    REQUIRE(g->get_current_dimension_id() == home);
    pocket.last_player_exit = calendar::turn - 30_minutes;
    CHECK(action.can_use(you, *key, false, you.bub_pos()).success());
    pocket.last_player_exit = calendar::turn - 30_minutes - 1_turns;
    CHECK_FALSE(action.can_use(you, *key, false, you.bub_pos()).success());
}

/// A start in a building that no overmap around the start has. The first special with that terrain
/// is placed, and the character starts in it. The search picks one of 49 overmaps for it, and 48 of
/// them are empty here. So the same request also has to find room in the one that was generated.
TEST_CASE("a start location places the special that it needs", "[overmap][start_location][slow]") {
    clear_all_state();
    const auto place = format_world(save_format::V2_COMPRESSED_SQLITE3);
    save_empty_overmaps_around_start();
    auto text = std::istringstream(
        R"({"name": "test", "terrain": [{"om_terrain": "test_special_args_b"}]})");
    auto reader = JsonIn(text);
    auto location = start_location();
    location.load(reader.get_object(), "");
    const auto start = location.find_player_initial_location();
    REQUIRE(start != overmap::invalid_tripoint);
    CHECK(ACTIVE_OVERMAP_BUFFER.ter(start) == second_tile.id());
    CHECK(ACTIVE_OVERMAP_BUFFER.overmap_special_at(start) == two_tiles);

    const auto middle = tripoint_om_omt(OMAPX / 2, OMAPY / 2, 0);
    const auto among_others = ACTIVE_OVERMAP_BUFFER.place_special_near({
        .center = project_combine(point_abs_om(), middle),
        .max_radius = OMAPX / 2 - 2,
        .terrain = std::pair{second_tile.str(), ot_match_type::type},
    });
    REQUIRE(among_others);
    REQUIRE(among_others->found);
    CHECK(project_to<coords::om>(among_others->found->xy()) == point_abs_om());
    CHECK(ACTIVE_OVERMAP_BUFFER.ter(*among_others->found) == second_tile.id());
    ACTIVE_OVERMAP_BUFFER.clear();
}
