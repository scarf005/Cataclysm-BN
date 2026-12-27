#include "avatar.h"
#include "cata_utility.h"
#include "catacharset.h"
#include "catch/catch.hpp"
#include "client_screen_support.h"
#include "coordinates.h"
#include "creature_tracker.h"
#include "debug.h"
#include "debug_log_capture.h"
#include "dimension_info.h"
#include "engine_client/calculation.h"
#include "event/records_store.h"
#include "filesystem.h"
#include "fluid_grid.h"
#include "fresh_world.h"
#include "game.h"
#include "game/map_constants.h"
#include "game/power_link.h"
#include "item.h"
#include "json.h"
#include "map/map.h"
#include "map/mapbuffer.h"
#include "map/mapbuffer_registry.h"
#include "map/submap.h"
#include "map/submap_load_manager.h"
#include "map_helpers.h"
#include "monster.h"
#include "morale_types.h"
#include "npc.h"
#include "options.h"
#include "options_helpers.h"
#include "output.h"
#include "overmap/overmap.h"
#include "overmap/overmap_place.h"
#include "overmap/overmapbuffer.h"
#include "overmap/overmapbuffer_registry.h"
#include "player_helpers.h"
#include "state_helpers.h"
#include "type_id.h"
#include "utils/string_formatter.h"
#include "vehicle/veh_type.h"
#include "vehicle/vehicle.h"
#include "world.h"
#include "worldfactory.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <future>
#include <iterator>
#include <map>
#include <nlohmann/json.hpp>
#include <ostream>
#include <ranges>
#include <sqlite3.h>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

/// The jobs of the map loader are private; the explicit instantiation reaches them without changing
/// the game's headers.
auto& lazy_jobs(submap_load_manager& loader);
template <auto Member> struct open_lazy_jobs {
    friend auto& lazy_jobs(submap_load_manager& loader) { return loader.*Member; }
};
template struct open_lazy_jobs<&submap_load_manager::lazy_omt_futures_>;

/// A job for `jobs` that ended with an error.
template <typename Key, typename Result>
auto failed_job(const std::map<Key, std::future<Result>>& /*jobs*/, const std::string& error)
    -> std::future<Result> {
    auto job = std::promise<Result>{};
    job.set_exception(std::make_exception_ptr(std::runtime_error(error)));
    return job.get_future();
}

/// A fresh world and a second dimension in it, with the player at home.
struct two_dimensions {
    two_dimensions()
        : place(save_format::V2_COMPRESSED_SQLITE3),
          other("other_" + get_pid_string()) {}
    two_dimensions(const two_dimensions&) = delete;
    auto operator=(const two_dimensions&) -> two_dimensions& = delete;
    ~two_dimensions() {
        go(dimension_id());
        g->delete_dimension(other);
    }
    auto go(const dimension_id& to) const -> bool {
        const auto type = to.is_empty() ? world_type_id() : world_type_id("default");
        return g->travel_to_dimension(to, type, std::nullopt, origin);
    }

    format_world place;
    dimension_id other;
    const tripoint_abs_sm origin = player_reality_bubble_origin();
};

/// What the saved overmap of `at` says about pipes and liquids.
auto saved_fluid(const dimension_id& dimension, const tripoint_abs_omt& at) -> std::string {
    auto text = std::string{};
    REQUIRE(g->get_active_world()->read_overmap(
        dimension.str(), project_to<coords::om>(at.xy()),
        [&](std::istream& in) { text.assign(std::istreambuf_iterator<char>(in), {}); }));
    const auto from = text.find("\"fluid_grid_connections\"");
    const auto to = text.find("\"joins_used\"");
    REQUIRE(from < to);
    return text.substr(from, to - from);
}

/// Where put_water() puts its tank.
auto tank_place() -> tripoint_bub_ms { return get_avatar().bub_pos() + tripoint_rel_ms(3, 0, 0); }

/// A tank with `charges` of water next to the player, and a pipe to the square east of it.
/// Returns where the water is.
auto put_water(int charges) -> tripoint_abs_omt {
    auto& here = get_map();
    // Clearing overmaps drops what the pipes have cached until the next load.
    fluid_grid::load(here);
    here.furn_set(tank_place(), furn_str_id("test_fluid_tank"));
    fluid_grid::load(here);
    const auto at = project_to<coords::omt>(map_local_to_abs(here, tank_place()));
    // The steps of a case go on after a failure here, so that each says what it finds.
    CHECK(fluid_grid::add_grid_connection(at, at + point_east));
    CHECK(fluid_grid::add_liquid_charges(at, itype_id("water"), charges) == charges);
    return at;
}

auto water_at(const tripoint_abs_omt& at) -> int {
    return fluid_grid::liquid_charges_at(at, itype_id("water"));
}

