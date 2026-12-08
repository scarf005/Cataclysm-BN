#if defined(TILES) && defined(DYNAMIC_ATLAS)

#    include "cata_tiles.h"
#    include "cata_utility.h"
#    include "catch/catch.hpp"
#    include "debug_log_capture.h"
#    include "hsv_color.h"
#    include "json.h"
#    include "options.h"
#    include "sdl/dynamic_atlas.h"
#    include "sdl/overlay_ordering.h"
#    include "sdl/sdl_wrappers.h"
#    include "sdl_utils.h"
#    include "sdltiles.h"
#    include "thread_pool.h"
#    include "tile_helpers.h"

#    include <SDL3/SDL.h>
#    include <algorithm>
#    include <chrono>
#    include <condition_variable>
#    include <cstdint>
#    include <cstdio>
#    include <cstdlib>
#    include <cstring>
#    include <future>
#    include <latch>
#    include <map>
#    include <mutex>
#    include <ranges>
#    include <set>
#    include <sstream>
#    include <string>
#    include <thread>
#    include <utility>
#    include <vector>

namespace {

/// Number of distinct RGBA values in the CPU copy of the sheet region that holds @p tex.
auto distinct_colors(dynamic_atlas& atlas, const texture& tex) -> size_t {
    const auto [found, sheet, rect] = atlas.readback_find(tex);
    REQUIRE(found);
    REQUIRE(sheet != nullptr);
    const auto rgba = to_rgba(sheet);
    const auto* const pixels = static_cast<const std::uint8_t*>(rgba->pixels);
    auto colors = std::set<std::uint32_t>{};
    for (auto y = rect.y; y < rect.y + rect.h; ++y) {
        for (auto x = rect.x; x < rect.x + rect.w; ++x) {
            auto value = std::uint32_t{};
            std::memcpy(&value, pixels + y * rgba->pitch + x * 4, sizeof(value));
            colors.insert(value);
        }
    }
    return colors.size();
}

/// View of the pixels of RGBA32 surface @p surf inside @p rect, without a copy.
auto pixels_in(SDL_Surface* const surf, const SDL_Rect& rect) -> SDL_Surface_Ptr {
    auto* const first =
        static_cast<std::uint8_t*>(surf->pixels) + rect.y * surf->pitch + rect.x * 4;
    return SDL_Surface_Ptr(
        SDL_CreateSurfaceFrom(rect.w, rect.h, SDL_PIXELFORMAT_RGBA32, first, surf->pitch));
}

/// Checks that each sprite in @p sprites has the same pixels in the atlas CPU copy as in its GPU
/// sheet. Reads each sheet back from the GPU once.
auto check_cpu_copy_equals_gpu(dynamic_atlas& atlas, const std::vector<const texture*>& sprites)
    -> void {
    auto sheets = std::map<SDL_Surface*, std::pair<SDL_Surface_Ptr, SDL_Surface_Ptr>>{};
    for (const auto* const tex : sprites) {
        const auto [found, sheet, rect] = atlas.readback_find(*tex);
        REQUIRE(found);
        REQUIRE(sheet != nullptr);
        auto& [cpu, gpu] = sheets[sheet];
        if (!cpu) {
            const auto it = std::ranges::find_if(atlas, [&](const auto& s) {
                return s.surface.get() == sheet;
            });
            cpu = to_rgba(sheet);
            gpu = texture_pixels(get_sdl_renderer().get(), it->texture.get());
        }
        CHECK(same_pixels(pixels_in(cpu.get(), rect).get(), pixels_in(gpu.get(), rect).get()));
    }
}

/// One variant of a tile sprite list: its weight and its sprite indices.
struct sprite_variant {
    int weight;
    std::vector<int> sprites;
    auto operator<=>(const sprite_variant&) const = default;
};

auto variants(const tile_type::sprite_list& list) -> std::vector<sprite_variant> {
    return list | std::views::transform([](const auto& v) {
               return sprite_variant{.weight = v.weight, .sprites = v.obj};
           })
         | std::ranges::to<std::vector>();
}

/// Adds the named color @p name, like a "named_color" object of the game data.
auto add_named_color(const std::string& name, const RGBColor& color) -> void {
    auto os = std::ostringstream();
    auto jsout = JsonOut(os);
    jsout.start_object();
    jsout.member("name", name);
    jsout.member("value", color);
    jsout.end_object();
    auto is = std::istringstream(os.str());
    auto jsin = JsonIn(is);
    RGBColor::load_named_color(jsin.get_object(), "test");
}

/// Installs the SDL renderer named @p kind ("software", "opengl", ...) on a hidden window as the
/// global SDL renderer while it lives. "gpu" makes an offscreen SDL GPU renderer instead.
/// valid() is false when a renderer is already installed or this machine cannot make one.
class renderer_scope {
public:
    explicit renderer_scope(const std::string& kind) {
        if (get_sdl_renderer() || !SDL_WasInit(SDL_INIT_VIDEO)) { return; }
        auto renderer = SDL_Renderer_Ptr{};
        if (kind == "gpu") {
            renderer.reset(SDL_CreateGPURenderer(nullptr, nullptr));
        } else {
            window_.reset(SDL_CreateWindow("cata_test_atlas", 64, 64, SDL_WINDOW_HIDDEN));
            if (window_) { renderer.reset(SDL_CreateRenderer(window_.get(), kind.c_str())); }
        }
        if (!renderer) { return; }
        set_sdl_renderer(std::move(renderer));
        installed_ = true;
    }
    ~renderer_scope() {
        if (installed_) { set_sdl_renderer(SDL_Renderer_Ptr()); }
    }
    renderer_scope(const renderer_scope&) = delete;
    auto operator=(const renderer_scope&) -> renderer_scope& = delete;

