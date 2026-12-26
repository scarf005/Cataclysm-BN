#include "artifact.h"
#include "avatar.h"
#include "calendar.h"
#include "cata_utility.h"
#include "catalua/catalua_impl.h"
#include "catch/catch.hpp"
#include "clzones.h"
#include "coordinates.h"
#include "debug.h"
#include "faction.h"
#include "filesystem.h"
#include "forked_process.h"
#include "game.h"
#include "game/mission.h"
#include "game/start_rollback.h"
#include "init.h"
#include "item.h"
#include "item_factory.h"
#include "json.h"
#include "map/map.h"
#include "map/mapbuffer.h"
#include "map/mapbuffer_registry.h"
#include "map/mapdata.h"
#include "map/submap.h"
#include "map/submap_load_manager.h"
#include "map/unread_land.h"
#include "map_helpers.h"
#include "mapgen/omt_claim.h"
#include "mapgen/shared_write.h"
#include "npc.h"
#include "options_helpers.h"
#include "overmap/overmap.h"
#include "overmap/overmap_place.h"
#include "overmap/overmapbuffer.h"
#include "overmap/overmapbuffer_registry.h"
#include "overmap/worker_reads.h"
#include "scent_map.h"
#include "sol/sol.hpp"
#include "state_helpers.h"
#include "thread_pool.h"
#include "utils/string_utils.h"
#include "vehicle/vehicle.h"
#include "world.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <functional>
#include <future>
#include <optional>
#include <ranges>
#include <set>
#include <sqlite3.h>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace {

/// The missions of the game, which people bring along.
auto mission_ids() -> std::set<int> {
    return mission::get_all_active() | std::views::transform(&mission::get_id)
         | std::ranges::to<std::set>();
}

/// A dimension of one test with overmaps, squares and people of its own, gone with them at the end.
struct worker_dimension {
    explicit worker_dimension(const std::string& name): id(name + get_pid_string()) {}
    worker_dimension(const worker_dimension&) = delete;
    auto operator=(const worker_dimension&) -> worker_dimension& = delete;
    ~worker_dimension() {
        unread_land::new_game();
        MAPBUFFER_REGISTRY.unload_dimension(id);
        unload_overmapbuffer_dimension(id);
        keep_only_missions(missions);
        g->get_active_world()->delete_dimension_data(id.str());
        disable_mapgen = was_disabled;
    }
    auto overmaps() const -> overmapbuffer& { return get_overmapbuffer(id); }
    auto squares() const -> mapbuffer& { return MAPBUFFER_REGISTRY.get(id); }

    dimension_id id;
    std::set<int> missions = mission_ids();
    /// The tests of mapgen start with the maps of exp-server, which the others leave out.
    bool was_disabled = std::exchange(disable_mapgen, false);
};

/// Whether a worker gets the overmap.
auto worker_gets(overmapbuffer& buffer, const point_abs_om& p) -> bool {
    return get_thread_pool()
        .submit_returning([&] {
            try {
                buffer.get(p);
            } catch (const overmap_not_ready&) { return false; }
            return true;
        })
        .get();
}

/// Make the square on a worker. False if the worker gave it back.
auto worker_makes(mapbuffer& squares, const tripoint_abs_omt& pos) -> bool {
    return get_thread_pool()
        .submit_returning([&] {
            try {
                return squares
                    .generate_omt(pos, {.defer_postprocess_hooks = true, .worker_safe = true})
                    .is_generated();
            } catch (const overmap_not_ready&) { return false; }
        })
        .get();
}

auto is_there(mapbuffer& squares, const tripoint_abs_omt& pos) -> bool {
    return squares.lookup_submap_in_memory(project_to<coords::sm>(pos)) != nullptr;
}

/// The terrain of a square as a save writes it.
auto saved(mapbuffer& squares, const tripoint_abs_omt& pos) -> std::string {
    auto text = std::ostringstream{};
    auto jsout = JsonOut(text);
    const auto base = project_to<coords::sm>(pos);
    for (const auto& corner :
         {point_rel_sm::zero(), point_rel_sm::east(), point_rel_sm::south(),
          point_rel_sm::south_east()}) {
        const auto* const sm = squares.lookup_submap_in_memory(base + corner);
        REQUIRE(sm != nullptr);
        jsout.start_object();
        sm->store(jsout);
        jsout.end_object();
    }
    return text.str();
}

auto set_terrain(overmapbuffer& buffer, const tripoint_abs_omt& pos, const std::string& name)
    -> void {
    const auto turned = oter_str_id(name + "_north");
    buffer.ter_set(pos, turned.is_valid() ? turned.id() : oter_str_id(name).id());
}

/// Terrain with one map, which always has one person and a zone. Which of several maps a square
/// gets depends on the name of the dimension, and so on the process.
constexpr auto one_person = "test_start_people";

/// The people on a square.
auto people_at(overmapbuffer& buffer, const tripoint_abs_omt& pos) -> std::vector<character_id> {
    auto found = std::vector<character_id>{};
    for (const auto& who : buffer.get_overmap_npcs()) {
        if (who->abs_omt_pos() == pos) { found.push_back(who->getID()); }
    }
    return found;
}