/// A far dimension that the player has been in, with a garage far from every square that was made,
/// and a power portal at home whose other end is there. Mapgen puts two bandits in the garage.
struct portal_to_garage {
    portal_to_garage(): far("portal_far_" + get_pid_string()) {
        disable_mapgen = false;
        REQUIRE(go(far, origin));
        garage = get_avatar().abs_omt_pos() + point_rel_omt(30, 0);
        get_overmapbuffer(far).ter_set(garage, oter_id("bandit_garage_1_north"));
        REQUIRE(go(dimension_id(), origin));

        auto& here = get_map();
        const auto at = get_avatar().bub_pos() + tripoint_rel_ms(2, 0, 0);
        here.furn_set(at, furn_str_id("test_f_gate_node"));
        socket = {.dim = dimension_id(), .pos = map_local_to_abs(here, at)};
        connect();
    }
    portal_to_garage(const portal_to_garage&) = delete;
    auto operator=(const portal_to_garage&) -> portal_to_garage& = delete;
    ~portal_to_garage() {
        go(dimension_id(), origin);
        power_link::cut(socket);
        load();
        g->delete_dimension(far);
        disable_mapgen = mapgen_was_off;
        clear_all_state();
    }

    auto connect() const -> void {
        power_link::connect(socket, {.dim = far, .pos = project_to<coords::ms>(garage)});
        load();
    }
    static auto load() -> void {
        submap_loader.update();
        submap_loader.drain_lazy_loads();
    }
    auto go(const dimension_id& to, const tripoint_abs_sm& at) const -> bool {
        const auto type = to.is_empty() ? world_type_id() : world_type_id("default");
        return g->travel_to_dimension(to, type, std::nullopt, at);
    }
    /// Travel to the far dimension, to the garage.
    auto visit() const -> bool {
        return go(far,
                  project_to<coords::sm>(garage) - point_rel_sm(g_half_mapsize, g_half_mapsize));
    }
    auto bandits() const -> size_t {
        return get_overmapbuffer(far).get_npcs_near_omt(garage, 0).size();
    }
    /// The squares of the garage that are in memory.
    auto squares() const -> std::vector<submap*> {
        const auto base = project_to<coords::sm>(garage);
        auto found = std::vector<submap*>{};
        for (const auto offset : {point_zero, point_east, point_south, point_south_east}) {
            auto* const sm = MAPBUFFER_REGISTRY.get(far).lookup_submap_in_memory(base + offset);
            if (sm) { found.push_back(sm); }
        }
        return found;
    }

    const bool mapgen_was_off = disable_mapgen;
    const override_option npcs = override_option("STATIC_NPC", "true");
    const tripoint_abs_sm origin = player_reality_bubble_origin();
    dimension_id far;
    tripoint_abs_omt garage;
    power_link::link_end socket;
};

auto items_in(const std::vector<submap*>& squares) -> size_t {
    auto count = size_t{0};
    for (auto* const sm : squares) {
        for (auto x = 0; x < SEEX; ++x) {
            for (auto y = 0; y < SEEY; ++y) { count += sm->get_items({x, y}).size(); }
        }
    }
    return count;
}

} // namespace

/// The pipes and liquids of all dimensions were in one store, keyed by position alone, and every
/// travel emptied it.
///
/// The steps share a world, which takes most of the time to make.
TEST_CASE("travel and saves keep the liquids of each dimension", "[dimension][save][fluid]") {
    clear_all_state();
    const auto two = two_dimensions();
    const auto at = put_water(10);
    const auto has_water = Catch::Matchers::Contains("water");

    REQUIRE(two.go(two.other));
    // Only the travel has written it.
    const auto expected = saved_fluid(dimension_id(), at);
    {
        INFO("a save in another dimension keeps the liquids of home");
        CHECK_THAT(expected, has_water);
        CHECK(g->save(false));
        CHECK(saved_fluid(dimension_id(), at) == expected);
    }
    {
        INFO("two dimensions keep their own liquids at the same place");
        CHECK(put_water(4) == at);
        CHECK(water_at(at) == 4);
        get_overmapbuffer(dimension_id()).get_om_global(at);

        CHECK(g->save(false));

        CHECK(saved_fluid(dimension_id(), at) == expected);
        const auto there = saved_fluid(two.other, at);
        CHECK_THAT(there, has_water);
        CHECK(there != expected);
    }
    {
        INFO("travel there and back keeps the liquids of home");
        REQUIRE(two.go(dimension_id()));
        fluid_grid::load(get_map());
        CHECK(water_at(at) == 10);
        CHECK(g->save(false));
        const auto saved = saved_fluid(dimension_id(), at);
        CHECK_THAT(saved, has_water);

        REQUIRE(two.go(two.other));
        REQUIRE(two.go(dimension_id()));

        CHECK(saved_fluid(dimension_id(), at) == saved);
        fluid_grid::load(get_map());
        CHECK(water_at(at) == 10);
    }
}