    auto valid() const -> bool { return installed_; }

private:
    SDL_Window_Ptr window_;
    bool installed_ = false;
};

} // namespace

/// Checks the CPU copy of the tile atlas that tinted sprites are built from.
/// Builds the "unknown" tile sprite at brightness 1.0 and at 64 values from 0.30 to 0.93, on the
/// software renderer and on an offscreen GPU renderer when this machine has one. A dimmed sprite
/// has as many distinct colors as the source sprite. A sprite built from a missed lookup is one
/// flat magenta color. Every built sprite has the same pixels in the CPU copy as on the GPU.
TEST_CASE("tinted_sprite_build_keeps_atlas_cpu_copy_equal_to_gpu", "[tiles]") {
    const auto kind = GENERATE(as<std::string>{}, "software", "gpu");
    const auto renderer = renderer_scope(kind);
    const auto fixture = tile_context_fixture(/*alias_overmap_context=*/true);
    if (!renderer.valid() || !fixture.valid()) {
        WARN("skipped: this environment cannot set up a headless " << kind << " tile context");
        return;
    }
    const auto& ts = *tilecontext->current_tileset();
    auto& atlas = *ts.texture_atlas();

    const auto* const unknown = ts.find_tile_type("unknown");
    REQUIRE(unknown != nullptr);
    const auto* const sprites = unknown->sprite.fg.pick(0);
    REQUIRE((sprites != nullptr && !sprites->empty()));
    const auto build = [&](const float brightness) {
        auto tint = tint_config{};
        tint.brightness = brightness;
        const auto built =
            ts.get_or_default(sprites->front(), TILESET_NO_MASK, tileset_fx_type::none, tint);
        REQUIRE(built.tex != nullptr);
        return built.tex;
    };
    const auto* const source = build(1.0f);
    auto built = std::vector<const texture*>{source};
    for (auto i = 0; i < 64; ++i) { built.push_back(build(0.30f + 0.01f * i)); }

    REQUIRE(distinct_colors(atlas, *source) > 1);
    CHECK(distinct_colors(atlas, *built[8]) == distinct_colors(atlas, *source));
    check_cpu_copy_equals_gpu(atlas, built);
}

