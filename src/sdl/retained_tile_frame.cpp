#if defined(TILES)
#    include "sdl/retained_tile_frame.h"

#    include "sdl_utils.h"

#    include <algorithm>
#    include <cmath>
#    include <numbers>
#    include <numeric>
#    include <span>
#    include <utility>

namespace {

/// Blit indices of a frame grouped by cell: cell c holds order[start[c]] to order[start[c + 1]].
struct cell_groups {
    std::vector<int> start;
    std::vector<int> order;
    auto at(const int cell) const -> std::span<const int> {
        return std::span(order).subspan(start[cell], start[cell + 1] - start[cell]);
    }
};

auto group_by_cell(const tile_frame& frame) -> cell_groups {
    const auto& cells = frame.layout.cells;
    auto groups = cell_groups{
        .start = std::vector<int>(cells.x * cells.y + 1, 0),
        .order = std::vector<int>(frame.blits.size())};
    for (const auto owner : frame.owners) { ++groups.start[owner + 1]; }
    std::partial_sum(groups.start.begin(), groups.start.end(), groups.start.begin());
    auto next = std::vector<int>(groups.start.begin(), groups.start.end() - 1);
    for (auto i = 0; i < static_cast<int>(frame.owners.size()); ++i) {
        groups.order[next[frame.owners[i]]++] = i;
    }
    return groups;
}

auto in_grid(const point p, const point cells) -> bool {
    return p.x >= 0 && p.y >= 0 && p.x < cells.x && p.y < cells.y;
}

/// Calls @p f with the index of each cell that pixel rectangle @p r touches.
template <typename F>
auto for_each_touched_cell(const SDL_Rect& r, const tile_frame_layout& layout, F&& f) -> void {
    if (r.w <= 0 || r.h <= 0) { return; }
    const auto& cells = layout.cells;
    const auto& size = layout.cell_size;
    const auto lo =
        point(std::max(0, divide_round_to_minus_infinity(r.x, size.x)),
              std::max(0, divide_round_to_minus_infinity(r.y, size.y)));
    const auto hi =
        point(std::min(cells.x, divide_round_to_minus_infinity(r.x + r.w - 1, size.x) + 1),
              std::min(cells.y, divide_round_to_minus_infinity(r.y + r.h - 1, size.y) + 1));
    for (auto y = lo.y; y < hi.y; ++y) {
        for (auto x = lo.x; x < hi.x; ++x) { f(x + y * cells.x); }
    }
}

/// Draws @p b with its mods, then puts back the mods its texture had.
auto draw_blit(SDL_Renderer* renderer, const tile_blit& b) -> void {
    auto mod = std::array<Uint8, 4>{};
    auto blend = SDL_BlendMode{};
    SDL_GetTextureColorMod(b.texture, &mod[0], &mod[1], &mod[2]);
    SDL_GetTextureAlphaMod(b.texture, &mod[3]);
    SDL_GetTextureBlendMode(b.texture, &blend);
    const auto set = [&](const std::array<Uint8, 4>& m, const SDL_BlendMode bm) {
        SDL_SetTextureColorMod(b.texture, m[0], m[1], m[2]);
        SDL_SetTextureAlphaMod(b.texture, m[3]);
        SDL_SetTextureBlendMode(b.texture, bm);
    };
    const auto other = mod != b.mod || blend != b.blend;
    if (other) { set(b.mod, b.blend); }
    const auto src = SDL_FRect{.x = b.src[0], .y = b.src[1], .w = b.src[2], .h = b.src[3]};
    const auto dst = SDL_FRect{
        .x = static_cast<float>(b.dst[0]),
        .y = static_cast<float>(b.dst[1]),
        .w = static_cast<float>(b.dst[2]),
        .h = static_cast<float>(b.dst[3])};
    SDL_RenderTextureRotated(renderer, b.texture, &src, &dst, b.angle, nullptr, b.flip);
    if (other) { set(mod, blend); }
}

auto make_target(SDL_Renderer* renderer, const SDL_Rect& area) -> SDL_Texture_Ptr {
    auto tex = SDL_Texture_Ptr(SDL_CreateTexture(
        renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, area.w, area.h));
    if (tex) {
        SDL_SetTextureBlendMode(tex.get(), SDL_BLENDMODE_NONE);
        SDL_SetTextureScaleMode(tex.get(), SDL_SCALEMODE_NEAREST);
    }
    return tex;
}

auto to_frect(const SDL_Rect& r) -> SDL_FRect {
    return SDL_FRect{
        .x = static_cast<float>(r.x),
        .y = static_cast<float>(r.y),
        .w = static_cast<float>(r.w),
        .h = static_cast<float>(r.h)};
}

auto same_grid(const tile_frame_layout& a, const tile_frame_layout& b) -> bool {
    return a.cells == b.cells && a.cell_size == b.cell_size && a.area.w == b.area.w
        && a.area.h == b.area.h;
}

/// Pixels a blit can touch after rotation.
auto blit_bounds(const tile_blit& b) -> SDL_Rect {
    const auto [x, y, w, h] = b.dst;
    if (b.angle % 180 == 0) { return SDL_Rect{.x = x, .y = y, .w = w, .h = h}; }
    const auto rad = b.angle * std::numbers::pi / 180.0;
    const auto half_w = (std::abs(w * std::cos(rad)) + std::abs(h * std::sin(rad))) / 2.0;
    const auto half_h = (std::abs(w * std::sin(rad)) + std::abs(h * std::cos(rad))) / 2.0;
    const auto cx = x + w / 2.0;
    const auto cy = y + h / 2.0;
    const auto x0 = static_cast<int>(std::floor(cx - half_w));
    const auto y0 = static_cast<int>(std::floor(cy - half_h));
    return SDL_Rect{
        .x = x0,
        .y = y0,
        .w = static_cast<int>(std::ceil(cx + half_w)) - x0,
        .h = static_cast<int>(std::ceil(cy + half_h)) - y0};
}

/// Dirty cells merged into rectangles of cells: runs along each row, joined with equal runs below.
auto dirty_rects(const std::vector<bool>& dirty, const point cells) -> std::vector<SDL_Rect> {
    auto rects = std::vector<SDL_Rect>{};
    auto above = std::vector<int>{};
    for (auto y = 0; y < cells.y; ++y) {
        auto row = std::vector<int>{};
        for (auto x = 0; x < cells.x;) {
            if (!dirty[x + y * cells.x]) {
                ++x;
                continue;
            }
            const auto x0 = x;
            while (x < cells.x && dirty[x + y * cells.x]) { ++x; }
            const auto same = std::ranges::find_if(above, [&](const int i) {
                return rects[i].x == x0 && rects[i].w == x - x0;
            });
            if (same != above.end()) {
                ++rects[*same].h;
                row.push_back(*same);
            } else {
                rects.push_back(SDL_Rect{.x = x0, .y = y, .w = x - x0, .h = 1});
                row.push_back(static_cast<int>(rects.size()) - 1);
            }
        }
        above = std::move(row);
    }
    return rects;
}

/// For each rectangle of cells, the blits of @p frame that touch it, in draw order.
auto replay_lists(const tile_frame& frame, const std::vector<SDL_Rect>& rects)
    -> std::vector<std::vector<int>> {
    const auto& cells = frame.layout.cells;
    auto rect_of = std::vector<int>(cells.x * cells.y, -1);
    for (auto i = 0; i < static_cast<int>(rects.size()); ++i) {
        const auto& r = rects[i];
        for (auto y = r.y; y < r.y + r.h; ++y) {
            for (auto x = r.x; x < r.x + r.w; ++x) { rect_of[x + y * cells.x] = i; }
        }
    }
    auto lists = std::vector<std::vector<int>>(rects.size());
    for (auto i = 0; i < static_cast<int>(frame.blits.size()); ++i) {
        for_each_touched_cell(blit_bounds(frame.blits[i]), frame.layout, [&](const int cell) {
            const auto r = rect_of[cell];
            if (r >= 0 && (lists[r].empty() || lists[r].back() != i)) { lists[r].push_back(i); }
        });
    }
    return lists;
}

} // namespace