/// Dropping the overmaps of one dimension unbound the pipes of all, and the next tank that changed
/// ended the game.
TEST_CASE("dropping another dimension leaves the pipes bound", "[dimension][fluid]") {
    clear_all_state();
    const auto two = two_dimensions();
    const auto at = put_water(10);
    auto& here = get_map();
    const auto touch = [&] {
        here.furn_set(tank_place() + point_south, furn_str_id("test_fluid_tank"));
        here.furn_set(tank_place() + point_south, furn_str_id("f_null"));
    };

    get_overmapbuffer(two.other).get_om_global(at);
    get_overmapbuffer(two.other).clear();
    touch();
    CHECK(water_at(at) == 10);

    REQUIRE(two.go(two.other));
    REQUIRE(two.go(dimension_id()));
    REQUIRE(g->delete_dimension(two.other));
    touch();
    CHECK(water_at(at) == 10);
}

/// Saves of before can hold the pipes of another dimension. They load as pipes that lead nowhere,
/// and the liquid that was lost stays lost.
TEST_CASE("an overmap saved with foreign pipes loads", "[dimension][save][fluid]") {
    clear_all_state();
    const auto two = two_dimensions();
    const auto at = put_water(10);
    REQUIRE(g->save(false));
    const auto pos = project_to<coords::om>(at.xy());
    auto text = std::string{};
    REQUIRE(g->get_active_world()->read_overmap("", pos, [&](std::istream& in) {
        text.assign(std::istreambuf_iterator<char>(in), {});
    }));
    // Pipes with one end only, another dimension's column, and no liquid: as such a save has them.
    const auto from = text.find("\"fluid_grid_connections\"");
    const auto to = text.find("\"joins_used\"");
    REQUIRE(from < to);
    text.replace(
        from, to - from,
        "\"fluid_grid_connections\":[[[2,2,0],[1,0,0]],[[116,128,-1],[0,0,1]]],"
        "\"fluid_grid_storage\":[],");
    g->get_active_world()->start_save_tx();
    g->get_active_world()->write_overmap("", pos, [&](std::ostream& out) { out << text; });
    g->get_active_world()->commit_save_tx();

    get_overmapbuffer(dimension_id()).clear();
    fluid_grid::load(get_map());

    CHECK(water_at(at) == 0);
    CHECK(fluid_grid::grid_at(at).contains(at + point_east));
    CHECK(fluid_grid::add_liquid_charges(at, itype_id("water"), 3) == 3);
    REQUIRE(g->save(false));
}

/// Squares change while a dimension loads, after the pipes are bound to it and before they are
/// loaded. They read their tanks from the buffer of the dimension that was left, found none, and
/// cut the liquid to what no tank holds. No square of this game changes a grid at that time, so
/// this makes the calls of game::load_map itself.
TEST_CASE("a tank that changes while home loads keeps the liquid", "[dimension][fluid]") {
    clear_all_state();
    const auto two = two_dimensions();
    const auto at = put_water(10);
    const auto tank = map_local_to_abs(get_map(), tank_place() + point_south);
    REQUIRE(two.go(two.other));
    const auto bind = [](const dimension_id& to) {
        get_map().bind_dimension(to);
        fluid_grid::bind_dimension(to);
    };

    bind(dimension_id());
    auto& home = MAPBUFFER_REGISTRY.get(dimension_id());
    REQUIRE(home.lookup_submap(project_to<coords::sm>(tank)) != nullptr);
    CHECK(home.set_furn(
        tank, furn_str_id("test_fluid_tank").id(), {.mode = mapbuffer_lookup_mode::resident_only}));
    CHECK(water_at(at) == 10);
    bind(two.other);

    REQUIRE(two.go(dimension_id()));
    CHECK(water_at(at) == 10);
}

/// Resetting a dimension removes what was in it, the pipes and liquids too.
TEST_CASE("a reset dimension keeps no liquid", "[dimension][save][fluid]") {
    clear_all_state();
    const auto two = two_dimensions();
    REQUIRE(two.go(two.other));
    const auto at = put_water(10);
    REQUIRE(two.go(dimension_id()));
    REQUIRE(g->reset_dimension(two.other));

    REQUIRE(two.go(two.other));
    fluid_grid::load(get_map());

    CHECK(water_at(at) == 0);
    CHECK(fluid_grid::grid_at(at).size() == 1);
}

