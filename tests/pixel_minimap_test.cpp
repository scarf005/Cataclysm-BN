#include "avatar.h"
#include "catch/catch.hpp"
#include "state_helpers.h"

#if defined(TILES)

#    include "calendar.h"
#    include "cata_utility.h"
#    include "coordinates.h"
#    include "map/map.h"
#    include "map/mapdata.h"
#    include "map_helpers.h"
#    include "monster.h"
#    include "pixel_minimap.h"
#    include "sdl_geometry.h"
#    include "sdl_wrappers.h"
#    include "sdltiles.h"
#    include "tile_helpers.h"
#    include "type_id.h"
#    include "weather/weather.h"

#    include <SDL3/SDL.h>
#    include <algorithm>
#    include <iterator>
#    include <vector>

/// Check the auto-travel route (Character::omt_path) on the pixel minimap.
/// Set a route from the player's overmap tile to 2 tiles east, draw a 240x240 minimap on a
/// headless renderer, and count the pixels in pixel_minimap::route_color.
/// Expect some pixels with the route, and none after you clear the route.
TEST_CASE("draws auto-travel route on pixel minimap", "[minimap][tiles]") {
    clear_all_state();
    const auto fixture = tile_context_fixture(/*alias_overmap_context=*/true);
    if (!fixture.valid()) {
        WARN("skipped: this environment cannot set up a headless tile context");
        return;
    }
    auto& you = get_avatar();
    const auto geometry = GeometryRenderer_Ptr(std::make_unique<DefaultGeometryRenderer>());
    auto minimap = pixel_minimap(get_sdl_renderer(), geometry);
    const auto rect = SDL_Rect{.x = 0, .y = 0, .w = 240, .h = 240};
    const auto route_pixels = [&] {
        // clear the last frame, which shows through transparent parts of the minimap
        SDL_SetRenderDrawColor(get_sdl_renderer().get(), 0, 0, 0, 0xFF);
        SDL_RenderClear(get_sdl_renderer().get());
        minimap.draw(rect, you.bub_pos());
        const auto surface = SDL_Surface_Ptr(SDL_RenderReadPixels(get_sdl_renderer().get(), &rect));
        REQUIRE(surface);
        auto count = 0;
        for (int y = 0; y < surface->h; y++) {
            for (int x = 0; x < surface->w; x++) {
                auto c = SDL_Color{};
                SDL_ReadSurfacePixel(surface.get(), x, y, &c.r, &c.g, &c.b, &c.a);
                const auto& r = pixel_minimap::route_color;
                count += c.r == r.r && c.g == r.g && c.b == r.b;
            }
        }
        return count;
    };

    const auto here = you.abs_omt_pos();
    you.omt_path = {here + point(2, 0), here + point(1, 0), here};
    const auto with_route = route_pixels();
    you.omt_path.clear();
    CHECK(with_route > 0);
    CHECK(route_pixels() == 0);
}

/// Check the creature beacons on the pixel minimap.
/// At noon, draw a 240x240 minimap on a headless renderer and compare frames. Expect a changed
/// frame with a monster 3 tiles east of the player, and the same frame with the monster one
/// z-level above that tile (beacons only for the z-level of the view). Give each palette entry
/// its own color first: without a loaded palette all colors are black and all frames equal.
TEST_CASE("draws a beacon for a seen monster on pixel minimap", "[minimap][tiles]") {
    clear_all_state();
    const auto fixture = tile_context_fixture(/*alias_overmap_context=*/true);
    if (!fixture.valid()) {
        WARN("skipped: this environment cannot set up a headless tile context");
        return;
    }
    auto& you = get_avatar();
    get_weather().weather_id = weather_type_id("clear");
    you.recalc_sight_limits();
    // No color palette in tests: without this, black for every creature and terrain color.
    const auto restore_palette = restore_on_out_of_scope(windowsPalette);
    for (auto i = 0; i < std::ssize(windowsPalette); i++) {
        windowsPalette[i] = SDL_Color{.r = 0xFF, .g = static_cast<Uint8>(8 * i), .b = 0, .a = 0xFF};
    }
    const auto geometry = GeometryRenderer_Ptr(std::make_unique<DefaultGeometryRenderer>());
    auto minimap = pixel_minimap(get_sdl_renderer(), geometry);
    const auto rect = SDL_Rect{.x = 0, .y = 0, .w = 240, .h = 240};
    const auto frame = [&] {
        // twice: vision threshold of the first pass = lighting before that pass
        set_time(calendar::turn_zero + 12_hours);
        set_time(calendar::turn_zero + 12_hours);
        SDL_SetRenderDrawColor(get_sdl_renderer().get(), 0, 0, 0, 0xFF);
        SDL_RenderClear(get_sdl_renderer().get());
        minimap.draw(rect, you.bub_pos());
        const auto surface = SDL_Surface_Ptr(SDL_RenderReadPixels(get_sdl_renderer().get(), &rect));
        REQUIRE(surface);
        auto pixels = std::vector<Uint32>{};
        for (int y = 0; y < surface->h; y++) {
            for (int x = 0; x < surface->w; x++) {
                auto c = SDL_Color{};
                SDL_ReadSurfacePixel(surface.get(), x, y, &c.r, &c.g, &c.b, &c.a);
                pixels.push_back(c.r << 16 | c.g << 8 | c.b);
            }
        }
        return pixels;
    };

    const auto east = you.bub_pos() + tripoint_rel_ms{3, 0, 0};
    const auto empty = frame();
    // lit terrain visible
    REQUIRE(std::ranges::max(empty) > 0);
    spawn_test_monster("mon_zombie", east + tripoint_rel_ms{0, 0, 1});
    CHECK(frame() == empty);
    clear_creatures();
    REQUIRE(you.sees(spawn_test_monster("mon_zombie", east)));
    CHECK(frame() != empty);
    clear_creatures();
    CHECK(frame() == empty);
}