/// Checks that the atlas CPU copy holds every sprite with the same pixels as the GPU sheets.
/// The atlas has 64 x 64 sheets and 16 x 16 sprites, so a GPU sheet holds 16 sprites and the
/// software renderer makes one sheet per sprite. Makes 20 sprites outside a batch, 20 inside a
/// batch and 20 outside again: on the GPU renderer that fills 4 sheets, and the batch writes into a
/// sheet made before it. Sprite n is one flat color (n, 255 - n, 7n). Each sprite has its color in
/// the CPU copy and the same pixels on the GPU. A texture from outside the atlas is not found.
TEST_CASE("atlas_cpu_copy_matches_gpu_for_sprites_made_inside_and_outside_a_batch", "[tiles]") {
    const auto kind = GENERATE(as<std::string>{}, "software", "gpu");
    const auto renderer = renderer_scope(kind);
    if (!renderer.valid()) {
        WARN("skipped: this environment cannot make a headless " << kind << " renderer");
        return;
    }
    auto atlas = dynamic_atlas({
        .max_width = 64,
        .max_height = 64,
        .hint_sprite_width = 16,
        .hint_sprite_height = 16,
        .renderer = read_renderer_facts(get_sdl_renderer()),
    });
    auto made = std::vector<texture>{};
    const auto make = [&](const int count) {
        for (auto i = 0; i < count; ++i) {
            const auto n = static_cast<Uint8>(made.size());
            const auto [tex, rect] = atlas.create_sprite(
                16, 16, std::nullopt, [&](SDL_Surface* const surf, const SDL_Rect* const dst) {
                    SDL_FillSurfaceRect(surf, dst, SDL_MapSurfaceRGBA(surf, n, 255 - n, n * 7, 255));
                });
            made.emplace_back(tex, rect);
        }
    };
    make(20);
    atlas.start_batch();
    make(20);
    atlas.end_batch();
    make(20);
    if (kind == "gpu") { CHECK(std::ranges::distance(atlas) == 4); }

    for (auto n = 0; n < static_cast<int>(made.size()); ++n) {
        const auto [found, sheet, rect] = atlas.readback_find(made[n]);
        REQUIRE(found);
        REQUIRE(sheet != nullptr);
        auto r = Uint8{};
        auto g = Uint8{};
        auto b = Uint8{};
        auto a = Uint8{};
        SDL_ReadSurfacePixel(sheet, rect.x + 15, rect.y + 15, &r, &g, &b, &a);
        CHECK(r == n);
        CHECK(g == 255 - n);
        CHECK(b == static_cast<Uint8>(n * 7));
    }
    check_cpu_copy_equals_gpu(
        atlas,
        made | std::views::transform([](const auto& t) {
            return &t;
        }) | std::ranges::to<std::vector>());

    const auto outside = SDL_Texture_SharedPtr(
        CreateTexture(get_sdl_renderer(), sdl_color_pixel_format, SDL_TEXTUREACCESS_TARGET, 16, 16));
    const auto [found, sheet, rect] = atlas.readback_find(texture(outside, SDL_Rect{0, 0, 16, 16}));
    CHECK_FALSE(found);
    CHECK(sheet == nullptr);
    CHECK(rect.w == 0);
}