/// Travel wrote only the dimension that was left, and then dropped the overmaps of the other
/// one. What a power portal had made there was gone.
///
/// Both steps share a world, which takes most of the time to make.
TEST_CASE("travel keeps what a power portal has at its other end", "[dimension][save]") {
    clear_all_state();
    const auto portal = portal_to_garage();
    {
        INFO("what mapgen put there, an item and a vehicle, on squares that stay in memory");
        CHECK(portal.bandits() == 2);
        CHECK(portal.squares().size() == 4);
        const auto spot = project_to<coords::ms>(portal.garage) + point_rel_ms(12, 12);
        const auto vehicles = [&] {
            auto count = size_t{0};
            for (auto* const sm : portal.squares()) { count += sm->vehicles.size(); }
            return count;
        };
        {
            auto area = map{2};
            area.bind_dimension(portal.far);
            area.load(project_to<coords::sm>(portal.garage).xy(), false);
            const auto at = abs_to_map_local(area, spot);
            // The garage's mapgen parks vehicles of a random kind, which can reach the spot.
            for (auto* const sm : portal.squares()) {
                while (!sm->vehicles.empty()) { area.destroy_vehicle(sm->vehicles.front().get()); }
            }
            CHECK(vehicles() == 0);
            // Room for the item and the bicycle, whatever terrain mapgen put there.
            for (auto dx = -3; dx <= 3; ++dx) {
                for (auto dy = -3; dy <= 3; ++dy) {
                    area.ter_set(at + point(dx, dy), ter_str_id("t_pavement"));
                    area.furn_set(at + point(dx, dy), furn_str_id("f_null"));
                }
            }
            area.add_item_or_charges(at, item::spawn("test_rock"));
            CHECK(
                area.add_vehicle(vproto_id("bicycle_test"), at + point_south, 0_degrees, 0, 0, false)
                != nullptr);
        }
        CHECK(get_option<int>("POWER_PORTAL_LOAD_RADIUS") == 3);
        const auto items = items_in(portal.squares());
        CHECK(items > 0);
        CHECK(vehicles() == 1);

        CHECK(portal.visit());

        CHECK(portal.bandits() == 2);
        CHECK(items_in(portal.squares()) == items);
        CHECK(vehicles() == 1);
        // A save that has the NPCs of a square and not the square would make it, and them, again.
        CHECK(g->get_active_world()->read_map_omt(portal.far.str(), portal.garage, [](JsonIn&) {}));
    }
    {
        INFO("a monster that went to the overmap when the paused portal unloaded its squares");
        REQUIRE(portal.go(dimension_id(), portal.origin));
        portal.connect();
        auto monsters = [&] {
            auto found = 0;
            for (const auto& one :
                 MAPBUFFER_REGISTRY.get(portal.far).creature_tracker().get_monsters_list()) {
                found += one && !one->is_dead() && one->unique_name == "tagged";
            }
            return found;
        };
        {
            const auto zombie = make_shared_fast<monster>(mtype_id("mon_test_zombie"));
            zombie->unique_name = "tagged";
            zombie->set_dimension(portal.far);
            zombie->spawn(abs_to_map_local(
                get_map(), project_to<coords::ms>(portal.garage) + point_rel_ms(3, 3)));
            REQUIRE(MAPBUFFER_REGISTRY.get(portal.far).creature_tracker().add(zombie));
        }
        REQUIRE(monsters() == 1);
        REQUIRE(portal.squares().size() == 4);
        power_link::set_paused(portal.socket, true);
        portal_to_garage::load();
        REQUIRE(monsters() == 0);

        REQUIRE(portal.visit());

        CHECK(monsters() == 1);
    }
}

