#pragma once

#if defined(TILES)

#    include "point.h"
#    include "sdl_wrappers.h"

#    include <array>
#    include <compare>
#    include <vector>

/// One texture draw of the map layers, kept so the next frame can compare and replay it.
struct tile_blit {
    SDL_Texture* texture = nullptr;
    std::array<float, 4> src = {};
    /// x, y, w, h in pixels.
    std::array<int, 4> dst = {};
    int angle = 0;
    SDL_FlipMode flip = SDL_FLIP_NONE;
    /// Color mod r, g, b, then the alpha mod.
    std::array<Uint8, 4> mod = {255, 255, 255, 255};
    SDL_BlendMode blend = SDL_BLENDMODE_BLEND;
    /// Drawing pass; with the cell it sets the draw order between cells.
    int stage = 0;
    auto operator<=>(const tile_blit&) const = default;
};

/// Where a map frame lies on the render target and how its cells lie on the map.
struct tile_frame_layout {
    /// Map area on the render target.
    SDL_Rect area = {};
    /// Cells across and down.
    point cells;
    /// Cell size in pixels.
    point cell_size;
    /// Map position of the top left cell, in tiles.
    point origin;
};

/// Blits of one map frame in draw order, with the screen cell that drew each.
struct tile_frame {
    tile_frame_layout layout;
    /// In pixels of the map area.
    std::vector<tile_blit> blits;
    /// Index of the drawing cell (x + y * cells.x) of each blit.
    std::vector<int> owners;
};

/// Pixels a blit can touch after rotation.
auto blit_bounds(const tile_blit& b) -> SDL_Rect;

/// Cells of @p cur whose pixels may differ from the image of @p prev moved to the origin of @p cur.
/// When the blits of a cell differ from those of the same map position in @p prev, every cell
/// that the old or new blits touch is dirty. Cells moved in from outside the old image are dirty.
/// All cells are dirty when the grids differ.
auto dirty_cells(const tile_frame& prev, const tile_frame& cur) -> std::vector<bool>;

/// Dirty cells merged into rectangles of cells: runs along each row, joined with equal runs below.
auto dirty_rects(const std::vector<bool>& dirty, point cells) -> std::vector<SDL_Rect>;

/// For each rectangle of cells, the blits of @p frame that touch it, in draw order.
auto replay_lists(const tile_frame& frame, const std::vector<SDL_Rect>& rects)
    -> std::vector<std::vector<int>>;

/// Keeps the map image between frames and repaints only the cells whose blits changed.
/// While recording, the map layers hand their blits to record() instead of drawing them;
/// finish() repaints the kept image and copies it to the render target.
class retained_tile_frame {
public:
    /// Starts recording a frame.
    auto begin(const tile_frame_layout& layout) -> void;
    /// Whether a frame is being recorded.
    auto recording() const -> bool;
    /// Keeps @p b (in render target pixels), drawn by the tile at render target pixel @p tile.
    auto record(tile_blit b, point tile) -> void;
    /// Repaints changed cells of the kept image and copies it to the current render target.
    auto finish(SDL_Renderer* renderer) -> void;
    /// Forgets the kept image, so the next frame repaints every cell.
    auto clear() -> void;
    /// Drawing pass stored in the next recorded blits.
    int stage = 0;

private:
    tile_frame prev;
    tile_frame cur;
    SDL_Texture_Ptr front;
    SDL_Texture_Ptr back;
    /// Renderer that made the textures.
    SDL_Renderer* owner = nullptr;
    bool recording_ = false;
    /// false when the kept image or prev cannot be trusted
    bool kept = false;
    /// a blit came from outside the cell grid
    bool stray = false;
};

#endif // TILES