auto dirty_cells(const tile_frame& prev, const tile_frame& cur) -> std::vector<bool> {
    const auto& layout = cur.layout;
    const auto& cells = layout.cells;
    if (!same_grid(prev.layout, layout)) { return std::vector<bool>(cells.x * cells.y, true); }
    auto dirty = std::vector<bool>(cells.x * cells.y, false);
    const auto mark = [&](const SDL_Rect& r) {
        for_each_touched_cell(r, layout, [&](const int cell) { dirty[cell] = true; });
    };
    const auto shift = layout.origin - prev.layout.origin;
    const auto moved = [&](const int i) {
        auto b = prev.blits[i];
        b.dst[0] -= shift.x * layout.cell_size.x;
        b.dst[1] -= shift.y * layout.cell_size.y;
        return b;
    };
    // only cells that lie wholly inside the kept image can be copied from it
    const auto whole =
        point(layout.area.w / layout.cell_size.x, layout.area.h / layout.cell_size.y);
    const auto old_groups = group_by_cell(prev);
    const auto new_groups = group_by_cell(cur);
    for (auto y = 0; y < cells.y; ++y) {
        for (auto x = 0; x < cells.x; ++x) {
            const auto cell = x + y * cells.x;
            const auto old_pos = point(x, y) + shift;
            const auto now = new_groups.at(cell);
            const auto before =
                in_grid(old_pos, cells)
                    ? old_groups.at(old_pos.x + old_pos.y * cells.x)
                    : std::span<const int>{};
            const auto copied = in_grid(old_pos, whole);
            const auto same = std::ranges::
                equal(now, before, {}, [&](const int i) { return cur.blits[i]; }, moved);
            if (copied && same) { continue; }
            dirty[cell] = dirty[cell] || !copied;
            for (const auto i : now) { mark(blit_bounds(cur.blits[i])); }
            for (const auto i : before) { mark(blit_bounds(moved(i))); }
        }
    }
    // blits of cells that left the grid can still reach into it
    for (auto y = 0; y < cells.y; ++y) {
        for (auto x = 0; x < cells.x; ++x) {
            if (in_grid(point(x, y) - shift, cells)) { continue; }
            for (const auto i : old_groups.at(x + y * cells.x)) { mark(blit_bounds(moved(i))); }
        }
    }
    return dirty;
}