/// A save that the database refuses leaves the player, the NPCs, the monsters and the vehicle
/// where they were, and the next travel goes through. Another program locks the database of a
/// character who has a new discovery. The discovery must not reach the save with the failed
/// travel, and must be in it after the good one.
TEST_CASE(
    "a travel whose save fails puts everything back",
    "[dimension][save][morale_store][records_store]") {
    clear_all_state();
    const auto two = two_dimensions();
    auto& here = get_map();
    auto& player = get_avatar();
    auto& home = get_overmapbuffer(dimension_id());
    const auto found = player.abs_omt_pos() + point(20, 0);
    // The character has a document of the overmap in the save, and the discovery changes it.
    home.set_seen(found + point_east, true);
    REQUIRE(g->save(false));
    const auto saved_view = [&] {
        auto text = std::string{};
        REQUIRE(g->get_active_world()->read_overmap_player_visibility(
            "", project_to<coords::om>(found.xy()),
            [&](std::istream& in) { text.assign(std::istreambuf_iterator<char>(in), {}); }));
        return text;
    };
    const auto before = saved_view();
    player.add_morale(MORALE_FOOD_GOOD, 20, 100, 1_hours, 30_minutes);
    REQUIRE(records_store::is_held());
    const auto spot = player.bub_pos();
    for (auto dx = -3; dx <= 3; ++dx) {
        for (auto dy = -3; dy <= 3; ++dy) {
            here.ter_set(spot + point(dx, dy), ter_str_id("t_pavement"));
            here.furn_set(spot + point(dx, dy), furn_str_id("f_null"));
        }
    }
    REQUIRE(here.add_vehicle(vproto_id("bicycle_test"), spot, 0_degrees, 0, 0, false));
    here.board_vehicle(spot, &player);
    REQUIRE(player.in_vehicle);
    const auto other_npc = spawn_npc(spot + point(3, 0), "test_talker").getID();
    spawn_test_monster("mon_zombie", spot + point(-3, 0));

    // Something for the save to write for this character.
    REQUIRE_FALSE(home.seen(found));
    home.set_seen(found, true);
    REQUIRE(home.seen(found));

    const auto path =
        two.place.info.folder_path() + "/" + base64_encode(player.get_save_id()) + ".sqlite3";
    REQUIRE(file_exist(path));
    auto travelled = true;
    {
        auto* other = static_cast<sqlite3*>(nullptr);
        // Closing it ends the lock.
        const auto close = on_out_of_scope([&] { sqlite3_close(other); });
        REQUIRE(sqlite3_open(path.c_str(), &other) == SQLITE_OK);
        REQUIRE(
            sqlite3_exec(other, "PRAGMA locking_mode = EXCLUSIVE; BEGIN EXCLUSIVE", nullptr,
                         nullptr, nullptr)
            == SQLITE_OK);
        capture_debugmsg_during([&] { travelled = two.go(two.other); });
    }

    CHECK_FALSE(travelled);
    CHECK(g->get_current_dimension_id() == dimension_id());
    CHECK_FALSE(g->get_active_world()->is_save_tx_active());
    CHECK(player.in_vehicle);
    CHECK(g->critter_by_id<npc>(other_npc) != nullptr);
    CHECK(g->critter_at<monster>(spot + point(-3, 0)) != nullptr);
    CHECK(home.seen(found));
    CHECK(saved_view() == before);
    CHECK(records_store::is_held());
    CHECK(player.get_morale(MORALE_FOOD_GOOD) == 20);
    // A read sends the queued points only if the server owns this character again.
    const auto mood = g->get_active_world()->request(
        "morale_store.step",
        {{"player", base64_encode(player.get_save_id())},
         {"changes", nlohmann::json::array()},
         {"save", true}});
    CHECK(mood.result.at("mood").at("level").get<int>() == player.get_morale_level());

    REQUIRE(two.go(two.other));
    CHECK(saved_view() != before);
    // Without what the server still holds, and with the overmap read again, only the save counts.
    g->get_active_world()->release_player_db();
    REQUIRE(two.go(dimension_id()));
    CHECK(home.seen(found));
}

/// Arriving drops the overmaps of the destination. The record of the unique specials that exist
/// went with them, so one could be placed twice.
TEST_CASE("travel keeps the unique specials of a dimension", "[dimension][save]") {
    clear_all_state();
    const auto two = two_dimensions();
    auto& home = get_overmapbuffer(dimension_id());
    auto placed = std::istringstream{R"(["test_placed_once"])"};
    auto json = JsonIn(placed);
    home.deserialize_placed_unique_specials(json);
    REQUIRE(home.contains_unique_special(overmap_special_id("test_placed_once")));

    REQUIRE(two.go(two.other));
    REQUIRE(two.go(dimension_id()));

    CHECK(home.contains_unique_special(overmap_special_id("test_placed_once")));
}

/// The world records which unique specials exist, but wrote only those of the dimension of the
/// player, and a load gave them to home. So the others could be placed again, and home missed its
/// own.
TEST_CASE("each dimension keeps its unique specials over a load", "[dimension][save]") {
    clear_all_state();
    const auto two = two_dimensions();
    const auto at_home = overmap_special_id("test_placed_once");
    const auto away = overmap_special_id("test_special_args");
    REQUIRE(get_overmapbuffer(dimension_id()).claim_unique_specials({at_home}));
    REQUIRE(two.go(two.other));
    REQUIRE(get_overmapbuffer(two.other).claim_unique_specials({away}));
    const auto save_from_home = GENERATE(true, false);
    CAPTURE(save_from_home);
    if (save_from_home) { REQUIRE(two.go(dimension_id())); }
    REQUIRE(g->save(false));
    const auto save_id = get_avatar().get_save_id();

    g->setup(false);
    REQUIRE(g->load(save_t::from_save_id(save_id)));

    const auto check = [&] {
        const auto& home = get_overmapbuffer(dimension_id());
        const auto& other = get_overmapbuffer(two.other);
        CHECK(home.contains_unique_special(at_home));
        CHECK_FALSE(home.contains_unique_special(away));
        CHECK(other.contains_unique_special(away));
        CHECK_FALSE(other.contains_unique_special(at_home));
    };
    check();
    REQUIRE(two.go(save_from_home ? two.other : dimension_id()));
    check();
}

/// A reset dimension is made anew, so its unique specials can come up again. The save on disk still
/// had their record, and a game that ended before the next save never placed them.
TEST_CASE("a reset dimension forgets its unique specials on disk", "[dimension][save]") {
    clear_all_state();
    const auto two = two_dimensions();
    const auto placed = overmap_special_id("test_placed_once");
    REQUIRE(two.go(two.other));
    REQUIRE(get_overmapbuffer(two.other).claim_unique_specials({placed}));
    REQUIRE(two.go(dimension_id()));

    REQUIRE(g->reset_dimension(two.other));
    g->setup(false);
    REQUIRE(g->load(save_t::from_save_id(get_avatar().get_save_id())));

    CHECK_FALSE(get_overmapbuffer(two.other).contains_unique_special(placed));
}