/// A thread pool as it is on a machine with one core, and a usual one at the end. The threads of
/// the pools before have nothing to do and stay.
struct pool_without_workers {
    pool_without_workers() {
        submap_loader.drain_lazy_loads();
        forked_process::start_threads();
        REQUIRE(get_thread_pool().num_workers() == 0);
    }
    pool_without_workers(const pool_without_workers&) = delete;
    auto operator=(const pool_without_workers&) -> pool_without_workers& = delete;
    ~pool_without_workers() {
        submap_loader.discard_lazy_loads();
        option.reset();
        forked_process::start_threads();
    }

    std::optional<override_option> option{std::in_place, "MULTITHREADING_ENABLED", "false"};
};

} // namespace

/// The private steps of a lazy job.
struct submap_load_manager_test_access {
    static auto start(const dimension_id& dim, const tripoint_abs_omt& pos) -> bool {
        return submap_loader.start_lazy_omt_job({dim, pos}).started;
    }
    static auto pending() -> size_t { return submap_loader.lazy_omt_futures_.size(); }
    /// Whether the worker finishes its job within the time.
    static auto ends(
        const dimension_id& dim, const tripoint_abs_omt& pos, const std::chrono::seconds limit)
        -> bool {
        return submap_loader.lazy_omt_futures_.at({dim, pos}).wait_for(limit)
            == std::future_status::ready;
    }
    static auto reap(const dimension_id& dim, const tripoint_abs_omt& pos) -> void {
        submap_loader.lazy_omt_futures_.at({dim, pos}).wait();
        submap_loader.reap_lazy_omt_jobs();
    }
    static auto finish(const dimension_id& dim, const tripoint_abs_omt& pos) -> void {
        submap_loader.finish_lazy_omt_job({dim, pos});
    }
    /// What the next turn does with the jobs that are left.
    static auto next_turn() -> void { submap_loader.reap_lazy_omt_jobs(); }
};

/// A worker that generated an overmap read its half-made neighbours, so only the game thread does
/// it.
TEST_CASE("a worker never generates an overmap", "[overmap][thread_pool]") {
    clear_all_state();
    const auto dim = worker_dimension("refused");
    const auto loc = point_abs_om(30, 30);

    CHECK_FALSE(worker_gets(dim.overmaps(), loc));
    CHECK_FALSE(worker_gets(dim.overmaps(), loc));

    dim.overmaps().get(loc);
    CHECK(worker_gets(dim.overmaps(), loc));
}

/// The list of what a worker reads is checked where it matters most: at a border and at a corner,
/// where the square's neighbours are in other overmaps. A worker that misses one gives the square
/// back, so nothing of it can be saved.
TEST_CASE("a worker makes a square at a border and at a corner", "[overmap][thread_pool]") {
    clear_all_state();
    const auto dim = worker_dimension("edges");
    const auto places = std::array{
        project_combine(point_abs_om(40, 40), tripoint_om_omt(0, 90, 0)),
        project_combine(point_abs_om(44, 40), tripoint_om_omt(0, 0, 0)),
        project_combine(point_abs_om(48, 40), tripoint_om_omt(OMAPX - 1, OMAPY - 1, 0)),
    };
    for (const auto& pos : places) {
        CAPTURE(pos);
        CHECK_FALSE(worker_makes(dim.squares(), pos));
        CHECK_FALSE(is_there(dim.squares(), pos));

        prepare_worker_reads(dim.overmaps(), pos);
        // Not what the overmap happens to have there, which could be a square for the game thread.
        set_terrain(dim.overmaps(), pos, "field");
        CHECK(worker_makes(dim.squares(), pos));
        CHECK(is_there(dim.squares(), pos));
    }
}

TEST_CASE("a write that the game shares stops only a worker's square", "[mapgen]") {
    CHECK_NOTHROW(require_game_thread("test"));
    {
        const auto job = worker_mapgen_scope(true);
        CHECK_THROWS_AS(require_game_thread("test"), needs_game_thread);
    }
    CHECK_NOTHROW(require_game_thread("test"));
    const auto on_game_thread = worker_mapgen_scope(false);
    CHECK_NOTHROW(require_game_thread("test"));
}

/// Each function itself stops a map job, so that one which comes by a new path stops as well.
TEST_CASE("what the whole game shares stops a map job that reaches it", "[mapgen][thread_pool]") {
    clear_all_state();
    auto& factions = *g->faction_manager_ptr;
    const auto unread = faction_id("unread_by_map_jobs");
    REQUIRE(factions.add_new_faction("unread", unread, faction_id("no_faction")) != nullptr);
    const auto forget = on_out_of_scope([&] { factions.remove_faction(unread); });
    auto& people = get_active_overmapbuffer();
    const auto someone = get_avatar().getID();
    const auto next = g->assign_mission_id();

    const auto stops = [](const std::function<void()>& reach) {
        return get_thread_pool()
            .submit_returning([&] {
                const auto job = worker_mapgen_scope(true);
                try {
                    reach();
                } catch (const needs_game_thread&) { return true; }
                return false;
            })
            .get();
    };
    CHECK(stops([] { g->assign_npc_id(); }));
    CHECK(stops([] { g->assign_mission_id(); }));
    CHECK(stops([&] { people.find_npc(someone); }));
    CHECK(stops([&] { g->find_npc(someone); }));
    CHECK(stops([] { mission::get_all_active(); }));
    CHECK(stops([] { mission::find(1); }));
    CHECK(stops([&] {
        mission::reserve_new(mission_type_id("MISSION_GET_ANTIBIOTICS"), someone);
    }));
    CHECK(stops([] { new_artifact(); }));
    CHECK(stops([] { new_natural_artifact(ARTPROP_NULL); }));
    CHECK(stops([] { item_controller->create_artifact_id(); }));
    CHECK(stops([&] { factions.get(unread); }));

    CHECK(g->assign_mission_id() == next + 1);
    // Whoever has read it once may read it anywhere.
    REQUIRE(factions.get(unread) != nullptr);
    CHECK_FALSE(stops([&] { factions.get(unread); }));
}

