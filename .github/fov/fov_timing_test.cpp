#include "../src/map/map.h"
#include "activity_skip_wait_helpers.h"
#include "avatar.h"
#include "cached_options.h"
#include "cata_utility.h"
#include "catch/catch.hpp"
#include "compute/compute_backend.h"
#include "game.h"
#include "game_constants.h"
#include "map/fov_profile.h"
#include "map_helpers.h"
#include "type_id.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <span>
#include <string_view>

namespace {

/// Write raw tile data to compare two builds byte for byte outside the timed runs.
auto record_view(std::ostream& out) -> void {
    const auto write = [&](const auto& values) {
        const auto bytes = std::as_bytes(std::span(values));
        out.write(reinterpret_cast<const char*>(bytes.data()),
                  static_cast<std::streamsize>(bytes.size()));
    };
    for (auto z = -OVERMAP_DEPTH; z <= OVERMAP_HEIGHT; ++z) {
        const auto& cache = get_map().access_cache(z);
        write(cache.seen_cache);
        write(cache.visibility_cache);
        out.put(cache.seen_cache_lit ? 1 : 0);
    }
    REQUIRE(out.good());
}

/// Provide an open field, a built-up street and an underground corridor with a light shaft.
auto scene(std::string_view name) -> void {
    setup_wait_scene(wait_scene::field);
    auto& here = get_map();
    const auto center = g->u.bub_pos();
    if (name == "street") {
        for (auto dx = -54; dx <= 54; ++dx) {
            for (auto dy = -10; dy <= 10; ++dy) {
                if (std::abs(dy) < 3) { continue; }
                const auto edge = std::abs(dy) == 3 || std::abs(dy) == 10 || dx % 12 == 0;
                for (auto z = 0; z <= 2; ++z) {
                    const auto wall = edge && (dx % 6 != 0 || z != 0);
                    here.ter_set(
                        center + tripoint_rel_ms(dx, dy, z),
                        ter_id(z == 2 ? "t_flat_roof"
                               : wall ? "t_wall"
                                      : "t_floor"));
                }
            }
        }
    } else if (name == "underground") {
        for (auto dx = -30; dx <= 30; ++dx) {
            for (auto dy = -5; dy <= 5; ++dy) {
                here.ter_set(center + tripoint_rel_ms(dx, dy, -1), ter_id("t_floor"));
            }
        }
        here.ter_set(center + tripoint_rel_ms(2, 1, 0), ter_id("t_open_air"));
        g->place_player(center + tripoint_rel_ms::below());
    } else if (name == "border") {
        g->place_player(tripoint_bub_ms(g_half_mapsize_x + SEEX - 1, center.y(), 0));
    }
}
} // namespace

/// Measure the 3D cast and subsequent correction inside the normal CPU walk and visibility path.
/// A separate run records the complete seen and visibility arrays after each sampled step.
TEST_CASE("profile CPU field of view while walking", "[.][fov-profile]") {
    REQUIRE(cata_compute::uses_cpu_compute());
    const auto restore = restore_on_out_of_scope(colored_lighting);
    colored_lighting = false;
    g->resize_reality_bubble_to(6);
    auto& here = get_map();
    REQUIRE(here.getmapsize() == 15);
    const auto* path = std::getenv("CATA_FOV_DUMP");
    auto out = std::ofstream{};
    if (path) {
        out.open(path, std::ios::binary);
        REQUIRE(out.is_open());
    }
    for (const auto* label : {"open", "street", "underground", "straight", "border"}) {
        const auto name = std::string_view(label);
        scene(name);
        const auto z = g->u.bub_pos().z();
        const auto refresh = [&] {
            here.build_map_cache(z);
            here.update_visibility_cache(z);
        };
        refresh();
        const auto straight = name == "straight";
        const auto border = name == "border";
        const auto count = path ? (straight ? 24 : 6) : (straight ? 60 : border ? 30 : 80);
        const auto start = g->u.abs_pos();
        auto shifts = 0;
        auto& t = fov_probe::times;
        t = {};
        const auto begin = fov_probe::clock::now();
        for (auto i = 0; i < count; ++i) {
            auto before = here.get_abs_sub();
            const auto east = straight || i % 2 == 0;
            const auto step = east ? tripoint_rel_ms::east() : tripoint_rel_ms::west();
            g->u.set_moves(100);
            if (!g->walk_move(g->u.bub_pos() + step, false)) { FAIL("Blocked walk"); }
            shifts += before != here.get_abs_sub();
            refresh();
            if (path) { record_view(out); }
        }
        const auto elapsed = fov_probe::clock::now() - begin;
        CAPTURE(name, shifts, t.calls);
        REQUIRE(shifts == (straight ? count / SEEX : border ? count : 0));
        REQUIRE(g->u.abs_pos() == start + tripoint_rel_ms(straight ? count : 0, 0, 0));
        REQUIRE(t.calls >= count);
        if (path) { continue; }
        const auto ms = [count](auto dt) {
            return std::chrono::duration<double, std::milli>(dt).count() / count;
        };
        std::printf("FOV %s %d %d %d %d %.6f %.6f %.6f %.6f %.6f\n", label, count, shifts, t.calls,
                    t.layers, ms(elapsed), ms(t.seen), ms(t.cast), ms(t.fill), ms(t.flat));
    }
}