/// The save makes an overmap that has nothing but a note. The unique specials that stand on it were
/// not in the record, which was written before, so each could be placed a second time.
TEST_CASE("a save records the unique specials of overmaps that it makes", "[dimension][save]") {
    clear_all_state();
    const auto place = format_world(save_format::V2_COMPRESSED_SQLITE3);
    REQUIRE(g->save(false));
    auto& home = get_overmapbuffer(dimension_id());
    home.add_note(tripoint_abs_omt(OMAPX * 5 + 10, 20, 0), "far");
    // The overmap goes from memory before it is saved, and the note does not.
    home.clear();
    REQUIRE(home.unique_specials().empty());

    REQUIRE(g->save(false));
    auto placed = home.unique_specials();
    REQUIRE_FALSE(placed.empty());
    g->setup(false);
    REQUIRE(g->load(save_t::from_save_id(get_avatar().get_save_id())));

    for (const auto& id : placed) {
        CAPTURE(id);
        CHECK(home.contains_unique_special(overmap_special_id(id)));
    }
}

/// A character for whom the dimension is new is refused at its door. What another character found
/// there still exists.
TEST_CASE("a refused visit keeps the unique specials of a dimension", "[dimension][save]") {
    clear_all_state();
    const auto two = two_dimensions();
    const auto placed = overmap_special_id("test_placed_once");
    REQUIRE(get_overmapbuffer(two.other).claim_unique_specials({placed}));

    REQUIRE_FALSE(g->travel_to_dimension(
        two.other, world_type_id("default"), std::nullopt, two.origin,
        dimension_preload{.place = [] { return false; }}));

    CHECK(get_overmapbuffer(two.other).contains_unique_special(placed));
}

/// An overmap that does not load is blank in memory. Arriving reads it again, so that a file that
/// was mended is seen without a restart.
TEST_CASE("an overmap that failed to load is read again on arrival", "[dimension][save]") {
    clear_all_state();
    const auto two = two_dimensions();
    constexpr auto away = tripoint_abs_omt(OMAPX * 3 + 10, 20, 0);
    const auto pos = project_to<coords::om>(away.xy());
    const auto garage = oter_id("bandit_garage_1_north");
    REQUIRE(two.go(two.other));
    get_overmapbuffer(two.other).ter_set(away, garage);
    REQUIRE(two.go(dimension_id()));
    auto* const world = g->get_active_world();
    auto good = std::string{};
    REQUIRE(world->read_overmap(two.other.str(), pos, [&](std::istream& in) {
        good.assign(std::istreambuf_iterator<char>(in), {});
    }));
    const auto write = [&](const std::string& text) {
        world->start_save_tx();
        world->write_overmap(two.other.str(), pos, [&](std::ostream& out) { out << text; });
        world->commit_save_tx();
    };
    unload_overmapbuffer_dimension(two.other);
    write("not an overmap");
    const auto opening = capture_debugmsg_during([&] {
        get_overmapbuffer(two.other).get_om_global(away);
    });
    REQUIRE_THAT(opening, Catch::Matchers::Contains("failed to load"));
    write(good);

    REQUIRE(two.go(two.other));

    CHECK(get_overmapbuffer(two.other).ter(away) == garage);
}

/// The overmaps of one character say what that one has seen.
TEST_CASE("another character of the world does not see the map of the first", "[dimension][save]") {
    clear_all_state();
    const auto two = two_dimensions();
    const auto at = get_avatar().abs_omt_pos() + point(40, 0);
    const auto first = get_avatar().get_save_id();
    const auto second = "second" + get_pid_string();
    get_avatar().set_save_id(second);
    see_own_land();
    REQUIRE(g->save(false));
    get_avatar().set_save_id(first);
    get_overmapbuffer(dimension_id()).set_seen(at, true);
    REQUIRE(two.go(two.other));
    get_overmapbuffer(two.other).set_seen(at, true);
    REQUIRE(two.go(dimension_id()));
    REQUIRE(g->save(false));

    // As the menu does before it loads a character.
    g->setup(false);
    REQUIRE(g->load(save_t::from_save_id(second)));
    CHECK_FALSE(get_overmapbuffer(dimension_id()).seen(at));
    REQUIRE(two.go(two.other));
    CHECK_FALSE(get_overmapbuffer(two.other).seen(at));
    REQUIRE(two.go(dimension_id()));

    g->setup(false);
    REQUIRE(g->load(save_t::from_save_id(first)));
    CHECK(get_overmapbuffer(dimension_id()).seen(at));
}