/// Several workers load saved squares, and an item without a definition gets one there.
TEST_CASE("workers agree on the type of an item without a definition", "[item][thread_pool]") {
    const auto lost = itype_id("lost_item_of_worker_reads_test");
    REQUIRE_FALSE(lost.is_valid());
    auto found = std::vector<const itype*>{};
    capture_debugmsg_during([&] {
        auto looks = std::vector<std::future<const itype*>>{};
        for (auto i = 0; i < 32; ++i) {
            looks.push_back(get_thread_pool().submit_returning([&] { return &lost.obj(); }));
        }
        for (auto& look : looks) { found.push_back(look.get()); }
        drain_worker_thread_debugmsgs();
    });
    CHECK(found.front() != nullptr);
    CHECK(std::ranges::all_of(found, [&](const auto* type) { return type == found.front(); }));
    CHECK(lost.is_valid());
}

/// People and the liquid of tanks are shared by the whole game, so a worker keeps nothing of a
/// square that has them.
TEST_CASE(
    "a worker leaves a square with people or a tank to the game thread", "[mapgen][thread_pool]") {
    clear_all_state();
    const auto people = override_option("STATIC_NPC", "true");
    const auto dim = worker_dimension("shared");
    const auto cabin = project_combine(point_abs_om(52, 40), tripoint_om_omt(30, 30, 0));
    const auto roof = project_combine(point_abs_om(52, 40), tripoint_om_omt(60, 30, 1));
    prepare_worker_reads(dim.overmaps(), cabin);
    prepare_worker_reads(dim.overmaps(), roof);
    set_terrain(dim.overmaps(), cabin, "bandit_cabin");
    set_terrain(dim.overmaps(), roof, "shelter_roof_2");
    const auto before = dim.overmaps().get_overmap_npcs().size();

    for (const auto& pos : {cabin, roof}) {
        CAPTURE(pos);
        CHECK_FALSE(worker_makes(dim.squares(), pos));
        CHECK_FALSE(is_there(dim.squares(), pos));
    }
    CHECK(dim.overmaps().get_overmap_npcs().size() == before);

    CHECK(dim.squares().generate_omt(cabin, {}).is_generated());
    CHECK(dim.squares().generate_omt(roof, {}).is_generated());
    CHECK(dim.overmaps().get_overmap_npcs().size() > before);
}

TEST_CASE("a square comes out the same whichever thread makes it", "[mapgen][thread_pool]") {
    clear_all_state();
    const auto pos = project_combine(point_abs_om(56, 40), tripoint_om_omt(30, 30, 0));
    const auto make = [&](const bool on_worker) {
        const auto dim = worker_dimension("same");
        prepare_worker_reads(dim.overmaps(), pos);
        set_terrain(dim.overmaps(), pos, "field");
        if (on_worker) {
            REQUIRE(worker_makes(dim.squares(), pos));
        } else {
            REQUIRE(dim.squares().generate_omt(pos, {}).is_generated());
        }
        return saved(dim.squares(), pos);
    };
    CHECK(make(true) == make(false));
}

/// A job that a worker gives back ends in one of three ways. Each makes the square once.
TEST_CASE("a stopped lazy job makes its square once", "[mapgen][thread_pool]") {
    clear_all_state();
    const auto people = override_option("STATIC_NPC", "true");
    const auto dim = worker_dimension("lazy");
    const auto place = [](const int x) {
        return project_combine(point_abs_om(60, 40), tripoint_om_omt(x, 30, 0));
    };
    for (const auto x : {20, 40, 60, 80}) {
        prepare_worker_reads(dim.overmaps(), place(x));
        set_terrain(dim.overmaps(), place(x), one_person);
    }
    auto& zones = zone_manager::get_manager();
    const auto counts = [&] {
        return std::pair{dim.overmaps().get_overmap_npcs().size(),
                         zones.get_zones(faction_id("test_faction")).size()};
    };
    using access = submap_load_manager_test_access;

    // What the game thread alone adds for one such square.
    const auto start = counts();
    CHECK(dim.squares().generate_omt(place(20), {}).is_generated());
    flush_deferred_zones();
    const auto one = std::pair{counts().first - start.first, counts().second - start.second};
    REQUIRE(one.first == 1);
    REQUIRE(one.second > 0);

    const auto check = [&](const int x, const auto& end) {
        CAPTURE(x);
        const auto before = counts();
        REQUIRE(access::start(dim.id, place(x)));
        REQUIRE(access::pending() == 1);
        end(place(x));
        CHECK(access::pending() == 0);
        CHECK(is_there(dim.squares(), place(x)));
        CHECK(counts().first - before.first == one.first);
        CHECK(counts().second - before.second == one.second);
    };
    check(40, [&](const tripoint_abs_omt& pos) { access::reap(dim.id, pos); });
    check(60, [&](const tripoint_abs_omt& pos) { access::finish(dim.id, pos); });
    check(80, [&](const tripoint_abs_omt&) { submap_loader.drain_lazy_loads(); });
}

