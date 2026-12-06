#include "catch/catch.hpp"

#if defined(TILES)

#    include "avatar.h"
#    include "calendar.h"
#    include "cata_tiles.h"
#    include "map/map.h"
#    include "map_helpers.h"
#    include "sdl/retained_tile_frame.h"
#    include "sdl_geometry.h"
#    include "sdl_wrappers.h"
#    include "sdltiles.h"
#    include "state_helpers.h"
#    include "tile_helpers.h"
#    include "type_id.h"

#    include <SDL3/SDL.h>
#    include <algorithm>
#    include <cstdint>
#    include <functional>
#    include <map>
#    include <memory>
#    include <ranges>
#    include <utility>
#    include <vector>

namespace {

constexpr auto cell = 16;

/// A blit of @p w x @p h pixels at pixel @p p, drawing texture @p id.
auto blit_at(const point p, const int id, const point size = point(cell, cell)) -> tile_blit {
    return tile_blit{
        .texture = reinterpret_cast<SDL_Texture*>(static_cast<uintptr_t>(id)),
        .src = {0, 0, static_cast<float>(size.x), static_cast<float>(size.y)},
        .dst = {p.x, p.y, size.x, size.y}};
}

/// A frame of 4 x 3 cells at map origin @p origin with one blit per given cell.
auto frame_of(const point origin, const std::vector<std::pair<point, tile_blit>>& blits)
    -> tile_frame {
    auto frame = tile_frame{};
    frame.layout =
        {.area = SDL_Rect{.x = 0, .y = 0, .w = 4 * cell, .h = 3 * cell},
         .cells = point(4, 3),
         .cell_size = point(cell, cell),
         .origin = origin};
    for (const auto& [owner, b] : blits) {
        frame.blits.push_back(b);
        frame.owners.push_back(owner.x + owner.y * 4);
    }
    return frame;
}

auto dirty_list(const std::vector<bool>& dirty) -> std::vector<point> {
    auto cells = std::vector<point>{};
    for (auto i = 0; i < static_cast<int>(dirty.size()); ++i) {
        if (dirty[i]) { cells.emplace_back(i % 4, i / 4); }
    }
    return cells;
}

} // namespace

/// Checks which cells the retained map frame repaints. Builds frames of 4 x 3 cells by hand and
/// compares them: a changed blit dirties its cell, a tall blit also the cell it reaches into,
/// a view moved by one tile only the cells moved in from outside and the cells a blit leaving
/// the screen reached into, and a new cell size every cell.
TEST_CASE("retained_tile_frame_marks_changed_cells", "[tiles]") {
    const auto at =
        [](const int x, const int y, const int id, const point size = point(cell, cell)) {
            return std::pair{point(x, y), blit_at(point(x * cell, y * cell), id, size)};
        };
    const auto base = frame_of(point_zero, {at(0, 0, 1), at(1, 1, 2), at(2, 2, 3)});
    CHECK(dirty_list(dirty_cells(base, base)).empty());

    const auto changed = frame_of(point_zero, {at(0, 0, 1), at(1, 1, 5), at(2, 2, 3)});
    CHECK(dirty_list(dirty_cells(base, changed)) == std::vector{point(1, 1)});

    auto tall = at(2, 2, 3, point(cell, 2 * cell));
    tall.second.dst[1] -= cell;
    const auto grown = frame_of(point_zero, {at(0, 0, 1), at(1, 1, 2), tall});
    CHECK(dirty_list(dirty_cells(base, grown)) == std::vector{point(2, 1), point(2, 2)});

    // the map moved one tile west on screen: the old cell (1, 1) is now (0, 1)
    const auto moved = frame_of(point(1, 0), {at(0, 1, 2), at(1, 2, 3)});
    CHECK(
        dirty_list(dirty_cells(base, moved)) == std::vector{point(3, 0), point(3, 1), point(3, 2)});

    const auto wide = frame_of(point_zero, {at(0, 1, 7, point(2 * cell, cell))});
    const auto wide_gone = frame_of(point(1, 0), {});
    CHECK(dirty_list(dirty_cells(wide, wide_gone))
          == std::vector{point(3, 0), point(0, 1), point(3, 1), point(3, 2)});

    auto zoomed = base;
    zoomed.layout.cell_size = point(cell / 2, cell / 2);
    CHECK(std::ranges::all_of(dirty_cells(base, zoomed), std::identity{}));
}