auto retained_tile_frame::begin(const tile_frame_layout& layout) -> void {
    cur.layout = layout;
    cur.blits.clear();
    cur.owners.clear();
    cur.keys.clear();
    reuse.clear();
    animated.clear();
    stage = 0;
    stray = false;
    recording_ = true;
}

auto retained_tile_frame::recording() const -> bool { return recording_; }

auto retained_tile_frame::record(tile_blit b, const point tile) -> void {
    b.dst[0] -= cur.layout.area.x;
    b.dst[1] -= cur.layout.area.y;
    b.stage = stage;
    const auto cell = cell_at(tile);
    stray = stray || !cell;
    cur.blits.push_back(b);
    cur.owners.push_back(cell.value_or(0));
}

auto retained_tile_frame::cell_at(const point tile) const -> std::optional<int> {
    const auto& [area, cells, cell_size, origin] = cur.layout;
    const auto cell =
        point(divide_round_to_minus_infinity(tile.x - area.x, cell_size.x),
              divide_round_to_minus_infinity(tile.y - area.y, cell_size.y));
    if (!in_grid(cell, cells)) { return std::nullopt; }
    return cell.x + cell.y * cells.x;
}

auto retained_tile_frame::set_keys(std::vector<std::uint64_t> keys) -> void {
    cur.keys = std::move(keys);
    const auto& cells = cur.layout.cells;
    reuse.assign(cells.x * cells.y, false);
    if (!kept || !same_grid(prev.layout, cur.layout) || prev.keys.size() != reuse.size()) {
        return;
    }
    auto groups = group_by_cell(prev);
    kept_start = std::move(groups.start);
    kept_order = std::move(groups.order);
    const auto shift = cur.layout.origin - prev.layout.origin;
    for (auto y = 0; y < cells.y; ++y) {
        for (auto x = 0; x < cells.x; ++x) {
            const auto old = point(x, y) + shift;
            const auto key = cur.keys[x + y * cells.x];
            reuse[x + y * cells.x] =
                key != 0 && in_grid(old, cells) && prev.keys[old.x + old.y * cells.x] == key;
        }
    }
}