/// The loader takes a job in a later turn. The square that the game thread then makes in its place
/// was of that turn, and its items were younger than those that a worker had made.
TEST_CASE("a square with people is as old as its job", "[mapgen][thread_pool]") {
    clear_all_state();
    const auto people = override_option("STATIC_NPC", "true");
    const auto start = calendar::turn;
    const auto pos = project_combine(point_abs_om(64, 44), tripoint_om_omt(30, 30, 0));
    using access = submap_load_manager_test_access;
    const auto make = [&](const bool as_job) {
        const auto dim = worker_dimension("age");
        const auto turn = restore_on_out_of_scope<time_point>(calendar::turn);
        prepare_worker_reads(dim.overmaps(), pos);
        set_terrain(dim.overmaps(), pos, one_person);
        if (as_job) {
            REQUIRE(access::start(dim.id, pos));
            REQUIRE(access::ends(dim.id, pos, std::chrono::seconds(60)));
            calendar::turn += 1_hours;
            access::finish(dim.id, pos);
            CHECK(calendar::turn == start + 1_hours);
        } else {
            REQUIRE(dim.squares().generate_omt(pos, {}).is_generated());
        }
        CHECK(people_at(dim.overmaps(), pos).size() == 1);
        return saved(dim.squares(), pos);
    };
    CHECK(make(true) == make(false));
}

/// Workers end their squares in any order, and people got their ids in that order.
TEST_CASE("people get the same ids whichever map job ends first", "[mapgen][thread_pool]") {
    clear_all_state();
    const auto people = override_option("STATIC_NPC", "true");
    const auto first = GENERATE(0, 1);
    CAPTURE(first);
    const auto dim = worker_dimension("ids");
    const auto places = std::array{
        project_combine(point_abs_om(68, 44), tripoint_om_omt(30, 30, 0)),
        project_combine(point_abs_om(68, 44), tripoint_om_omt(60, 30, 0)),
    };
    for (const auto& pos : places) {
        prepare_worker_reads(dim.overmaps(), pos);
        set_terrain(dim.overmaps(), pos, one_person);
    }
    using access = submap_load_manager_test_access;
    for (const auto at : {first, 1 - first}) {
        REQUIRE(access::start(dim.id, places[at]));
        REQUIRE(access::ends(dim.id, places[at], std::chrono::seconds(60)));
    }

    submap_loader.drain_lazy_loads();

    const auto west = people_at(dim.overmaps(), places[0]);
    const auto east = people_at(dim.overmaps(), places[1]);
    REQUIRE(west.size() == 1);
    REQUIRE(east.size() == 1);
    CHECK(east.front().get_value() == west.front().get_value() + 1);
}

/// Without workers the loader made a square at the start of its job.
TEST_CASE("a pool without workers leaves a job for the loader as well", "[mapgen][thread_pool]") {
    clear_all_state();
    const auto people = override_option("STATIC_NPC", "true");
    const auto pool = pool_without_workers{};
    const auto dim = worker_dimension("alone");
    const auto field = project_combine(point_abs_om(72, 44), tripoint_om_omt(30, 30, 0));
    const auto still = project_combine(point_abs_om(72, 44), tripoint_om_omt(60, 30, 0));
    prepare_worker_reads(dim.overmaps(), field);
    prepare_worker_reads(dim.overmaps(), still);
    set_terrain(dim.overmaps(), field, "field");
    set_terrain(dim.overmaps(), still, one_person);
    using access = submap_load_manager_test_access;

    REQUIRE(access::start(dim.id, field));
    REQUIRE(access::start(dim.id, still));
    CHECK(access::pending() == 2);
    CHECK(is_there(dim.squares(), field));
    // The job stopped as one of a worker does.
    CHECK_FALSE(is_there(dim.squares(), still));
    CHECK(people_at(dim.overmaps(), still).empty());

    access::next_turn();
    CHECK(access::pending() == 0);
    CHECK(is_there(dim.squares(), still));
    CHECK(people_at(dim.overmaps(), still).size() == 1);
}

TEST_CASE("a save takes the map jobs that are still open", "[mapgen][save][thread_pool]") {
    clear_all_state();
    const auto people = override_option("STATIC_NPC", "true");
    const auto dim = worker_dimension("open");
    const auto pos = project_combine(point_abs_om(76, 44), tripoint_om_omt(30, 30, 0));
    prepare_worker_reads(dim.overmaps(), pos);
    set_terrain(dim.overmaps(), pos, one_person);
    using access = submap_load_manager_test_access;
    REQUIRE(access::start(dim.id, pos));

    REQUIRE(g->save(false));

    CHECK(access::pending() == 0);
    REQUIRE(is_there(dim.squares(), pos));
    CHECK(people_at(dim.overmaps(), pos).size() == 1);
    const auto made = saved(dim.squares(), pos);
    dim.squares().unload_omt(pos, false);
    REQUIRE(dim.squares().preload_omt(pos));
    CHECK(saved(dim.squares(), pos) == made);
}

