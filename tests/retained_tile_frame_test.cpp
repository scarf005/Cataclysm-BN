#include "catch/catch.hpp"

#if defined(TILES)

#    include "avatar.h"
#    include "calendar.h"
#    include "cata_tiles.h"
#    include "item.h"
#    include "map/field_type.h"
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
/// the screen reached into, a rotated blit the cells its turned bounds touch, and a new cell size
/// every cell.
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

    // a quarter turn of a wide blit also covers the cells above and below it
    auto turned = at(1, 1, 2, point(2 * cell, cell));
    turned.second.angle = 90;
    CHECK(dirty_list(dirty_cells(base, frame_of(point_zero, {at(0, 0, 1), turned, at(2, 2, 3)})))
          == std::
              vector{point(1, 0), point(2, 0), point(1, 1), point(2, 1), point(1, 2), point(2, 2)});

    auto zoomed = base;
    zoomed.layout.cell_size = point(cell / 2, cell / 2);
    CHECK(std::ranges::all_of(dirty_cells(base, zoomed), std::identity{}));
}

/// Checks that cata_tiles::draw shows the same map through the retained frame as with a full
/// redraw. Draws the map around the player at noon with the test tileset through the global
/// tile context (retained frame) and through a second context with retain_frames off, after
/// each change: first frame, new furniture and wall, a monster, two player steps that move the
/// view, walls that connect, a door, an item, a field, their removal, and night. Both screens
/// must hold the same pixels each time. The map area ends in partial cells.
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
    const auto area = SDL_Rect{.x = 3, .y = 5, .w = 253, .h = 167};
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
    // a wall next to the first one changes how both connect
    here.ter_set(you.bub_pos() + tripoint_rel_ms{-2, -2, 0}, ter_id("t_wall"));
    noon();
    CHECK(same());
    here.ter_set(you.bub_pos() + tripoint_rel_ms{-2, -1, 0}, ter_id("t_wall"));
    noon();
    CHECK(same());
    here.ter_set(you.bub_pos() + tripoint_rel_ms{-2, -1, 0}, ter_id("t_door_c"));
    noon();
    CHECK(same());
    here.add_item(
        you.bub_pos() + tripoint_rel_ms{1, 2, 0}, item::spawn(itype_id("rock"), calendar::turn));
    noon();
    CHECK(same());
    here.add_field(you.bub_pos() + tripoint_rel_ms{-1, 2, 0}, fd_blood, 1);
    noon();
    CHECK(same());
    here.i_clear(you.bub_pos() + tripoint_rel_ms{1, 2, 0});
    here.remove_field(you.bub_pos() + tripoint_rel_ms{-1, 2, 0}, fd_blood);
    noon();
    CHECK(same());
    // night: the light level of every cell changes
    set_time(calendar::turn_zero + 1_hours);
    set_time(calendar::turn_zero + 1_hours);
    CHECK(same());
    CHECK(same());
}

#endif // TILES
