#include "calendar.h"
#include "cata_utility.h"
#include "catch/catch.hpp"
#include "item.h"
#include "thread_pool.h"

#include <algorithm>
#include <atomic>
#include <latch>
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

/// The game goes on while workers make the squares at the edge of the map. A worker that read the
/// turn then gave a square the time of a later turn, and which one depended on how busy the machine
/// was. The only worker is held until the turn has passed.
TEST_CASE("a_task_sees_the_turn_at_which_it_was_submitted", "[thread_pool][calendar]") {
    const auto restore_turn = restore_on_out_of_scope<time_point>(calendar::turn);
    const auto start = calendar::turn_zero + 12_hours;
    calendar::turn = start;
    auto pool = cata_thread_pool(1);
    auto may_run = std::latch(1);
    auto held = pool.submit_returning([&] {
        may_run.wait();
        return calendar::turn;
    });
    auto queued = pool.submit_returning([] { return calendar::turn; });
    calendar::turn = start + 1_minutes;
    auto later = pool.submit_returning([] { return calendar::turn; });
    may_run.count_down();

    CHECK(held.get() == start);
    CHECK(queued.get() == start);
    CHECK(later.get() == start + 1_minutes);
    CHECK(calendar::turn == start + 1_minutes);
}

TEST_CASE("threads_reset_null_items_of_their_own", "[thread_pool][item]") {
    REQUIRE(get_thread_pool().num_workers() > 0);
    auto& mine = null_item_reference();
    mine.set_var("changed_here", "yes");
    const auto theirs =
        get_thread_pool().submit_returning([]() { return &null_item_reference(); }).get();
    CHECK(theirs != &mine);
    CHECK(mine.has_var("changed_here"));
    CHECK_FALSE(null_item_reference().has_var("changed_here"));
}
