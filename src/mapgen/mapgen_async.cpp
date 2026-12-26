#include "mapgen_async.h"

#include "../overmap/overmapbuffer.h"
#include "auto_note.h"
#include "catalua.h"
#include "clzones.h"
#include "color.h"
#include "game.h"
#include "init.h"
#include "map/map.h"
#include "map/mapbuffer_registry.h"
#include "map/submap.h"
#include "map_extras.h"
#include "mapgen_constructor.h"
#include "math/point.h"
#include "math/rng_seed.h"
#include "options.h"
#include "overmap/overmapbuffer_registry.h"
#include "utils/string_formatter.h"
#include "utils/string_id.h"

#include <algorithm>
#include <atomic>
#include <memory>
#include <mutex>
#include <optional>
#include <ranges>
#include <utility>
#include <vector>

namespace {

std::mutex g_hook_mutex;
std::vector<deferred_mapgen_hook> g_hooks;

std::mutex g_autonote_mutex;
std::vector<deferred_autonote> g_autonotes;

// Cached flag: are any on_mapgen_postprocess hooks registered?
// Written on the main thread after mod load; read from worker threads.
// Plain std::atomic<bool> — no Android-specific fallback needed
// (the atomic_ref<float> workaround in shadowcasting.cpp does not apply here).
std::atomic<bool> g_has_mapgen_hooks{false};

constinit thread_local mapgen_outbox* tl_outbox = nullptr;

} // namespace

mapgen_outbox_scope::mapgen_outbox_scope(mapgen_outbox& outbox)
    : outer_(std::exchange(tl_outbox, &outbox)) {}

mapgen_outbox_scope::~mapgen_outbox_scope() { tl_outbox = outer_; }

auto current_mapgen_outbox() -> mapgen_outbox* { return tl_outbox; }

auto give_up_mapgen_job(std::vector<std::unique_ptr<submap>> squares) -> void {
    if (tl_outbox == nullptr) { return; }
    *tl_outbox = {};
    std::ranges::move(squares, std::back_inserter(tl_outbox->given_up));
}

auto queue_mapgen_outbox(mapgen_outbox outbox) -> void {
    std::ranges::for_each(outbox.hooks, push_deferred_mapgen_hook);
    std::ranges::for_each(outbox.autonotes, push_deferred_autonote);
    std::ranges::for_each(outbox.zones, [](const deferred_zone& zone) {
        defer_zone_add(
            zone.name, zone.type, zone.fac, zone.invert, zone.enabled, zone.start, zone.end);
    });
}

void push_deferred_mapgen_hook(deferred_mapgen_hook h) {
    // Fast path: skip the lock and the queue entirely when no hooks exist.
    if (!g_has_mapgen_hooks.load(std::memory_order_relaxed)) { return; }
    if (tl_outbox != nullptr) {
        tl_outbox->hooks.push_back(std::move(h));
        return;
    }
    std::lock_guard<std::mutex> lk(g_hook_mutex);
    g_hooks.push_back(std::move(h));
}

void refresh_mapgen_postprocess_hook_presence(cata::lua_state& state) {
    g_has_mapgen_hooks.store(cata::has_mapgen_postprocess_hooks(state), std::memory_order_relaxed);
}

void push_deferred_autonote(deferred_autonote entry) {
    if (tl_outbox != nullptr) {
        tl_outbox->autonotes.push_back(std::move(entry));
        return;
    }
    std::lock_guard<std::mutex> lk(g_autonote_mutex);
    g_autonotes.push_back(std::move(entry));
}

auto record_extra(const deferred_autonote& entry) -> void {
    const auto extra_sid = string_id<map_extra>(entry.extra_id);
    auto& omap = get_overmapbuffer(entry.dim);
    if (!omap.add_extra(entry.omt_pos, extra_sid)) { return; }

    auto& settings = get_auto_notes_settings();
    settings.set_discovered(extra_sid);
    if (!get_option<bool>("AUTO_NOTES") || !get_option<bool>("AUTO_NOTES_MAP_EXTRAS")
        || !settings.has_auto_note_enabled(extra_sid)) {
        return;
    }

    const auto& extra = extra_sid.obj();
    const auto sprite_prefix =
        extra.looks_like && !extra.looks_like->empty()
            ? "SPRITE:" + *extra.looks_like + ";"
            : std::string{};
    omap.add_note(
        entry.omt_pos,
        sprite_prefix
            + string_format(
                "%s:%s;<color_yellow>%s</color>: <color_white>%s</color>", extra.get_symbol(),
                get_note_string_from_color(extra.color), extra.name(), extra.description()));
}

void run_deferred_autonotes() {
    std::vector<deferred_autonote> pending;
    {
        std::lock_guard<std::mutex> lk(g_autonote_mutex);
        pending.swap(g_autonotes);
    }
    if (pending.empty() || !g->get_active_world()) { return; }

    std::ranges::for_each(pending, [](const deferred_autonote& entry) {
        // A dimension that was left has no overmaps any more, and this must not make them again.
        if (has_any_overmapbuffer(entry.dim)) { record_extra(entry); }
    });
}

auto publish_deferred_mapgen() -> void {
    run_deferred_autonotes();
    run_deferred_mapgen_hooks();
    flush_deferred_zones();
}

auto mapgen_rng_seed(const mapgen_rng_seed_options& opts) -> unsigned int {
    return rng_seed({
        .seed = g->get_seed(),
        .attempt = g->get_map_rerolls(),
        .dimension = opts.dim.str(),
        .pos = opts.omt.raw(),
        .purpose = static_cast<int>(opts.use),
    });
}

void run_deferred_mapgen_hooks() {
    // Drain under the lock, then process without holding it.
    std::vector<deferred_mapgen_hook> pending;
    {
        std::lock_guard<std::mutex> lk(g_hook_mutex);
        pending.swap(g_hooks);
    }

    // Fast path: nothing queued.  Skip the Lua state access entirely.
    if (pending.empty()) { return; }

    // Sort by dimension so each batch can reuse one constructor. The hooks of a dimension keep
    // their order.
    std::ranges::stable_sort(pending, [](const auto& a, const auto& b) { return a.dim < b.dim; });

    // Reuse one constructor per dimension group so the batch function can
    // amortise Lua table allocation and hook-table lookup over all OMTs.
    auto constructor = std::unique_ptr<mapgen_constructor>();
    auto cur_dim = std::optional<dimension_id>();
    std::vector<cata::mapgen_hook_batch_item> batch;
    batch.reserve(pending.size());

    const auto flush = [&]() {
        if (batch.empty()) { return; }
        cata::run_on_mapgen_postprocess_hooks_batch(
            *DynamicDataLoader::get_instance().lua, *constructor, batch);
        batch.clear();
    };

    std::ranges::for_each(pending, [&](const auto& h) {
        if (!cur_dim || h.dim != *cur_dim) {
            flush();
            cur_dim = h.dim;
            constructor = std::make_unique<mapgen_constructor>(MAPBUFFER_REGISTRY.get(h.dim));
        }
        batch.push_back({
            .omt_pos = h.omt_pos,
            .when = h.when,
            .seed = mapgen_rng_seed({.dim = h.dim, .omt = h.omt_pos, .use = mapgen_rng_use::hooks}),
        });
    });
    flush();
}