/// Checks how dirty cells become clip rectangles and which blits each rectangle replays.
/// Equal runs of dirty cells in neighboring rows join into one rectangle, and a rectangle
/// replays every blit that touches it, in recorded order, even one drawn by another cell.
TEST_CASE("retained_tile_frame_replays_touching_blits_in_order", "[tiles]") {
    auto dirty = std::vector<bool>(4 * 3, false);
    for (const auto i : {1, 2, 5, 6, 11}) { dirty[i] = true; }
    const auto rects = dirty_rects(dirty, point(4, 3));
    REQUIRE(rects.size() == 2);
    CHECK(rects[0] == SDL_Rect{.x = 1, .y = 0, .w = 2, .h = 2});
    CHECK(rects[1] == SDL_Rect{.x = 3, .y = 2, .w = 1, .h = 1});

    auto tall = blit_at(point(3 * cell, cell), 4, point(cell, 2 * cell));
    const auto frame = frame_of(
        point_zero,
        {{point(2, 1), blit_at(point(2 * cell, cell), 1)},
         {point(0, 0), blit_at(point(0, 0), 2)},
         {point(3, 2), tall},
         {point(1, 0), blit_at(point(cell, 0), 3)}});
    const auto lists = replay_lists(frame, rects);
    CHECK(lists[0] == std::vector{0, 3});
    CHECK(lists[1] == std::vector{2});
}

/// Checks that the retained frame shows the same pixels as drawing every blit. Draws a scene of
/// opaque, translucent, tall and rotated sprites through retained_tile_frame and straight to
/// another target on a software renderer, frame after frame: first frame, one changed sprite,
/// a view moved by one tile, a view moved down with a sprite removed, a new rotated sprite,
/// and no change. The map area has partial cells at its right and bottom edges.
TEST_CASE("retained_tile_frame_matches_direct_draw", "[tiles]") {
    if (!SDL_WasInit(SDL_INIT_VIDEO)) {
        WARN("skipped: SDL video is not initialized");
        return;
    }
    const auto window = SDL_Window_Ptr(
        SDL_CreateWindow("retained_tile_frame_test", 64, 64, SDL_WINDOW_HIDDEN));
    REQUIRE(window);
    const auto renderer_ptr = SDL_Renderer_Ptr(SDL_CreateRenderer(window.get(), "software"));
    REQUIRE(renderer_ptr);
    auto* const renderer = renderer_ptr.get();

    // sprites: opaque red, translucent green, tall translucent blue
    const auto sheet = SDL_Surface_Ptr(
        SDL_CreateSurface(3 * cell, 2 * cell, SDL_PIXELFORMAT_RGBA32));
    const auto fill =
        [&](const SDL_Rect r, const Uint8 red, const Uint8 green, const Uint8 blue,
            const Uint8 alpha) {
            const auto color = SDL_MapSurfaceRGBA(sheet.get(), red, green, blue, alpha);
            SDL_FillSurfaceRect(sheet.get(), &r, color);
        };
    fill(SDL_Rect{.x = 0, .y = 0, .w = cell, .h = cell}, 200, 20, 20, 255);
    fill(SDL_Rect{.x = 4, .y = 4, .w = 8, .h = 8}, 250, 250, 0, 255);
    fill(SDL_Rect{.x = cell, .y = 0, .w = cell, .h = cell}, 20, 200, 20, 128);
    fill(SDL_Rect{.x = 2 * cell, .y = 0, .w = cell, .h = 2 * cell}, 20, 20, 220, 160);
    const auto atlas = SDL_Texture_Ptr(SDL_CreateTextureFromSurface(renderer, sheet.get()));
    REQUIRE(atlas);
    SDL_SetTextureBlendMode(atlas.get(), SDL_BLENDMODE_BLEND);

    struct sprite {
        point pos;
        int kind;
        int angle = 0;
    };
    const auto area = SDL_Rect{.x = 5, .y = 3, .w = 6 * cell + 7, .h = 4 * cell + 5};
    const auto cells = point(7, 5);
    const auto blits_of = [&](const std::vector<sprite>& scene, const point origin) {
        auto blits = std::vector<std::pair<point, tile_blit>>{};
        for (auto y = 0; y < cells.y; ++y) {
            for (auto x = 0; x < cells.x; ++x) {
                const auto tile = point(area.x + x * cell, area.y + y * cell);
                for (const auto& s : scene) {
                    if (s.pos != origin + point(x, y)) { continue; }
                    const auto tall = s.kind == 2;
                    blits.emplace_back(
                        tile,
                        tile_blit{
                            .texture = atlas.get(),
                            .src = {static_cast<float>(s.kind * cell), 0, cell,
                                    tall ? 2.0f * cell : cell},
                            .dst =
                                {tile.x, tile.y - (tall ? cell : 0), cell, tall ? 2 * cell : cell},
                            .angle = s.angle});
                }
            }
        }
        return blits;
    };
    const auto make_screen = [&] {
        auto screen = SDL_Texture_Ptr(SDL_CreateTexture(
            renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, area.w + 10, area.h + 8));
        SDL_SetRenderTarget(renderer, screen.get());
        SDL_SetRenderDrawColor(renderer, 90, 90, 90, 255);
        SDL_RenderClear(renderer);
        SDL_SetRenderClipRect(renderer, &area);
        return screen;
    };
    auto retained = retained_tile_frame();
    const auto same_as_direct = [&](const std::vector<sprite>& scene, const point origin) {
        const auto blits = blits_of(scene, origin);
        const auto kept_screen = make_screen();
        retained.begin(
            {.area = area, .cells = cells, .cell_size = point(cell, cell), .origin = origin});
        for (const auto& [tile, b] : blits) { retained.record(b, tile); }
        retained.finish(renderer);
        const auto direct_screen = make_screen();
        SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
        SDL_RenderFillRect(renderer, nullptr);
        for (const auto& [tile, b] : blits) {
            const auto src = SDL_FRect{.x = b.src[0], .y = b.src[1], .w = b.src[2], .h = b.src[3]};
            const auto dst = SDL_FRect{
                .x = static_cast<float>(b.dst[0]),
                .y = static_cast<float>(b.dst[1]),
                .w = static_cast<float>(b.dst[2]),
                .h = static_cast<float>(b.dst[3])};
            SDL_RenderTextureRotated(renderer, atlas.get(), &src, &dst, b.angle, nullptr, b.flip);
        }
        return same_pixels(
            texture_pixels(renderer, kept_screen.get()).get(),
            texture_pixels(renderer, direct_screen.get()).get());
    };

    auto scene = std::vector<sprite>{
        {.pos = point(1, 1), .kind = 0}, {.pos = point(1, 1), .kind = 1},
        {.pos = point(2, 2), .kind = 2}, {.pos = point(6, 4), .kind = 2},
        {.pos = point(5, 0), .kind = 0}, {.pos = point(3, 3), .kind = 1}};
    CHECK(same_as_direct(scene, point_zero));
    scene[1].kind = 0;
    CHECK(same_as_direct(scene, point_zero));
    CHECK(same_as_direct(scene, point(1, 0)));
    scene.erase(scene.begin() + 2);
    CHECK(same_as_direct(scene, point(1, 1)));
    scene.push_back({.pos = point(4, 3), .kind = 0, .angle = 45});
    CHECK(same_as_direct(scene, point(1, 1)));
    CHECK(same_as_direct(scene, point(1, 1)));
}