/// Check that the pixel minimap skips submaps whose inputs did not change.
/// At noon, draw a 240x240 minimap twice with nothing changed: expect no submap recompute on the
/// second draw. Then change a terrain tile, a furniture tile and the lighting (night vision
/// goggles flag): each change must recompute and give a different frame.
TEST_CASE("skips unchanged submaps on pixel minimap", "[minimap][tiles]") {
    clear_all_state();
    const auto fixture = tile_context_fixture(/*alias_overmap_context=*/true);
    if (!fixture.valid()) {
        WARN("skipped: this environment cannot set up a headless tile context");
        return;
    }
    auto& you = get_avatar();
    get_weather().weather_id = weather_type_id("clear");
    you.recalc_sight_limits();
    const auto restore_palette = restore_on_out_of_scope(windowsPalette);
    for (auto i = 0; i < std::ssize(windowsPalette); i++) {
        windowsPalette[i] = SDL_Color{.r = 0xFF, .g = static_cast<Uint8>(8 * i), .b = 0, .a = 0xFF};
    }
    set_time(calendar::turn_zero + 12_hours);
    set_time(calendar::turn_zero + 12_hours);
    const auto geometry = GeometryRenderer_Ptr(std::make_unique<DefaultGeometryRenderer>());
    auto minimap = pixel_minimap(get_sdl_renderer(), geometry);
    const auto rect = SDL_Rect{.x = 0, .y = 0, .w = 240, .h = 240};
    const auto frame = [&] {
        SDL_SetRenderDrawColor(get_sdl_renderer().get(), 0, 0, 0, 0xFF);
        SDL_RenderClear(get_sdl_renderer().get());
        minimap.draw(rect, you.bub_pos());
        const auto surface = SDL_Surface_Ptr(SDL_RenderReadPixels(get_sdl_renderer().get(), &rect));
        REQUIRE(surface);
        auto pixels = std::vector<Uint32>{};
        for (int y = 0; y < surface->h; y++) {
            for (int x = 0; x < surface->w; x++) {
                auto c = SDL_Color{};
                SDL_ReadSurfacePixel(surface.get(), x, y, &c.r, &c.g, &c.b, &c.a);
                pixels.push_back(c.r << 16 | c.g << 8 | c.b);
            }
        }
        return pixels;
    };

    const auto base = frame();
    REQUIRE(std::ranges::max(base) > 0);
    auto recomputed = minimap.recomputed_submaps();
    CHECK(frame() == base);
    CHECK(minimap.recomputed_submaps() == recomputed);

    auto& here = get_map();
    const auto spot = you.bub_pos() + tripoint_rel_ms{3, 0, 0};
    const auto old_ter = here.ter(spot);
    here.ter_set(spot, old_ter == t_floor ? t_grass : t_floor);
    const auto with_ter = frame();
    CHECK(minimap.recomputed_submaps() > recomputed);
    CHECK(with_ter != base);
    recomputed = minimap.recomputed_submaps();

    here.furn_set(spot, f_table);
    const auto with_furn = frame();
    CHECK(minimap.recomputed_submaps() > recomputed);
    CHECK(with_furn != with_ter);
    recomputed = minimap.recomputed_submaps();

    here.furn_set(spot, f_null);
    CHECK(frame() == with_ter);
    recomputed = minimap.recomputed_submaps();
    CHECK(frame() == with_ter);
    CHECK(minimap.recomputed_submaps() == recomputed);

    // midnight: the visibility of every submap changes
    set_time(calendar::turn_zero + 0_hours);
    set_time(calendar::turn_zero + 0_hours);
    CHECK(frame() != with_ter);
    CHECK(minimap.recomputed_submaps() > recomputed);
}

#endif