/// load_or_plan() reads saved squares on workers without the overmaps around them.
TEST_CASE("a changed square at a border is loaded as it was saved", "[mapgen][thread_pool]") {
    clear_all_state();
    const auto dim = worker_dimension("saved");
    const auto pos = project_combine(point_abs_om(64, 40), tripoint_om_omt(0, 90, 0));
    prepare_worker_reads(dim.overmaps(), pos);
    set_terrain(dim.overmaps(), pos, "field");
    REQUIRE(dim.squares().generate_omt(pos, {}).is_generated());
    const auto corner = project_to<coords::sm>(pos);
    dim.squares().lookup_submap_in_memory(corner)->set_ter(point_sm_ms(3, 3), t_floor);
    const auto before = saved(dim.squares(), pos);
    dim.squares().unload_omt(pos);
    REQUIRE_FALSE(is_there(dim.squares(), pos));

    submap_loader.load_or_plan(dim.id, {pos.xy()});

    REQUIRE(is_there(dim.squares(), pos));
    CHECK(saved(dim.squares(), pos) == before);
}

TEST_CASE("a building comes out the same whichever thread makes it", "[mapgen][thread_pool]") {
    clear_all_state();
    const auto pos = project_combine(point_abs_om(68, 40), tripoint_om_omt(90, 90, 0));
    const auto make = [&](const bool on_worker) {
        const auto dim = worker_dimension("building");
        prepare_worker_reads(dim.overmaps(), pos);
        // Signs, vehicles and items.
        // Every mapgen of this terrain places a sign.
        set_terrain(dim.overmaps(), pos, "s_teashop");
        if (on_worker) {
            REQUIRE(worker_makes(dim.squares(), pos));
        } else {
            REQUIRE(dim.squares().generate_omt(pos, {}).is_generated());
        }
        return saved(dim.squares(), pos);
    };
    CHECK(make(true) == make(false));
}

/// An overmap that is being filled exists. Saying that it does not would be remembered.
TEST_CASE(
    "a worker is not told that an overmap in the making does not exist", "[overmap][thread_pool]") {
    clear_all_state();
    // Without workers the loop below would run on this thread and never end.
    if (get_thread_pool().num_workers() == 0) { return; }
    const auto dim = worker_dimension("filling");
    const auto loc = point_abs_om(72, 40);
    auto& buffer = dim.overmaps();
    auto started = std::atomic<bool>(false);
    auto filled = std::atomic<bool>(false);
    auto worker = get_thread_pool().submit_returning([&] {
        auto refused = 0;
        auto missing_after_refusal = 0;
        while (!filled) {
            try {
                if (buffer.get_existing(loc) == nullptr && refused > 0) { ++missing_after_refusal; }
            } catch (const overmap_not_ready&) { ++refused; }
            started = true;
        }
        return std::pair{refused, missing_after_refusal};
    });
    // Also if get() throws, the worker ends before what it reads goes.
    const auto stop = on_out_of_scope([&] {
        filled = true;
        if (worker.valid()) { worker.wait(); }
    });
    while (!started) { std::this_thread::yield(); }

    buffer.get(loc);
    filled = true;

    const auto [refused, missing] = worker.get();
    CHECK(refused > 0);
    CHECK(missing == 0);
}

/// Squares convert what they hold by their own version. An older one in the global, left by another
/// file, changed the speed of vehicles.
TEST_CASE("a square is read with its own version", "[mapgen]") {
    clear_all_state();
    clear_map();
    auto& here = get_map();
    auto* const veh =
        here.add_vehicle(vproto_id("car"), tripoint_bub_ms(60, 60, 0), 0_degrees, 0, 0);
    REQUIRE(veh != nullptr);
    veh->velocity = 1000;
    const auto dim = here.get_bound_dimension();
    const auto at = veh->abs_sm_pos;
    auto* const own = MAPBUFFER_REGISTRY.get(dim).lookup_submap_in_memory(at);
    REQUIRE(own != nullptr);
    auto text = std::stringstream{};
    auto jsout = JsonOut(text);
    jsout.start_object();
    own->store(jsout);
    jsout.end_object();

    const auto restore = restore_on_out_of_scope(savegame_loading_version);
    savegame_loading_version = 25;
    auto read = submap(at, dim);
    auto jsin = JsonIn(text);
    jsin.start_object();
    while (!jsin.end_object()) {
        const auto name = jsin.get_member_name();
        read.load(jsin, name, savegame_version, project_to<coords::ms>(at), dim);
    }

    REQUIRE(read.vehicles.size() == 1);
    CHECK(read.vehicles.front()->velocity == 1000);
}

/// Lua of mapgen runs on the game thread while it has a square in the making, and can drain the
/// lazy loads there. A worker that waited for that square would then never end.
TEST_CASE(
    "a lazy job does not wait for a square that the game thread makes", "[mapgen][thread_pool]") {
    clear_all_state();
    const auto people = override_option("STATIC_NPC", "true");
    const auto dim = worker_dimension("claimed");
    const auto pos = project_combine(point_abs_om(76, 40), tripoint_om_omt(30, 30, 0));
    prepare_worker_reads(dim.overmaps(), pos);
    set_terrain(dim.overmaps(), pos, one_person);
    using access = submap_load_manager_test_access;
    const auto before = dim.overmaps().get_overmap_npcs().size();

    auto claim = std::optional<omt_claim>(std::in_place, dim.squares(), pos);
    REQUIRE(access::start(dim.id, pos));
    const auto ended = access::ends(dim.id, pos, std::chrono::seconds(60));
    CHECK(ended);
    // Let a worker that does wait go, so that the test ends.
    if (!ended) { claim.reset(); }
    submap_loader.drain_lazy_loads();
    CHECK(access::pending() == 0);
    // The square is the business of whoever has it, further up.
    CHECK_FALSE(is_there(dim.squares(), pos));
    claim.reset();

    CHECK(dim.squares().generate_omt(pos, {}).is_generated());
    CHECK(dim.overmaps().get_overmap_npcs().size() == before + 1);
}

