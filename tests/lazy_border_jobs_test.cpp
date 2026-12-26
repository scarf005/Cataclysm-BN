#include "avatar.h"
#include "calendar.h"
#include "cata_utility.h"
#include "catalua/catalua_impl.h"
#include "catalua_sol.h"
#include "catch/catch.hpp"
#include "clzones.h"
#include "coordinates.h"
#include "faction.h"
#include "game/map_constants.h"
#include "init.h"
#include "map/mapbuffer.h"
#include "map/submap.h"
#include "map/submap_load_manager.h"
#include "mapgen/mapgen_async.h"
#include "overmap/overmapbuffer.h"
#include "overmap/overmapbuffer_registry.h"
#include "state_helpers.h"
#include "type_id.h"

#include <algorithm>
#include <exception>
#include <future>
#include <map>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {

/// The jobs of the map loader are private; the explicit instantiation reaches them without changing
/// the game's headers.
auto& border_jobs(submap_load_manager& loader);
template <auto Member> struct open_border_jobs {
    friend auto& border_jobs(submap_load_manager& loader) { return loader.*Member; }
};
template struct open_border_jobs<&submap_load_manager::lazy_omt_futures_>;

template <typename Key, typename Result>
auto failed_job(const std::map<Key, std::future<Result>>& /*jobs*/) -> std::future<Result> {
    auto job = std::promise<Result>{};
    job.set_exception(std::make_exception_ptr(std::runtime_error("unreadable square")));
    return job.get_future();
}

/// Two squares beyond the loaded map with a Lua hook that notes each square it runs for. The jobs
/// of the squares leave a hook and a zone each, through the calls that mapgen makes.
class two_border_squares {
public:
    two_border_squares();
    two_border_squares(const two_border_squares&) = delete;
    auto operator=(const two_border_squares&) -> two_border_squares& = delete;
    ~two_border_squares();

    /// What the job of square `at` does and leaves.
    template <typename Result> auto run_job(const size_t at) const -> Result {
        auto result = Result{.generation = {.status = mapgen_result_status::generated}};
        const auto scope = mapgen_outbox_scope(result.outbox);
        push_deferred_mapgen_hook({
            .dim = dim,
            .omt_pos = squares[at],
            .when = calendar::turn_zero + 1_turns * static_cast<int>(at),
        });
        const auto corner = project_to<coords::ms>(squares[at]);
        defer_zone_add(zone_prefix + std::to_string(at), zone_type_id("NO_AUTO_PICKUP"), your_fac,
                       false, true, corner, corner);
        return result;
    }
    /// The squares whose hook ran and whose zone was added, in that order.
    auto applied() const -> std::vector<std::string>;

    const dimension_id dim = MAPBUFFER.get_dimension_id();
    std::vector<tripoint_abs_omt> squares;
    /// Whether one of the squares had an extra when a hook last ran.
    mutable bool hook_saw_extra = false;

private:
    static constexpr auto zone_prefix = "border job ";
    static auto clear_zones() -> void;

    cata::lua_state& state_ = *DynamicDataLoader::get_instance().lua;
    sol::table hooks_ = state_.lua["game"]["hooks"].get<sol::table>();
    sol::object previous_ = hooks_["on_mapgen_postprocess"].get<sol::object>();
    std::vector<std::string> hook_calls_;
};

two_border_squares::two_border_squares() {
    clear_all_state();
    clear_zones();
    const auto here = project_to<coords::omt>(get_avatar().abs_pos());
    for (const auto x : {40, 41}) {
        squares.push_back(here + tripoint_rel_omt(x, 40, 0));
        REQUIRE(MAPBUFFER.generate_omt(squares.back(), {}).is_generated());
    }
    auto hooks = state_.lua.create_table();
    hooks[1] = [this](const sol::table& params) {
        const auto at = to_turns<int>(params.get<time_point>("when") - calendar::turn_zero);
        hook_calls_.push_back("hook " + std::to_string(at));
        hook_saw_extra = std::ranges::any_of(squares, [this](const auto& square) {
            return get_overmapbuffer(dim).has_extra(square);
        });
    };
    hooks_["on_mapgen_postprocess"] = hooks;
    refresh_mapgen_postprocess_hook_presence(state_);
}