/// Checks sprites placed while their sheet has no texture yet. Tileset sprites are placed on a
/// worker thread, where no renderer call is allowed, and the sheet textures are created on the
/// main thread in end_batch afterwards. Places 20 sprites of 16 x 16 into 64 x 64 sheets inside a
/// batch; sprite n is one flat color (n, 255 - n, 7n). No sheet has a texture before end_batch.
/// After it, each sprite has the texture of its own sheet and the placed rectangle, its color is in
/// the CPU copy, and the GPU sheet has the same pixels.
TEST_CASE(
    "atlas_sprites_placed_before_their_sheet_has_a_texture_resolve_after_the_batch", "[tiles]") {
    const auto kind = GENERATE(as<std::string>{}, "software", "gpu");
    const auto renderer = renderer_scope(kind);
    if (!renderer.valid()) {
        WARN("skipped: this environment cannot make a headless " << kind << " renderer");
        return;
    }
    auto atlas = dynamic_atlas({
        .max_width = 64,
        .max_height = 64,
        .hint_sprite_width = 16,
        .hint_sprite_height = 16,
        .renderer = read_renderer_facts(get_sdl_renderer()),
    });
    atlas.start_batch();
    auto placed = std::vector<atlas_sprite>{};
    for (auto i = 0; i < 20; ++i) {
        const auto n = static_cast<Uint8>(i);
        placed.push_back(atlas.place_sprite(
            16, 16, std::nullopt, [&](SDL_Surface* const surf, const SDL_Rect* const dst) {
                SDL_FillSurfaceRect(surf, dst, SDL_MapSurfaceRGBA(surf, n, 255 - n, n * 7, 255));
            }));
    }
    CHECK(std::ranges::none_of(atlas, [](const auto& s) { return s.texture != nullptr; }));
    atlas.end_batch();
    if (kind == "gpu") { CHECK(std::ranges::distance(atlas) == 2); }

    auto made = std::vector<texture>{};
    for (auto n = 0; n < static_cast<int>(placed.size()); ++n) {
        const auto [tex, rect] = atlas.sprite_texture(placed[n]);
        const auto& sheet = *std::ranges::next(atlas.begin(), placed[n].sheet);
        REQUIRE(tex != nullptr);
        CHECK(tex == sheet.texture);
        CHECK(rect == placed[n].rect);
        made.emplace_back(tex, rect);
        const auto [found, surf, found_rect] = atlas.readback_find(made.back());
        REQUIRE(found);
        CHECK(surf == sheet.surface.get());
        CHECK(found_rect == rect);
        auto r = Uint8{};
        auto g = Uint8{};
        auto b = Uint8{};
        auto a = Uint8{};
        SDL_ReadSurfacePixel(surf, rect.x + 15, rect.y + 15, &r, &g, &b, &a);
        CHECK(r == n);
        CHECK(g == 255 - n);
        CHECK(b == static_cast<Uint8>(n * 7));
    }
    check_cpu_copy_equals_gpu(
        atlas,
        made | std::views::transform([](const auto& t) {
            return &t;
        }) | std::ranges::to<std::vector>());
}

/// Checks that loading a tileset with its base phase on a pool worker gives the same tileset as
/// loading it on the main thread alone. Loading a world runs the base phase on a worker while the
/// game data is read, and the finish phase later on the main thread. Loads "hoder" (three
/// tilesheets, two sprite sizes, ASCII tiles) both ways. Both tilesets have the same tile ids with
/// the same sprite variants, and every sprite index has the same pixels in the atlas CPU copy. The
/// sprites of the worker-loaded tileset have the same pixels on the GPU, so their sheet textures
/// were created and uploaded after the base phase.
TEST_CASE("tileset_with_its_base_phase_on_a_worker_equals_the_main_thread_load", "[tiles]") {
    const auto kind = GENERATE(as<std::string>{}, "software", "gpu");
    const auto renderer = renderer_scope(kind);
    if (!renderer.valid()) {
        WARN("skipped: this environment cannot make a headless " << kind << " renderer");
        return;
    }
    auto& pool = get_thread_pool();
    if (pool.num_workers() == 0) {
        WARN("skipped: the pool has no workers to run the base phase on");
        return;
    }
    const auto id = std::string("hoder");
    auto ahead = tileset();
    auto ahead_loader = tileset_loader(ahead, get_sdl_renderer());
    pool.submit_returning([&] {
            ahead_loader.load_base(id, /*precheck=*/false, /*pump_events=*/false);
        })
        .get();
    ahead_loader.finish_load(/*pump_events=*/false);
    auto sync = tileset();
    tileset_loader(sync, get_sdl_renderer()).load(id, /*precheck=*/false, /*pump_events=*/false);

    CHECK(ahead.get_tileset_id() == id);
    const auto& ahead_tiles = ahead.get_tile_ids();
    const auto& sync_tiles = sync.get_tile_ids();
    REQUIRE(sync_tiles.size() > 100);
    CHECK(ahead_tiles.size() == sync_tiles.size());
    auto differing_tiles = std::vector<std::string>{};
    for (const auto& [tile_id, tile] : sync_tiles) {
        const auto it = ahead_tiles.find(tile_id);
        if (it == ahead_tiles.end() || variants(it->second.sprite.fg) != variants(tile.sprite.fg)
            || variants(it->second.sprite.bg) != variants(tile.sprite.bg)) {
            differing_tiles.push_back(tile_id);
        }
    }
    CHECK(differing_tiles.empty());

    auto differing_sprites = std::vector<int>{};
    auto ahead_sprites = std::vector<const texture*>{};
    for (auto i = 0; i < 65536; ++i) {
        const auto [ahead_found, ahead_sheet, ahead_rect] = ahead.get_sprite_surface(i);
        const auto [sync_found, sync_sheet, sync_rect] = sync.get_sprite_surface(i);
        if (!ahead_found && !sync_found) { continue; }
        if (ahead_found != sync_found
            || !same_pixels(
                pixels_in(ahead_sheet, ahead_rect).get(), pixels_in(sync_sheet, sync_rect).get())) {
            differing_sprites.push_back(i);
            continue;
        }
        ahead_sprites.push_back(
            ahead.get_or_default(i, TILESET_NO_MASK, tileset_fx_type::none).tex);
    }
    CHECK(differing_sprites.empty());
    REQUIRE(ahead_sprites.size() > 100);
    check_cpu_copy_equals_gpu(*ahead.texture_atlas(), ahead_sprites);
}