auto retained_tile_frame::copy_kept(const point tile) -> bool {
    const auto cell = recording_ && !reuse.empty() ? cell_at(tile) : std::nullopt;
    if (!cell || !reuse[*cell]) { return false; }
    const auto& [area, cells, cell_size, origin] = cur.layout;
    const auto shift = origin - prev.layout.origin;
    const auto old = point(*cell % cells.x, *cell / cells.x) + shift;
    const auto old_cell = old.x + old.y * cells.x;
    for (auto i = kept_start[old_cell]; i < kept_start[old_cell + 1]; ++i) {
        auto b = prev.blits[kept_order[i]];
        if (b.stage != stage) { continue; }
        b.dst[0] -= shift.x * cell_size.x;
        b.dst[1] -= shift.y * cell_size.y;
        cur.blits.push_back(b);
        cur.owners.push_back(*cell);
    }
    return true;
}

auto retained_tile_frame::mark_animated(const point tile) -> void {
    if (const auto cell = recording_ ? cell_at(tile) : std::nullopt) { animated.push_back(*cell); }
}

auto retained_tile_frame::finish(SDL_Renderer* const renderer) -> void {
    recording_ = false;
    if (stray) {
        cur.keys.clear();
    } else if (!cur.keys.empty()) {
        for (const auto cell : animated) { cur.keys[cell] = 0; }
    }
    const auto& [area, cells, cell_size, origin] = cur.layout;
    if (renderer != owner || !front || front->w != area.w || front->h != area.h) {
        owner = renderer;
        front = make_target(renderer, area);
        back = make_target(renderer, area);
        kept = false;
    }
    if (!front || !back) {
        // nowhere to keep the image: draw straight to the target
        for (auto b : cur.blits) {
            b.dst[0] += area.x;
            b.dst[1] += area.y;
            draw_blit(renderer, b);
        }
        kept = false;
        return;
    }
    const auto all = !kept || stray;
    const auto dirty = all ? std::vector<bool>(cells.x * cells.y, true) : dirty_cells(prev, cur);
    constexpr auto flags =
        sdl_render_state_flags::render_target | sdl_render_state_flags::draw_color
        | sdl_render_state_flags::blend_mode;
    const auto state = sdl_save_render_state<flags>(renderer);
    const auto shift = origin - prev.layout.origin;
    if (!all && shift != point_zero) {
        SDL_SetRenderTarget(renderer, back.get());
        SDL_SetRenderClipRect(renderer, nullptr);
        const auto dst = to_frect(SDL_Rect{
            .x = -shift.x * cell_size.x, .y = -shift.y * cell_size.y, .w = area.w, .h = area.h});
        SDL_RenderTexture(renderer, front.get(), nullptr, &dst);
        std::swap(front, back);
    }
    SDL_SetRenderTarget(renderer, front.get());
    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_NONE);
    SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
    const auto rects = dirty_rects(dirty, cells);
    const auto lists = replay_lists(cur, rects);
    for (auto i = 0; i < static_cast<int>(rects.size()); ++i) {
        const auto clip = SDL_Rect{
            .x = rects[i].x * cell_size.x,
            .y = rects[i].y * cell_size.y,
            .w = rects[i].w * cell_size.x,
            .h = rects[i].h * cell_size.y};
        SDL_SetRenderClipRect(renderer, &clip);
        SDL_RenderFillRect(renderer, nullptr);
        for (const auto b : lists[i]) { draw_blit(renderer, cur.blits[b]); }
    }
    SDL_SetRenderClipRect(renderer, nullptr);
    sdl_restore_render_state(renderer, state);
    const auto dst = to_frect(area);
    SDL_RenderTexture(renderer, front.get(), nullptr, &dst);
    std::swap(prev, cur);
    kept = true;
}

auto retained_tile_frame::clear() -> void {
    kept = false;
    recording_ = false;
}

#endif // TILES