/// Placing the inside of a new dimension can make notes and then fail. The dimension is dropped,
/// but the server kept its notes, and the next save made the overmap of each of them again.
TEST_CASE("a refused visit leaves no notes of the dimension", "[dimension][save][notes]") {
    clear_all_state();
    const auto two = two_dimensions();
    constexpr auto at = tripoint_abs_omt(10, 20, 0);
    const auto refuse = dimension_preload{.place = [&] {
        get_overmapbuffer(two.other).add_note(at, "nowhere");
        return false;
    }};

    REQUIRE_FALSE(g->travel_to_dimension(
        two.other, world_type_id("default"), std::nullopt, two.origin, refuse));
    REQUIRE_FALSE(has_any_overmapbuffer(two.other));
    REQUIRE(g->save(false));

    CHECK_FALSE(has_any_overmapbuffer(two.other));
    CHECK_FALSE(
        g->get_active_world()->overmap_exists(two.other.str(), project_to<coords::om>(at.xy())));
    REQUIRE(two.go(two.other));
    CHECK_FALSE(get_overmapbuffer(two.other).has_note(at));
}

/// Travel saved the NPCs that the last save did not have, but not the next free ID. When the game
/// ended before another save, the next new NPC got the ID of a saved one. Loading without a save
/// stands for that end.
TEST_CASE("an NPC saved by a travel keeps the ID alone", "[dimension][save][npc]") {
    clear_all_state();
    const auto two = two_dimensions();
    REQUIRE(g->save(false));
    const auto save_id = get_avatar().get_save_id();
    // The load can give out some IDs itself, so the last of several NPCs has to keep theirs.
    auto id = character_id();
    for (const auto x : std::views::iota(1, 6)) {
        id = spawn_npc(get_avatar().bub_pos() + point(x, 0), "test_talker").getID();
    }
    REQUIRE(two.go(two.other));

    // Workers still make squares after the travel.
    g->setup(false);
    REQUIRE(g->load(save_t::from_save_id(save_id)));

    REQUIRE(get_overmapbuffer(dimension_id()).find_npc(id) != nullptr);
    CHECK(id < g->assign_npc_id());
}

/// A start or a load can fail after the map is there. The menu closes the world at once.
TEST_CASE("no worker still makes a square of a world that closes", "[dimension][save]") {
    clear_all_state();
    const auto two = two_dimensions();
    REQUIRE(two.go(two.other));
    REQUIRE_FALSE(submap_loader.is_fully_drained());

    auto drained = false;
    while_world_is_closed([&] {
        drained = submap_loader.is_fully_drained();
        submap_loader.drain_lazy_loads();
    });

    CHECK(drained);
    CHECK(get_option<int>("PLAYER_MAX_STAMINA") > 0);
}

/// A worker met a square that it could not read. The menu closes the world in a destructor, where
/// an error ends the game. A save tells the error once, and the next save goes through.
TEST_CASE("a map job that failed ends neither the menu nor the saves", "[dimension][save]") {
    using namespace client_screen_test;
    clear_all_state();
    const auto place = format_world(save_format::V2_COMPRESSED_SQLITE3);
    auto& jobs = lazy_jobs(submap_loader);
    const auto fail_job = [&] {
        jobs.insert_or_assign(
            {dimension_id(), tripoint_abs_omt(500, 500, 0)}, failed_job(jobs, "broken square"));
    };

    fail_job();
    const auto errors = capture_debug_errors_during([&] {
        CHECK_NOTHROW(while_world_is_closed([&] {
            CHECK(jobs.empty());
            jobs.clear();
        }));
    });
    CHECK_THAT(errors, Catch::Matchers::Contains("broken square"));

    fail_job();
    auto told = std::string{};
    auto saved = true;
    {
        const auto screen = screen_guard{};
        open_stack([&] { saved = g->save(false); },
                   [&](const snapshot_t&, const engine_client::screen_view&) {
                       told += top_json().dump();
                       return input_event(KEY_ESCAPE, input_event_t::keyboard);
                   });
    }
    CHECK_FALSE(saved);
    CHECK_THAT(told, Catch::Matchers::Contains("broken square"));
    CHECK(jobs.empty());
    jobs.clear();
    CHECK(g->save(false));
}

