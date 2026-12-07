#pragma once

#if defined(TILES)

#    include "sdl/sdl_wrappers.h"

#    include <functional>
#    include <optional>
#    include <string>
#    include <unordered_map>
#    include <vector>

class texture;

namespace detail {
class texture_packer {
protected:
    SDL_Rect bounds;
    explicit texture_packer(const SDL_Rect& bounds): bounds(bounds) {}

public:
    virtual auto pack(uint32_t w, uint32_t h) -> std::optional<SDL_Rect> = 0;
    /// True once pack() fails for every size.
    virtual auto full() const -> bool = 0;
    virtual ~texture_packer() = 0;
};
} // namespace detail

using atlas_texture = std::pair<SDL_Texture_SharedPtr, SDL_Rect>;

/// Renderer properties for the sheet size and the texture access of a dynamic_atlas.
/// Read them on the main thread with read_renderer_facts, then pass them to other threads.
struct renderer_facts {
    /// One sheet per sprite on the software renderer: textures are stored as RLE surfaces
    /// there, so reading a part out of the middle of a big one is slow.
    bool software = false;
    /// SDL_PROP_RENDERER_MAX_TEXTURE_SIZE_NUMBER, 0 when the renderer does not report it.
    int max_texture_size = 0;
    /// Sheet textures are streaming textures, written by locking them.
    bool streaming = false;
};

/// Reads the facts of @p r, or returns the defaults when there is no renderer. Main thread only.
auto read_renderer_facts(const SDL_Renderer_Ptr& r) -> renderer_facts;

/// A sprite of a dynamic_atlas: the index of its sheet and its rectangle in that sheet.
/// Valid before the sheet has its texture.
struct atlas_sprite {
    int sheet;
    SDL_Rect rect;
};

class dynamic_atlas {
public:
    struct options {
        int max_width;
        int max_height;
        int hint_sprite_width = 0;
        int hint_sprite_height = 0;
        renderer_facts renderer;
    };

    struct sprite_sheet {
        /// Empty until created on the main thread, see place_sprite.
        SDL_Texture_SharedPtr texture;
        /// CPU copy of the whole sheet: atlas_width x atlas_height pixels in
        /// sdl_color_pixel_format, 64 MiB for a 4096 x 4096 sheet. create_sprite writes every
        /// sprite here, inside a batch and outside one. Tinted sprites and UV warps read their
        /// source pixels from it, because a GPU readback waits for every queued draw.
        SDL_Surface_Ptr surface;
        std::unique_ptr<detail::texture_packer> packer;
        int atlas_width;
        int atlas_height;
        /// true when texture is older than surface. Only a sprite made inside a batch sets it:
        /// end_batch uploads the whole surface to texture and sets it back to false.
        bool dirty;
    };
    using sprite_callback = std::function<void(SDL_Surface*, const SDL_Rect*)>;

    explicit dynamic_atlas(const options& opts)
        : max_atlas_width(opts.max_width),
          max_atlas_height(opts.max_height),
          hint_sprite_width(opts.hint_sprite_width),
          hint_sprite_height(opts.hint_sprite_height),
          renderer(opts.renderer),
          is_batching(false) {}

    auto find_sprite(size_t id) -> std::optional<atlas_texture>;
    auto create_sprite(int w, int h, const std::optional<size_t>& id, const sprite_callback&)
        -> atlas_texture;
    auto get_or_create_sprite(int w, int h, const std::optional<size_t>& id, const sprite_callback&)
        -> atlas_texture;
    /// Like create_sprite, but writes only the CPU copy and makes no renderer call: safe on a
    /// worker thread while no other thread uses the atlas. Use it inside a batch: the textures of
    /// new sheets are created and the sprites uploaded in end_batch.
    auto place_sprite(int w, int h, const std::optional<size_t>& id, const sprite_callback&)
        -> atlas_sprite;
    /// place_sprite, or the sprite already placed with @p id.
    auto get_or_place_sprite(int w, int h, const std::optional<size_t>& id, const sprite_callback&)
        -> atlas_sprite;
    /// The texture and rectangle of @p sprite. The texture is empty until its sheet has one.
    auto sprite_texture(const atlas_sprite& sprite) const -> atlas_texture;
    void clear();

    /// Finds the CPU copy of @p tex, to read its pixels without a GPU readback.
    /// For a sprite of this atlas, returns true, the surface of its whole sheet, and the
    /// sprite's rectangle inside that surface. For any other texture, returns false, nullptr
    /// and an empty rectangle.
    /// Example: `auto [found, surf, rect] = atlas.readback_find( tex );` then, if found,
    /// `SDL_BlitSurface( surf, &rect, dst, nullptr );` draws only that sprite onto `dst`.
    auto readback_find(const texture& tex) -> std::tuple<bool, SDL_Surface*, SDL_Rect>;
    void readback_dump(const std::string& s);

    void start_batch();
    /// Creates the missing sheet textures and uploads the sheets written in the batch.
    void end_batch();

    auto get_staging_area(int width, int height)
        -> std::tuple<SDL_Texture*, SDL_Surface*, SDL_Rect>;

    auto begin() const { return sheets.begin(); }
    auto end() const { return sheets.end(); }

private:
    struct staging_area {
        SDL_Surface_Ptr surf;
        SDL_Texture_Ptr tex;
    };

    auto find_sheet(const SDL_Texture_SharedPtr& tex) -> sprite_sheet*;
    auto allocate_sprite_internal(int w, int h) -> atlas_sprite;
    /// Creates the textures of the sheets that have none. Main thread only.
    auto create_textures() -> void;
    auto update_staging_area(staging_area& staging, int width, int height) const
        -> std::tuple<SDL_Texture*, SDL_Surface*, SDL_Rect>;
    std::vector<sprite_sheet> sheets;
    /// Index into sheets for each sheet texture. The software renderer makes one sheet per sprite.
    std::unordered_map<const SDL_Texture*, int> sheet_indices;
    /// Sheets before this index are full, so new sprites skip them.
    size_t first_open_sheet = 0;
    /// Sheets before this index have their texture.
    size_t first_sheet_without_texture = 0;
    std::unordered_map<size_t, atlas_sprite> sprite_ids;

    staging_area user_staging;
    staging_area local_staging;

    int max_atlas_width;
    int max_atlas_height;
    int hint_sprite_width;
    int hint_sprite_height;
    renderer_facts renderer;
    bool is_batching;
};

#endif