/// Checks that loading a tileset on the main thread finishes while every pool worker is busy.
/// Loading a world loads the mod tilesets on the main thread while the pool runs long mapgen
/// tasks, and the decode tasks of their images wait in the pool queue behind those. Blocks every
/// worker on a latch, then loads "hoder" with tileset_loader::load. Its image decode tasks queue
/// behind the blocked workers, so the main thread must decode the images itself. A watchdog
/// thread releases the workers after 60 s in case the load waits for them, and the test checks
/// that the watchdog did not do so and that the tileset has its tiles.
TEST_CASE("tileset_load_on_the_main_thread_finishes_while_every_pool_worker_is_busy", "[tiles]") {
    const auto renderer = renderer_scope("software");
    if (!renderer.valid()) {
        WARN("skipped: this environment cannot make a headless software renderer");
        return;
    }
    auto& pool = get_thread_pool();
    const auto workers = static_cast<std::ptrdiff_t>(pool.num_workers());
    if (workers == 0) {
        WARN("skipped: the pool has no workers, so images are not decoded ahead");
        return;
    }
    auto started = std::latch(workers);
    auto release = std::latch(1);
    auto blockers = std::vector<std::future<void>>{};
    auto watchdog_mutex = std::mutex{};
    auto watchdog_wake = std::condition_variable{};
    auto watchdog_stopped = false;
    auto watchdog_fired = false;
    auto watchdog = std::thread([&] {
        auto lock = std::unique_lock(watchdog_mutex);
        watchdog_fired = !watchdog_wake.wait_for(lock, std::chrono::seconds(60), [&] {
            return watchdog_stopped;
        });
        release.count_down();
    });
    // Releases the workers on every exit path, also after a failed REQUIRE or an exception.
    const auto release_workers = on_out_of_scope([&] {
        {
            const auto lock = std::scoped_lock(watchdog_mutex);
            watchdog_stopped = true;
        }
        watchdog_wake.notify_one();
        watchdog.join();
        std::ranges::for_each(blockers, [](const auto& blocker) { blocker.wait(); });
    });
    for (auto i = 0; i < workers; ++i) {
        blockers.push_back(pool.submit_returning([&] {
            started.count_down();
            release.wait();
        }));
    }
    started.wait();

    auto ts = tileset();
    tileset_loader(ts, get_sdl_renderer()).load("hoder", /*precheck=*/false, /*pump_events=*/false);

    const auto fired = [&] {
        const auto lock = std::scoped_lock(watchdog_mutex);
        return watchdog_fired;
    }();
    CHECK_FALSE(fired);
    CHECK(ts.get_tile_ids().size() > 100);
}

