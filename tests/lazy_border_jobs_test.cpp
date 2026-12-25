#include "avatar.h"
#include "catch/catch.hpp"
#include "coordinates.h"
#include "map/mapbuffer.h"
#include "map/submap_load_manager.h"
#include "state_helpers.h"

#include <exception>
#include <future>
#include <map>
#include <stdexcept>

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

} // namespace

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
