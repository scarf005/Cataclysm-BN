#include "calendar.h"
#include "catch/catch.hpp"
#include "thread_pool.h"

#include <atomic>

TEST_CASE("time_duration_to_string", "[calendar]") {
    CHECK(to_string(10_seconds) == "10 seconds");
    CHECK(to_string(60_seconds) == "1 minute");
    CHECK(to_string(70_seconds) == "1 minute and 10 seconds");
    CHECK(to_string(60_minutes) == "1 hour");
    CHECK(to_string(70_minutes) == "1 hour and 10 minutes");
    CHECK(to_string(24_hours) == "1 day");
    CHECK(to_string(24_hours + 1_seconds) == "1 day and 1 second");
    CHECK(to_string(25_hours) == "1 day and 1 hour");
    CHECK(to_string(25_hours + 1_seconds) == "1 day and 1 hour");
    CHECK(to_string(7_days) == "1 week");
    CHECK(to_string(8_days) == "1 week and 1 day");
}

TEST_CASE("time_duration_to_string_eternal_season", "[calendar]") {
    calendar::set_eternal_season(true);
    CHECK(to_string(7_days) == "1 week");
    CHECK(to_string(8_days) == "1 week and 1 day");
    CHECK(to_string(91_days) == "13 weeks");
    CHECK(to_string(92_days) == "13 weeks and 1 day");
    CHECK(to_string(99_days) == "14 weeks and 1 day");
    CHECK(to_string(364_days) == "52 weeks");
    CHECK(to_string(365_days) == "52 weeks and 1 day");
    CHECK(to_string(465_days) == "66 weeks and 3 days");
    CHECK(to_string(3650_days) == "521 weeks and 3 days");
    calendar::set_eternal_season(false);
}

TEST_CASE("time_point_to_string", "[calendar]") {
    CHECK(to_string(calendar::turn_zero) == "Year 1, Spring, day 1 12:00:00AM");
}

/// Workers that prepare the map ask for the season of other times than the game thread does. Each
/// task here asks for one time again and again, so another answer came from another thread.
TEST_CASE("threads_get_the_season_of_the_time_they_ask_for", "[calendar][thread_pool]") {
    REQUIRE(get_thread_pool().num_workers() > 1);
    calendar::set_eternal_season(false);
    auto wrong = std::atomic<int>{0};
    parallel_for(0, 8, [&](const int task) {
        const auto season = static_cast<season_type>(task % 4);
        const auto time = calendar::turn_zero + calendar::season_length() * (task % 4);
        for (auto call = 0; call < 200'000; ++call) {
            if (season_of_year(time) != season) { ++wrong; }
        }
    });
    CHECK(wrong == 0);
}