/// Checks that a failed tileset load keeps the mutation overlay ordering. The tileset loaded before
/// stays in use after a failed load, so its ordering must stay too. Sets the ordering to
/// {"test_overlay": 7}, then force-loads the missing tileset "test_missing_tileset" into the main
/// tile context. The load throws, and the ordering is unchanged.
TEST_CASE("failed_tileset_load_keeps_the_mutation_overlay_ordering", "[tiles]") {
    const auto renderer = renderer_scope("software");
    const auto fixture = tile_context_fixture(/*alias_overmap_context=*/true);
    if (!renderer.valid() || !fixture.valid()) {
        WARN("skipped: this environment cannot set up a headless software tile context");
        return;
    }
    const auto ordering = std::map<std::string, int>{{"test_overlay", 7}};
    const auto saved = std::exchange(tileset_mutation_overlay_ordering, ordering);
    const auto restore = on_out_of_scope([&] { tileset_mutation_overlay_ordering = saved; });
    // The load logs an error about the missing tileset, which would fail the run.
    capture_debug_errors_during([] {
        CHECK_THROWS(tilecontext->load_tileset(
            "test_missing_tileset", {}, /*precheck=*/false, /*force=*/true));
    });
    CHECK(tileset_mutation_overlay_ordering == ordering);
}

/// Checks the default tint of tiles in a base tileset config. The base phase of a tileset load
/// runs on a pool worker while the main thread reads the game data, which has the named colors,
/// so a tint name must be looked up only in the finish phase. Loads the fixture tileset
/// "test_named_tint" (tests/data/tileset_named_tint) with no named colors, then adds the named
/// color "Test named tint" and finishes the load, like a world load does. The tiles tinted by
/// that name, by a hex string and by an array must have those colors, without an error. The
/// named colors and the tileset list are restored afterwards.
TEST_CASE("tileset_looks_up_named_default_tints_after_its_base_phase", "[tiles]") {
    const auto renderer = renderer_scope("software");
    if (!renderer.valid()) {
        WARN("skipped: this environment cannot make a headless software renderer");
        return;
    }
    const auto id = std::string("test_named_tint");
    const auto saved_colors = RGBColor::get_all_named_colors();
    const auto restore = on_out_of_scope([&] {
        RGBColor::unload_names();
        for (const auto& [color, name] : saved_colors) { add_named_color(name, color); }
        TILESETS.erase(id);
    });
    TILESETS[id] = "tests/data/tileset_named_tint";
    RGBColor::unload_names();

    auto ts = tileset();
    auto loader = tileset_loader(ts, get_sdl_renderer());
    loader.load_base(id, /*precheck=*/false, /*pump_events=*/false);
    add_named_color("Test named tint", RGBColor(12, 34, 56, 255));
    loader.finish_load(/*pump_events=*/false);

    const auto tint = [&](const std::string& tile_id) {
        const auto* const tile = ts.find_tile_type(tile_id);
        REQUIRE(tile != nullptr);
        REQUIRE(tile->default_tint.has_value());
        return RGBColor(*tile->default_tint);
    };
    CHECK(tint("test_named_tint") == RGBColor(12, 34, 56, 255));
    CHECK(tint("test_hex_tint") == RGBColor(0x10, 0x20, 0x30, 255));
    CHECK(tint("test_array_tint") == RGBColor(1, 2, 3, 255));
}