/// Placing a special changes the terrain and the arguments that lazy jobs read.
TEST_CASE("placing a special waits for the lazy jobs", "[overmap][mapgen][thread_pool]") {
    clear_all_state();
    const auto dim = worker_dimension("placed");
    const auto loc = point_abs_om(80, 40);
    const auto origin = tripoint_om_omt(60, 60, 0);
    using access = submap_load_manager_test_access;
    auto places = std::vector<tripoint_abs_omt>();
    for (const auto x : std::views::iota(0, 6)) {
        places.push_back(project_combine(loc, tripoint_om_omt(40 + 8 * x, 90, 0)));
        prepare_worker_reads(dim.overmaps(), places.back());
        set_terrain(dim.overmaps(), places.back(), "field");
    }
    auto& om = dim.overmaps().get(loc);
    for (const auto x : std::views::iota(50, 71)) {
        for (const auto y : std::views::iota(50, 71)) {
            om.ter_set(tripoint_om_omt(x, y, 0), oter_id("field"));
            om.ter_set(tripoint_om_omt(x, y, -1), oter_id("empty_rock"));
        }
    }
    for (const auto& pos : places) { REQUIRE(access::start(dim.id, pos)); }

    REQUIRE(dim.overmaps().place_special_at(
        {.special = overmap_special_id("Evac Shelter"), .places = {project_combine(loc, origin)}}));

    CHECK(access::pending() == 0);
    for (const auto& pos : places) { CHECK(is_there(dim.squares(), pos)); }
}

/// The server lends a square once. A second request for one that the game does not hold must not
/// count as "nobody made it", or the square is made anew over the saved one. It does not end the
/// game either: blank ground stands there, and nothing of it is stored.
TEST_CASE("a square that is lent already is left out", "[mapgen][save][thread_pool]") {
    clear_all_state();
    const auto dim = worker_dimension("lent");
    const auto loc = point_abs_om(84, 40);
    const auto pos = project_combine(loc, tripoint_om_omt(30, 30, 0));
    const auto other = project_combine(loc, tripoint_om_omt(32, 30, 0));
    prepare_worker_reads(dim.overmaps(), pos);
    set_terrain(dim.overmaps(), pos, "field");
    set_terrain(dim.overmaps(), other, "field");
    const auto base = project_to<coords::sm>(pos);
    REQUIRE(dim.squares().generate_omt(pos, {}).is_generated());
    dim.squares().lookup_submap_in_memory(base)->set_ter(point_sm_ms(3, 3), t_floor);
    const auto before = saved(dim.squares(), pos);
    dim.squares().unload_omt(pos);

    // The loan of a read that failed.
    auto* const world = g->get_active_world();
    REQUIRE(world->borrow_map_omt(dim.id.str(), pos, [](JsonIn& jsin) { jsin.skip_value(); }));
    using access = submap_load_manager_test_access;
    const auto is_blank = [&] {
        const auto* const sm = dim.squares().lookup_submap_in_memory(base);
        return sm != nullptr && sm->get_ter(point_sm_ms(3, 3)) == t_null;
    };
    // Neither a save nor an unload stores the blank, or ends the loan.
    const auto drop = [&] {
        dim.squares().save();
        dim.squares().unload_omt(pos);
    };

    CHECK_NOTHROW(dim.squares().lookup_submap(base));
    CHECK(unread_land::stands_on());
    CHECK(is_blank());
    drop();
    CHECK_NOTHROW(submap_loader.load_or_plan(dim.id, {pos.xy()}));
    CHECK(is_blank());
    drop();

    // The jobs of the queued squares read for nobody, so no save is stopped.
    unread_land::new_game();
    REQUIRE(access::start(dim.id, pos));
    CHECK_NOTHROW(access::finish(dim.id, pos));
    CHECK(is_blank());
    drop();

    // The other job of the same batch goes on.
    const auto limit = std::chrono::seconds(60);
    REQUIRE(access::start(dim.id, pos));
    REQUIRE(access::start(dim.id, other));
    REQUIRE(access::ends(dim.id, other, limit));
    CHECK_NOTHROW(access::reap(dim.id, pos));
    CHECK(access::pending() == 0);
    CHECK(is_blank());
    CHECK(is_there(dim.squares(), other));
    drop();
    dim.squares().unload_omt(other);

    REQUIRE(access::start(dim.id, pos));
    REQUIRE(access::start(dim.id, other));
    CHECK_NOTHROW(submap_loader.drain_lazy_loads());
    CHECK(is_blank());
    CHECK(is_there(dim.squares(), other));
    drop();

    CHECK_FALSE(unread_land::stands_on());

    world->give_back_map_omt(dim.id.str(), pos, {});
    REQUIRE(dim.squares().preload_omt(pos));
    CHECK(saved(dim.squares(), pos) == before);
}

