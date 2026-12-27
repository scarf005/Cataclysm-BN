#include "overmap_store.h" // IWYU pragma: associated

#include "debug.h"
#include "engine_client/calculation.h"
#include "game.h"
#include "json.h"
#include "overmap.h"
#include "overmapbuffer.h"
#include "overmapbuffer_registry.h"
#include "world.h"

#include <algorithm>
#include <exception>
#include <map>
#include <mutex>
#include <nlohmann/json.hpp>
#include <ranges>
#include <sstream>
#include <utility>

namespace overmap_store {
namespace {
using nlohmann::json;

/// Guarded because world::open() can run on worker threads while discards run on the game thread.
auto deferred_mutex = std::mutex{};
auto deferred_discards = std::map<dimension_id, std::uint64_t>{};
thread_local auto tile_batch_depth = 0;

auto key(const overmap& om) -> json {
    return {{"dimension", om.get_dimension_id().str()}, {"overmap", {om.pos().x(), om.pos().y()}}};
}

auto update(const tile& edit) -> json {
    const auto& [p, id] = edit;
    return {{"at", {p.x(), p.y(), p.z()}}, {"id", id.id().str()}};
}
} // namespace

auto open(const overmap& om) -> void { g->get_active_world()->request("overmaps.open", key(om)); }

auto create(const overmap& om, std::string_view document) -> void {
    g->get_active_world()->request("overmaps.create", key(om), document);
}

auto set(const overmap& om, const tile& edit) -> void {
    auto params = key(om);
    params.update(update(edit));
    g->get_active_world()->request("overmaps.set", std::move(params));
}

auto set_batch(const overmap& om, std::span<const tile> edits) -> void {
    if (edits.empty()) { return; }
    constexpr auto chunk = size_t{4096};
    for (auto offset = size_t{0}; offset < edits.size(); offset += chunk) {
        const auto slice = edits.subspan(offset, std::min(chunk, edits.size() - offset));
        auto params = key(om);
        auto& updates = params["updates"];
        for (const auto& edit : slice) { updates.push_back(update(edit)); }
        g->get_active_world()->request("overmaps.set_batch", std::move(params));
    }
}

auto decay(const overmap& om) -> std::string {
    auto& world = *g->get_active_world();
    world.request("overmaps.decay", key(om));
    return world.request("overmaps.groups", key(om)).result.at("groups").dump();
}

auto flush_all() -> void {
    if (!session()) { return; }
    for_each_overmapbuffer([](const dimension_id&, overmapbuffer& buffer) {
        for (const auto* om : buffer.loaded_overmaps()) { om->flush_store(); }
    });
}

auto discard(const dimension_id& dim) -> void {
    const auto active = session();
    if (!active) { return; }
    if (g->get_active_world()->is_save_tx_active()) {
        const auto guard = std::lock_guard(deferred_mutex);
        deferred_discards[dim] = *active;
        return;
    }
    g->get_active_world()->request("overmaps.discard", {{"dimension", dim.str()}});
}

auto forget_world() -> void {
    const auto guard = std::lock_guard(deferred_mutex);
    deferred_discards.clear();
}

auto finish_save() -> void {
    auto pending = std::map<dimension_id, std::uint64_t>{};
    {
        const auto guard = std::lock_guard(deferred_mutex);
        pending = std::exchange(deferred_discards, {});
    }
    for (const auto& [dim, handle] : pending) {
        if (session() != handle) { continue; }
        try {
            discard(dim);
        } catch (const std::exception& err) {
            // A completed commit cannot be rolled back.
            DebugLog(DL::Error, DC::Map) << "Could not discard overmaps: " << err.what();
        }
    }
}

auto batching() -> bool { return tile_batch_depth > 0; }

tile_batch::tile_batch(overmap& om) : target(&om) {
    if (tile_batch_depth == 0) { om.flush_store(); }
    ++tile_batch_depth;
}

tile_batch::~tile_batch() {
    --tile_batch_depth;
    if (tile_batch_depth == 0 && target != nullptr) { target->flush_store(); }
}

} // namespace overmap_store

auto overmap::register_store(const bool saved) const -> void {
    if (saved) {
        overmap_store::open(*this);
        overmap_store::set_batch(*this, pending_tiles);
    } else {
        auto document = std::ostringstream{};
        serialize(document);
        overmap_store::create(*this, document.view());
        groups_dirty = false;
    }
    pending_tiles.clear();
    store_registered = true;
}

auto overmap::prepare_store() const -> bool {
    const auto active = overmap_store::session();
    if (!store_session || load_failed || !active
        || g->get_active_world()->is_save_tx_active()) {
        return false;
    }
    if (store_session != active) {
        store_session = active;
        store_registered = false;
        pending_tiles.clear();
        groups_dirty = true;
    }
    // Drawing the map during a save can load or generate more land. The transaction
    // may have saved it, skipped it or rolled back before the first edit.
    if (!store_registered) {
        register_store(g->get_active_world()->overmap_exists(dimension_id_.str(), loc));
    } else if (!pending_tiles.empty()) {
        overmap_store::set_batch(*this, pending_tiles);
        pending_tiles.clear();
    }
    return true;
}

auto overmap::flush_store() const -> bool {
    if (!prepare_store()) { return false; }
    const auto guard = std::lock_guard(*groups_mutex);
    // Groups with individual monsters serialize relative to the current map origin and fill
    // missing cooldowns on load, so sync them whenever present.
    const auto has_monsters = std::ranges::any_of(
        zg, [](const auto& entry) { return !entry.second.monsters.empty(); });
    if (!groups_dirty && !has_monsters) { return true; }
    auto params = overmap_store::key(*this);
    auto& world = *g->get_active_world();
    if (zg.empty()) {
        world.request("overmaps.clear_groups", std::move(params));
    } else {
        auto stream = std::ostringstream{};
        auto out = JsonOut(stream);
        save_monster_groups(out);
        params["groups"] = nlohmann::json::parse(stream.view());
        world.request("overmaps.set_groups", std::move(params));
    }
    groups_dirty = false;
    return true;
}