two_border_squares::~two_border_squares() {
    hooks_["on_mapgen_postprocess"] = previous_;
    refresh_mapgen_postprocess_hook_presence(state_);
    clear_zones();
    for (const auto& square : squares) { MAPBUFFER.unload_omt(square, false); }
}

auto two_border_squares::applied() const -> std::vector<std::string> {
    auto all = hook_calls_;
    for (const auto& zone : zone_manager::get_manager().get_zones()) {
        const auto name = zone.get().get_name();
        if (name.starts_with(zone_prefix)) { all.push_back(name); }
    }
    return all;
}

auto two_border_squares::clear_zones() -> void {
    auto& zones = zone_manager::get_manager();
    for (;;) {
        auto all = zones.get_zones();
        const auto found = std::ranges::find_if(all, [](const auto& zone) {
            return zone.get().get_name().starts_with(zone_prefix);
        });
        if (found == all.end()) { return; }
        zones.remove(found->get());
    }
}

const auto in_place_order =
    std::vector<std::string>{"hook 0", "hook 1", "border job 0", "border job 1"};

/// A job that has ended.
template <typename Key, typename Result>
auto ended_job(const std::map<Key, std::future<Result>>& /*jobs*/, const auto& work)
    -> std::future<Result> {
    auto job = std::promise<Result>{};
    job.set_value(work.template operator()<Result>());
    return job.get_future();
}

} // namespace

/// Workers end their squares in any order. Zones and the hooks of Lua mods came in that order, so
/// the same game gave the zones another order, and a hook that builds on an earlier one another
/// map.
TEST_CASE("what map jobs leave comes in the order of the places", "[map][lazy_border]") {
    const auto first_to_end = GENERATE(size_t{0}, size_t{1});
    CAPTURE(first_to_end);
    const auto border = two_border_squares();
    auto loader = submap_load_manager{};
    auto& jobs = border_jobs(loader);
    for (const auto at : {first_to_end, 1 - first_to_end}) {
        jobs.emplace(
            std::pair(border.dim, border.squares[at]),
            ended_job(jobs, [&]<typename Result>() { return border.run_job<Result>(at); }));
    }
    // A shift of the map runs what is queued. It must not take part of what the jobs left.
    run_deferred_mapgen_hooks();
    CHECK(border.applied().empty());

    loader.drain_lazy_loads();

    CHECK(border.applied() == in_place_order);
}

/// The same for a job that the loader starts itself.
TEST_CASE("a map job keeps its hooks until the loader takes it", "[map][lazy_border]") {
    const auto border = two_border_squares();
    const auto start = project_to<coords::sm>(border.squares[1]).xy() + point_rel_sm(20, 0);
    auto loader = submap_load_manager{};
    const auto handle = loader.request_load(
        load_request_source::lazy_border, border.dim, start, start + point_rel_sm(1, 1));
    const auto cleanup = on_out_of_scope([&] {
        loader.release_load(handle);
        loader.drain_lazy_loads();
        for (auto z = -OVERMAP_DEPTH; z <= OVERMAP_HEIGHT; ++z) {
            MAPBUFFER.unload_omt({project_to<coords::omt>(start), z}, false);
        }
    });
    auto& jobs = border_jobs(loader);
    // An update starts a few levels. Those of only rock or air run no hook, so go on to the ground.
    const auto ground = std::pair(border.dim, tripoint_abs_omt(project_to<coords::omt>(start), 0));
    for (auto updates = 0; updates < OVERMAP_LAYERS && !jobs.contains(ground); ++updates) {
        loader.update();
    }
    REQUIRE(jobs.contains(ground));
    for (const auto& [key, job] : jobs) { job.wait(); }
    const auto before = border.applied();
    run_deferred_mapgen_hooks();
    CHECK(border.applied() == before);

    loader.drain_lazy_loads();

    CHECK(border.applied().size() > before.size());
}