/// A saved square without a single submap has nothing that could be lost.
TEST_CASE("a square that the server cannot read is not made anew", "[mapgen][save]") {
    clear_all_state();
    const auto dim = worker_dimension("unread");
    const auto pos = tripoint_abs_omt(84 * OMAPX + 30, 41 * OMAPY + 30, 0);
    prepare_worker_reads(dim.overmaps(), pos);
    set_terrain(dim.overmaps(), pos, "field");
    const auto base = project_to<coords::sm>(pos);
    REQUIRE(dim.squares().generate_omt(pos, {}).is_generated());
    dim.squares().lookup_submap_in_memory(base)->set_ter(point_sm_ms(3, 3), t_floor);
    const auto before = saved(dim.squares(), pos);
    dim.squares().save();
    dim.squares().unload_omt(pos);

    auto* database = static_cast<sqlite3*>(nullptr);
    const auto close = on_out_of_scope([&] { sqlite3_close(database); });
    const auto path = g->get_active_world()->info->folder_path() + "/map.sqlite3";
    REQUIRE(sqlite3_open(path.c_str(), &database) == SQLITE_OK);
    const auto run = [&](const char* const sql) {
        return sqlite3_exec(database, sql, nullptr, nullptr, nullptr);
    };
    // What load_or_generate does, with a table that is away only for the load.
    REQUIRE(run("ALTER TABLE files RENAME TO files_away") == SQLITE_OK);
    auto* found = static_cast<submap*>(nullptr);
    found = dim.squares().lookup_submap(base);
    REQUIRE(run("ALTER TABLE files_away RENAME TO files") == SQLITE_OK);
    CHECK(unread_land::stands_on());
    if (found == nullptr) { dim.squares().generate_omt(pos, {}); }

    dim.squares().save();
    dim.squares().unload_omt(pos);
    REQUIRE(dim.squares().preload_omt(pos));
    CHECK(saved(dim.squares(), pos) == before);
}

/// A save waits for the jobs of the queued squares. A job that the server fails must not stop it,
/// and must leave nothing behind that the next turn trips over.
TEST_CASE(
    "a job that cannot read its square leaves the next turn whole", "[mapgen][save][thread_pool]") {
    clear_all_state();
    if (get_thread_pool().num_workers() == 0) { return; }
    const auto dim = worker_dimension("unread_job");
    const auto pos = tripoint_abs_omt(84 * OMAPX + 30, 43 * OMAPY + 30, 0);
    prepare_worker_reads(dim.overmaps(), pos);
    set_terrain(dim.overmaps(), pos, "field");
    REQUIRE(dim.squares().generate_omt(pos, {}).is_generated());
    dim.squares().save();
    dim.squares().unload_omt(pos);

    auto* database = static_cast<sqlite3*>(nullptr);
    const auto close = on_out_of_scope([&] { sqlite3_close(database); });
    const auto path = g->get_active_world()->info->folder_path() + "/map.sqlite3";
    REQUIRE(sqlite3_open(path.c_str(), &database) == SQLITE_OK);
    const auto run = [&](const char* const sql) {
        return sqlite3_exec(database, sql, nullptr, nullptr, nullptr);
    };
    using access = submap_load_manager_test_access;
    capture_debugmsg_during([&] {
        REQUIRE(run("ALTER TABLE files RENAME TO files_away") == SQLITE_OK);
        REQUIRE(access::start(dim.id, pos));
        REQUIRE(access::ends(dim.id, pos, std::chrono::seconds(60)));
        REQUIRE(run("ALTER TABLE files_away RENAME TO files") == SQLITE_OK);
        // What a save does first, and what the next turn does.
        CHECK_NOTHROW(submap_loader.drain_lazy_loads());
        CHECK_NOTHROW(access::next_turn());
    });
    CHECK(access::pending() == 0);
}

TEST_CASE("a saved square without a submap is made", "[mapgen][save]") {
    clear_all_state();
    const auto dim = worker_dimension("hollow");
    const auto pos = project_combine(point_abs_om(96, 40), tripoint_om_omt(30, 30, 0));
    prepare_worker_reads(dim.overmaps(), pos);
    set_terrain(dim.overmaps(), pos, "field");
    g->get_active_world()->write_map_omt(dim.id.str(), pos, [](std::ostream& out) { out << "[]"; });
    const auto base = project_to<coords::sm>(pos);

    const auto messages = capture_debugmsg_during([&] {
        CHECK(dim.squares().lookup_submap(base) == nullptr);
        CHECK(dim.squares().generate_omt(pos, {}).is_generated());
    });
    CHECK(messages.empty());

    // What was made is saved.
    REQUIRE(is_there(dim.squares(), pos));
    dim.squares().lookup_submap_in_memory(base)->set_ter(point_sm_ms(3, 3), t_floor);
    const auto made = saved(dim.squares(), pos);
    dim.squares().unload_omt(pos);
    REQUIRE(dim.squares().preload_omt(pos));
    CHECK(saved(dim.squares(), pos) == made);
}