/// Checks that cata_tiles::draw shows the same map through the retained frame as with a full
/// redraw. Draws the map around the player at noon with the test tileset through the global
/// tile context (retained frame) and through a second context with retain_frames off, after
/// each change: first frame, new furniture and wall, a monster, and two player steps that move
/// the view. Both screens must hold the same pixels each time.
TEST_CASE("retained_map_frame_matches_full_redraw", "[tiles]") {
    clear_all_state();
    const auto fixture = tile_context_fixture(/*alias_overmap_context=*/true);
    if (!fixture.valid()) {
        WARN("skipped: this environment cannot set up a headless tile context");
        return;
    }
    auto& you = get_avatar();
    auto& here = get_map();
    const auto noon = [] {
        // twice: vision threshold of the first pass = lighting before that pass
        set_time(calendar::turn_zero + 12_hours);
        set_time(calendar::turn_zero + 12_hours);
    };
    noon();
    const auto& renderer = get_sdl_renderer();
    const auto geometry = GeometryRenderer_Ptr(std::make_unique<DefaultGeometryRenderer>());
    auto direct = cata_tiles(renderer, geometry);
    direct.load_tileset(
        "ASCIITiles", std::vector<mod_id>{}, /*precheck=*/false, /*force=*/true,
        /*pump_events=*/false);
    direct.retain_frames = false;
    const auto area = SDL_Rect{.x = 3, .y = 5, .w = 250, .h = 170};
    const auto screen = [&](cata_tiles& tiles) {
        const auto tex = SDL_Texture_Ptr(SDL_CreateTexture(
            renderer.get(), SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, 260, 180));
        SDL_SetRenderTarget(renderer.get(), tex.get());
        SDL_SetRenderDrawColor(renderer.get(), 90, 90, 90, 255);
        SDL_RenderClear(renderer.get());
        auto overlay_strings = std::multimap<point, formatted_text>{};
        auto color_blocks = color_block_overlay_container{};
        tiles.draw(point(area.x, area.y), you.bub_pos(), area.w, area.h, overlay_strings,
                   color_blocks);
        return texture_pixels(renderer.get(), tex.get());
    };
    const auto same = [&] {
        const auto kept = screen(*tilecontext);
        return same_pixels(kept.get(), screen(direct).get());
    };

    CHECK(same());
    here.furn_set(you.bub_pos() + tripoint_rel_ms{2, 1, 0}, furn_id("f_chair"));
    here.ter_set(you.bub_pos() + tripoint_rel_ms{-2, 0, 0}, ter_id("t_wall"));
    noon();
    CHECK(same());
    spawn_test_monster("mon_zombie", you.bub_pos() + tripoint_rel_ms{3, 0, 0});
    noon();
    CHECK(same());
    you.setpos(you.bub_pos() + tripoint_rel_ms{1, 0, 0});
    noon();
    CHECK(same());
    you.setpos(you.bub_pos() + tripoint_rel_ms{0, 1, 0});
    noon();
    CHECK(same());
}

#endif // TILES