/// exp-server must hear of an extra only when its square is taken. One job leaves an extra, and
/// another leaves one and then gives its square up. Nothing may show before the loader takes the
/// jobs, and then only the first extra. The Lua hook of the square must find it there, as it does
/// for a square made on the game thread.
TEST_CASE("the extra of a map job waits until the loader takes it", "[map][lazy_border][extras]") {
    const auto border = two_border_squares();
    auto& overmaps = get_overmapbuffer(border.dim);
    const auto extra = string_id<map_extra>("mx_test_path_cost");
    const auto clear_extras = [&] {
        for (const auto& square : border.squares) { overmaps.delete_extra(square); }
    };
    clear_extras();
    const auto cleanup = on_out_of_scope(clear_extras);
    auto loader = submap_load_manager{};
    auto& jobs = border_jobs(loader);
    for (const auto at : {size_t{0}, size_t{1}}) {
        const auto work = [&]<typename Result>() {
            auto result = border.run_job<Result>(at);
            const auto scope = mapgen_outbox_scope(result.outbox);
            push_deferred_autonote(
                {.dim = border.dim, .omt_pos = border.squares[at], .extra_id = extra.str()});
            if (at == 1) {
                give_up_mapgen_job({});
                result.generation = {};
            }
            return result;
        };
        jobs.emplace(std::pair(border.dim, border.squares[at]), ended_job(jobs, work));
    }
    run_deferred_autonotes();
    CHECK_FALSE(overmaps.has_extra(border.squares[0]));

    loader.drain_lazy_loads();

    CHECK(overmaps.extra(border.squares[0]) == extra);
    CHECK_FALSE(overmaps.has_extra(border.squares[1]));
    CHECK(border.applied() == std::vector<std::string>{"hook 0", "border job 0"});
    CHECK(border.hook_saw_extra);
}

/// Extras can wait with no square to load. A save and a change of the character load the waiting
/// squares first, and must take these too. One for a dimension that was left must not make its
/// overmaps again.
TEST_CASE("queued extras do not outlive the queued squares", "[map][lazy_border][extras]") {
    const auto border = two_border_squares();
    auto& overmaps = get_overmapbuffer(border.dim);
    const auto& square = border.squares[0];
    const auto left = dimension_id("left_with_an_extra");
    const auto extra = string_id<map_extra>("mx_test_path_cost");
    overmaps.delete_extra(square);
    const auto cleanup = on_out_of_scope([&] { overmaps.delete_extra(square); });
    REQUIRE_FALSE(has_any_overmapbuffer(left));
    push_deferred_autonote({.dim = border.dim, .omt_pos = square, .extra_id = extra.str()});
    push_deferred_autonote({.dim = left, .omt_pos = square, .extra_id = extra.str()});

    submap_load_manager{}.drain_lazy_loads();

    CHECK(overmaps.extra(square) == extra);
    CHECK_FALSE(has_any_overmapbuffer(left));
    // Nothing is left for a later save.
    overmaps.delete_extra(square);
    run_deferred_autonotes();
    CHECK_FALSE(overmaps.has_extra(square));
}

/// The player came to a square whose job had failed. The error was told, but the job stayed in the
/// list without a result, and every later save ended with "No associated state".
TEST_CASE("a failed map job is over once its square was needed", "[map][lazy_border]") {
    clear_all_state();
    const auto dim = MAPBUFFER.get_dimension_id();
    const auto omt = project_to<coords::omt>(get_avatar().abs_pos());
    auto loader = submap_load_manager{};
    auto& jobs = border_jobs(loader);
    jobs.emplace(std::pair(dim, omt), failed_job(jobs));

    CHECK_THROWS_WITH(loader.load_or_plan(dim, {omt.xy()}), "unreadable square");

    CHECK(loader.is_fully_drained());
    CHECK_NOTHROW(loader.drain_lazy_loads());
}
