# Walking with hardware compute

The runs compare `fec97ed923c` with `f0be7035851` on an AMD Radeon RX 9070, RADV 26.2.8. Use a release build with debug symbols, tiles and hardware compute. Save the test below as `tests/gpu_walk.cpp` in each checkout, build with `just build tiles --tests` and run from the game directory.

```sh
profile=$(mktemp -d)
env -u DISPLAY -u WAYLAND_DISPLAY SDL_VIDEO_DRIVER=offscreen SDL_AUDIODRIVER=dummy \
    CATA_TEST_COMPUTE_ACCELERATION=gpu out/build/linux-full/tests/cata_test-tiles \
    --user-dir="$profile/" -w NoTests --rng-seed 1 --use-colour no '[hardware-walk]'
```

Use the same GPU driver on both builds. Check the selected device and shader probe in the log. Use a new profile for each process. Warm both clients once and alternate the order each round. Take the median of five runs per build and route.

The timer covers walking, map cache updates and visibility, including a final GPU fence. It excludes input handling, UI drawing and turn simulation. The CSV gives elapsed milliseconds for the entire route. Use `gpu-rx9070.csv` for the comparison with local builds and full suites excluded. The earlier ten pairs in `gpu-busy.csv` overlap other work.

```cpp
#include "activity_skip_wait_helpers.h"
#include "avatar.h"
#include "catch/catch.hpp"
#include "compute/compute_backend.h"
#include "game.h"
#include "game_constants.h"
#include "map/map.h"

#include <array>
#include <chrono>
#include <cstdio>
#include <string_view>

/// Measure movement and visibility after each real step, fencing the hardware before and after.
/// Check final coordinates so blocked moves or missed turns cannot look like a speedup.
TEST_CASE("hardware walking paths", "[.][hardware-walk]") {
    REQUIRE(cata_compute::selected_backend() == cata_compute::backend::sdl_gpu_hardware);
    auto* device = cata_gpu::get_device();
    REQUIRE(device != nullptr);
    g->resize_reality_bubble_to(6);
    auto& here = get_map();
    REQUIRE(here.getmapsize() == 15);
    const auto refresh = [&] {
        here.build_map_cache(0);
        here.update_visibility_cache(0);
    };
    using step = tripoint_rel_ms;
    const auto loop = std::array{step::east(), step::south(), step::west(), step::north()};
    for (const auto* name : {"inside", "border", "loop", "straight"}) {
        const auto route = std::string_view(name);
        const auto straight = route == "straight";
        setup_wait_scene(wait_scene::field);
        g->place_player(tripoint_bub_ms(
            g_half_mapsize_x + (route == "border" ? SEEX - 1 : 5), g_half_mapsize_y + 6, 0));
        refresh();
        const auto start = g->u.abs_pos();
        const auto n = straight ? 60 : 300;
        auto shifts = 0;
        REQUIRE(SDL_WaitForGPUIdle(device));
        const auto begin = std::chrono::steady_clock::now();
        for (auto i = 0; i < n; ++i) {
            const auto before = here.get_abs_sub();
            const auto dir =
                route == "loop"
                    ? loop[i % 4]
                    : (straight || i % 2 == 0 ? step::east() : step::west());
            g->u.set_moves(100);
            if (!g->walk_move(g->u.bub_pos() + dir, false)) { FAIL("blocked step"); }
            shifts += before != here.get_abs_sub();
            refresh();
        }
        const auto finished = SDL_WaitForGPUIdle(device);
        const auto ms =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin)
                .count();
        REQUIRE(finished);
        REQUIRE(g->u.abs_pos() == start + step(straight ? n : 0, 0, 0));
        std::printf("HWALK %s %d %d %.6f\n", name, n, shifts, ms);
    }
}
```