/// The other half of the test below, run by it in a process of its own.
TEST_CASE("reopened after a travel", "[.reopened]") {
    const auto* const from = std::getenv("REOPEN_WORLD");
    REQUIRE(from != nullptr);
    auto* const before = world_generator->active_world->info;
    auto info = *before;
    info.world_name = std::filesystem::path(from).filename().string();
    // The other process closed it. The test program empties its own user folder when it starts,
    // so the copy is made here.
    std::filesystem::copy(from, info.folder_path(), std::filesystem::copy_options::recursive);
    info.world_save_format = save_format::V2_COMPRESSED_SQLITE3;
    format_world::open(info);
    // The squares of the world that the test program made are at the same places. Drop them, as
    // quickload does.
    MAPBUFFER_REGISTRY.for_each([](const dimension_id&, mapbuffer& buffer) { buffer.clear(); });
    g->setup(false);
    const auto restore = restore_on_out_of_scope(disable_mapgen);
    disable_mapgen = false;
    REQUIRE(g->load(save_t::from_save_id(std::getenv("REOPEN_SAVE"))));
    const auto seen = project_to<coords::omt>(get_avatar().abs_pos()) + point(40, 0);
    fluid_grid::load(get_map());
    CHECK(water_at(project_to<coords::omt>(map_local_to_abs(get_map(), tank_place()))) == 10);
    CHECK(get_overmapbuffer(dimension_id()).seen(seen));
    const auto other = dimension_id(std::getenv("REOPEN_OTHER"));
    REQUIRE(g->travel_to_dimension(
        other, world_type_id("default"), std::nullopt, player_reality_bubble_origin()));
    CHECK(get_overmapbuffer(other).seen(seen));
    REQUIRE(g->travel_to_dimension(
        dimension_id(), world_type_id(), std::nullopt, player_reality_bubble_origin()));
    // The test program uses the active world after the test, and `info` ends here.
    format_world::open(*before);
}

TEST_CASE("a world opens again in a new process after a travel", "[dimension][save]") {
    clear_all_state();
    auto two = two_dimensions();
    // A save leaves the squares out while mapgen is off, and making the world turned it off.
    const auto restore = restore_on_out_of_scope(disable_mapgen);
    disable_mapgen = false;
    const auto seen = project_to<coords::omt>(get_avatar().abs_pos()) + point(40, 0);
    put_water(10);
    get_overmapbuffer(dimension_id()).set_seen(seen, true);
    REQUIRE(two.go(two.other));
    get_overmapbuffer(two.other).set_seen(seen, true);
    REQUIRE(two.go(dimension_id()));
    REQUIRE(g->save(false));
    const auto save_id = get_avatar().get_save_id();
    const auto folder = std::filesystem::path(two.place.info.folder_path());
    // Close its databases before the other process copies them.
    format_world::open(*two.place.before);

    const auto user = folder.parent_path().parent_path() / ("reopen" + get_pid_string());
    const auto log = user.string() + ".log";
    const auto command =
        "REOPEN_WORLD='" + folder.string() + "' REOPEN_SAVE='" + save_id + "' REOPEN_OTHER='"
        + two.other.str() + "' '" + std::filesystem::read_symlink("/proc/self/exe").string()
        + "' -w NoTests --rng-seed 424242 --user-dir='" + user.string()
        + "/' 'reopened after a travel' > '" + log + "' 2>&1";
    const auto status = std::system(command.c_str());
    auto text = std::ostringstream{};
    text << std::ifstream(log).rdbuf();
    const auto child_log = text.str();
    CAPTURE(child_log);
    REQUIRE(status == 0);

    format_world::open(two.place.info);
    g->setup(false);
    REQUIRE(g->load(save_t::from_save_id(save_id)));
}

/// Placing a special adds pipes to an overmap that is open, after grids were already found in it.
TEST_CASE("pipes added to an open overmap join its grids", "[dimension][fluid]") {
    clear_all_state();
    const auto two = two_dimensions();
    const auto at = put_water(10);
    REQUIRE_FALSE(fluid_grid::grid_at(at).contains(at + point_south));
    const auto omc = get_overmapbuffer(dimension_id()).get_om_global(at);
    const auto pipe = [](const tripoint_om_omt& from, int south) {
        return string_format("[[%d,%d,%d],[0,%d,0]]", from.x(), from.y(), from.z(), south);
    };
    auto addition = std::istringstream{
        "{\"fluid_grid_connections\":[" + pipe(omc.local, 1) + ","
        + pipe(omc.local + point_south, -1) + "]}"};

    omc.om->unserialize(addition, "addition");

    CHECK(fluid_grid::grid_at(at).contains(at + point_south));
}

/// The save writes what this character has seen of an overmap. It must not write only that, and
/// lose the note, for one that another character saved.
TEST_CASE("a new character's note on a saved overmap stays", "[dimension][save][notes]") {
    clear_all_state();
    const auto first = get_avatar().get_save_id();
    const auto two = two_dimensions();
    const auto restore = on_out_of_scope([&] {
        get_avatar().set_save_id(first);
        forget_overmaps();
    });
    const auto at = get_avatar().abs_omt_pos() + point(2, 0);
    get_overmapbuffer(dimension_id()).get_om_global(at);
    REQUIRE(g->save(false));
    forget_overmaps();
    get_avatar().set_save_id("second" + get_pid_string());
    get_overmapbuffer(dimension_id()).add_note(at, "theirs");

    REQUIRE(two.go(two.other));
    REQUIRE(two.go(dimension_id()));

    CHECK(get_overmapbuffer(dimension_id()).note(at) == "theirs");
}
