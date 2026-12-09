#include "catch/catch.hpp"
#include "thread_pool.h"

#include <algorithm>
#include <atomic>
#include <future>
#include <stdexcept>

TEST_CASE("nested_parallel_loops_complete_with_saturated_workers", "[thread_pool]") {
    const auto outer_count = std::max(2, static_cast<int>(get_thread_pool().num_workers()));
    const auto chunked = GENERATE(false, true);
    auto visits = std::atomic<int>{0};
    parallel_for(0, outer_count, [&](int /*outer*/) {
        const auto visit = [&](int /*inner*/) { visits.fetch_add(1); };
        if (chunked) {
            parallel_for_chunked(0, 7, 2, visit);
        } else {
            parallel_for(0, 7, visit);
        }
    });
    CHECK(visits.load() == outer_count * 7);
}

namespace {

[[noreturn]] auto fail(int /*index*/) -> void { throw std::runtime_error("nested failure"); }

[[noreturn]] auto fail_work() -> int { throw std::runtime_error("work failed"); }

} // namespace

TEST_CASE("nested_parallel_loop_exceptions_reach_caller", "[thread_pool]") {
    const auto chunked = GENERATE(false, true);
    CHECK_THROWS_WITH(
        parallel_for(0, 2,
                     [&](int /*outer*/) {
                         if (chunked) {
                             parallel_for_chunked(0, 3, 2, fail);
                         } else {
                             parallel_for(0, 3, fail);
                         }
                     }),
        "nested failure");
    auto visits = std::atomic<int>{0};
    parallel_for(0, 3, [&](int /*index*/) { visits.fetch_add(1); });
    CHECK(visits.load() == 3);
}

/// Checks that take() runs a claimable task that waits in the pool queue on the calling thread.
/// Blocks every worker, then queues a task that counts its runs and a task that throws. take()
/// returns 1 and passes the exception on. A later run() leaves the count at 1.
TEST_CASE("claimable_task_runs_queued_work_on_the_thread_that_takes_it", "[thread_pool]") {
    auto& pool = get_thread_pool();
    auto release = std::promise<void>();
    const auto released = release.get_future().share();
    for (auto i = 0U; i < pool.num_workers(); ++i) {
        pool.submit([released] { released.wait(); });
    }
    auto runs = 0;
    const auto counting = submit_claimable([&runs] { return ++runs; });
    const auto failing = submit_claimable(&fail_work);
    CHECK(counting->take() == 1);
    CHECK_THROWS_WITH(failing->take(), "work failed");
    release.set_value();
    counting->run();
    CHECK(runs == 1);
}