/// A square reads the overmaps around only for a sign or graffiti, and then the game thread does
/// it.
TEST_CASE("a sign stops a worker only if a saved overmap is not loaded", "[mapgen][thread_pool]") {
    clear_all_state();
    const auto dim = worker_dimension("sign");
    const auto loc = point_abs_om(88, 40);
    const auto neighbor = loc + point_rel_om(1, 0);
    const auto pos = project_combine(loc, tripoint_om_omt(30, 30, 0));
    // An overmap that is made loads its saved neighbors, one that is loaded does not.
    dim.overmaps().get(neighbor);
    // Every mapgen of this terrain places a sign.
    set_terrain(dim.overmaps(), pos, "s_teashop");
    g->get_active_world()->start_save_tx();
    dim.overmaps().save(dim.id);
    g->get_active_world()->commit_save_tx();
    unload_overmapbuffer_dimension(dim.id);
    prepare_worker_reads(dim.overmaps(), pos);
    CHECK(dim.overmaps().is_unloaded_save(neighbor));
    const auto status =
        get_thread_pool()
            .submit_returning([&] {
                return dim.squares()
                    .generate_omt(pos, {.defer_postprocess_hooks = true, .worker_safe = true})
                    .status;
            })
            .get();
    CHECK(status == mapgen_result_status::needs_main_thread);
    CHECK_FALSE(is_there(dim.squares(), pos));

    CHECK(dim.squares().generate_omt(pos, {}).is_generated());
    CHECK_FALSE(dim.overmaps().is_unloaded_save(neighbor));

    auto signs = 0;
    for (const auto x : {0, 1}) {
        for (const auto y : {0, 1}) {
            const auto* const sm = dim.squares().lookup_submap_in_memory(
                project_to<coords::sm>(pos) + point_rel_sm(x, y));
            REQUIRE(sm);
            for (auto tx = 0; tx < SEEX; ++tx) {
                for (auto ty = 0; ty < SEEY; ++ty) { signs += sm->has_signage({tx, ty}); }
            }
        }
    }
    CHECK(signs > 0);
}

/// Lua of mapgen runs while the square is in the making, and can drain the lazy loads.
TEST_CASE("Lua of mapgen can drain a lazy job for its own square", "[mapgen][thread_pool]") {
    clear_all_state();
    const auto dim = worker_dimension("drained");
    const auto pos = project_combine(point_abs_om(92, 40), tripoint_om_omt(30, 30, 0));
    prepare_worker_reads(dim.overmaps(), pos);
    set_terrain(dim.overmaps(), pos, "slimepit");
    using access = submap_load_manager_test_access;

    auto& lua = DynamicDataLoader::get_instance().lua->lua;
    auto slimepit = sol::table(lua["game"]["mod_runtime"]["bn"]["slimepit"]);
    const auto draw = sol::protected_function(slimepit["draw"]);
    const auto restore = on_out_of_scope([&] { slimepit["draw"] = draw; });
    auto draws = 0;
    auto ended = false;
    slimepit.set_function("draw", [&](sol::variadic_args args) {
        if (++draws == 1 && access::start(dim.id, pos)) {
            // A worker that waits for this square would hang the drain, so look first.
            ended = access::ends(dim.id, pos, std::chrono::seconds(60));
            if (ended) { submap_loader.drain_lazy_loads(); }
        }
        const auto result = draw(args);
        CHECK(result.valid());
    });

    CHECK(dim.squares().generate_omt(pos, {}).is_generated());

    CHECK(draws == 1);
    CHECK(ended);
    submap_loader.drain_lazy_loads();
    CHECK(access::pending() == 0);
    CHECK(is_there(dim.squares(), pos));
}

/// A square older than version 27 counts its turns six times as long. item::deserialize() converts
/// it, once.
TEST_CASE("the items of an old square are converted once", "[mapgen]") {
    clear_all_state();
    clear_map();
    auto& here = get_map();
    const auto spot = tripoint_bub_ms(60, 60, 0);
    auto rock = item::spawn("rock");
    rock->set_birthday(calendar::turn_zero + 100_turns);
    here.add_item(spot, std::move(rock));
    const auto dim = here.get_bound_dimension();
    const auto at = project_to<coords::sm>(map_local_to_abs(here, spot));
    auto* const own = MAPBUFFER_REGISTRY.get(dim).lookup_submap_in_memory(at);
    REQUIRE(own != nullptr);
    auto text = std::stringstream{};
    auto jsout = JsonOut(text);
    jsout.start_object();
    own->store(jsout);
    jsout.end_object();

    auto read = submap(at, dim);
    auto jsin = JsonIn(text);
    jsin.start_object();
    while (!jsin.end_object()) {
        const auto name = jsin.get_member_name();
        read.load(jsin, name, 26, project_to<coords::ms>(at), dim);
    }

    auto births = std::vector<time_point>();
    for (const auto x : std::views::iota(0, SEEX)) {
        for (const auto y : std::views::iota(0, SEEY)) {
            for (const auto* const it : read.get_items(point_sm_ms(x, y))) {
                births.push_back(it->birthday());
            }
        }
    }
    REQUIRE(births.size() == 1);
    CHECK(births.front() == calendar::turn_zero + 600_turns);
}

/// A change of z-level clears the scent of every submap while lazy jobs add new ones.
TEST_CASE("clearing the scent waits for a thread that adds submaps", "[mapgen][thread_pool]") {
    clear_all_state();
    if (get_thread_pool().num_workers() == 0) { return; }
    const auto dim = worker_dimension("scent");
    const auto pos = tripoint_abs_sm(0, 0, 0);
    auto sm = std::make_unique<submap>(pos, dim.id);
    dim.squares().add_submap(pos, sm);

    auto holding = std::promise<void>();
    auto cleared = std::promise<void>();
    auto cleared_under_the_lock = false;
    auto worker = get_thread_pool().submit_returning([&] {
        // The lock that add_submap() takes is held until this returns.
        dim.squares().for_each_submap([&](const auto&) {
            holding.set_value();
            cleared_under_the_lock =
                cleared.get_future().wait_for(std::chrono::seconds(2)) == std::future_status::ready;
        });
    });
    holding.get_future().wait();
    g->scent.reset();
    cleared.set_value();
    worker.get();

    CHECK_FALSE(cleared_under_the_lock);
}