/// Benchmark for many distinct tinted sprites. Loads UltimateCataclysm on the renderer named by
/// PROFILE_RENDERER (default "gpu", the offscreen SDL GPU renderer). Each frame draws 2000 sprites
/// into a 1920 x 1080 target, builds 50 new tinted sprites and submits the frame. Tinted sprite k
/// tints source sprite k % sources with color c * (37, 91, 173), c = k / sources + 1. PROFILE_TINTS
/// (default 20000) sets the number of tinted sprites. Prints the time spent in get_or_default, the
/// total time including the final GPU wait and the sheets added. Then checks that every built
/// sprite has the same pixels in the CPU copy as on the GPU.
TEST_CASE("build_many_tinted_sprites_benchmark", "[.][benchmark]") {
    using clock = std::chrono::steady_clock;
    const auto* const kind = std::getenv("PROFILE_RENDERER");
    const auto renderer = renderer_scope(kind ? kind : "gpu");
    REQUIRE(renderer.valid());
    const auto fixture = tile_context_fixture(/*alias_overmap_context=*/true);
    REQUIRE(fixture.valid());
    tilecontext->load_tileset(
        "UltimateCataclysm", {}, /*precheck=*/false, /*force=*/true, /*pump_events=*/false);
    const auto& ts = *tilecontext->current_tileset();
    auto& atlas = *ts.texture_atlas();
    const auto& r = get_sdl_renderer();

    auto sources = std::vector<int>{};
    auto source_textures = std::vector<const texture*>{};
    for (auto i = 0; i < 65536; ++i) {
        const auto found = ts.get_or_default(i, TILESET_NO_MASK, tileset_fx_type::none);
        if (found.tex == nullptr) { continue; }
        sources.push_back(i);
        source_textures.push_back(found.tex);
    }
    REQUIRE(!sources.empty());

    const auto* const tints_env = std::getenv("PROFILE_TINTS");
    const auto tints = tints_env ? std::stoi(tints_env) : 20000;
    constexpr auto per_frame = 50;
    constexpr auto draws_per_frame = 2000;
    const auto frame = SDL_Texture_Ptr(
        SDL_CreateTexture(r.get(), sdl_color_pixel_format, SDL_TEXTUREACCESS_TARGET, 1920, 1080));
    const auto sheets_before = std::ranges::distance(atlas);
    auto built = std::vector<const texture*>{};
    auto build_time = clock::duration{};
    const auto start = clock::now();
    for (auto first = 0; first < tints; first += per_frame) {
        SDL_SetRenderTarget(r.get(), frame.get());
        for (auto d = 0; d < draws_per_frame; ++d) {
            const auto dst = SDL_Rect{(d % 60) * 32, (d / 60 % 34) * 32, 32, 32};
            source_textures[(first + d) % source_textures.size()]->render_copy(r, &dst);
        }
        for (auto k = first; k < std::min(first + per_frame, tints); ++k) {
            const auto c = static_cast<int>(k / sources.size()) + 1;
            const auto tint = tint_config(
                SDL_Color{static_cast<Uint8>(c * 37), static_cast<Uint8>(c * 91),
                          static_cast<Uint8>(c * 173), 255});
            const auto t0 = clock::now();
            const auto result = ts.get_or_default(
                sources[k % sources.size()], TILESET_NO_MASK, tileset_fx_type::none, tint);
            build_time += clock::now() - t0;
            REQUIRE(result.tex != nullptr);
            built.push_back(result.tex);
        }
        SDL_SetRenderTarget(r.get(), nullptr);
        SDL_RenderPresent(r.get());
    }
    // Wait for the GPU to finish every submitted frame.
    SDL_SetRenderTarget(r.get(), frame.get());
    const auto pixel = SDL_Rect{0, 0, 1, 1};
    SDL_DestroySurface(SDL_RenderReadPixels(r.get(), &pixel));
    SDL_SetRenderTarget(r.get(), nullptr);
    const auto ms = [](const clock::duration d) {
        return std::chrono::duration<double, std::milli>(d).count();
    };
    std::printf(
        "tint_stress renderer=%s tints=%d sources=%zu build_ms=%.1f total_ms=%.1f sheets_before=%td "
        "sheets_added=%td\n",
        SDL_GetRendererName(r.get()), tints, sources.size(), ms(build_time),
        ms(clock::now() - start), sheets_before, std::ranges::distance(atlas) - sheets_before);
    check_cpu_copy_equals_gpu(atlas, built);
}

#endif // TILES && DYNAMIC_ATLAS
