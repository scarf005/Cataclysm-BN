#include "mapbuffer_registry.h"

#include "map/submap_load_manager.h"
#include "mapbuffer.h"
#include "overmap/overmapbuffer_registry.h" // g_active_dimension_id
#include "profile.h"
#include "thread_pool.h"

#include <vector>

mapbuffer_registry MAPBUFFER_REGISTRY;

mapbuffer_registry::mapbuffer_registry() {
    // Eagerly create the primary dimension slot so that code which holds
    // references/pointers to MAPBUFFER.primary() never observes a dangling state.
    auto& primary =
        *buffers_.emplace(primary_dimension_id(), std::make_unique<mapbuffer>(true)).first->second;
    primary.set_dimension_id(primary_dimension_id());
}

auto mapbuffer_registry::get(const dimension_id& dim_id) -> mapbuffer& {
    ZoneScoped;
    auto it = buffers_.find(dim_id);
    if (it == buffers_.end()) {
        auto result = buffers_.emplace(dim_id, std::make_unique<mapbuffer>(true));
        result.first->second->set_dimension_id(dim_id);
        it = result.first;
        ++generation_;
    }
    return *it->second;
}

auto mapbuffer_registry::find(const dimension_id& dim_id) -> mapbuffer* {
    ZoneScoped;
    const auto it = buffers_.find(dim_id);
    return it == buffers_.end() ? nullptr : it->second.get();
}

auto mapbuffer_registry::find(const dimension_id& dim_id) const -> const mapbuffer* {
    ZoneScoped;
    const auto it = buffers_.find(dim_id);
    return it == buffers_.end() ? nullptr : it->second.get();
}

auto mapbuffer_registry::is_registered(const dimension_id& dim_id) const -> bool {
    return buffers_.count(dim_id) > 0;
}

auto mapbuffer_registry::has_any_loaded(const dimension_id& dim_id) const -> bool {
    const auto it = buffers_.find(dim_id);
    if (it == buffers_.end()) { return false; }
    return !it->second->is_empty();
}

auto mapbuffer_registry::unload_dimension(const dimension_id& dim_id) -> void {
    if (auto* const buffer = find(dim_id)) {
        buffer->clear();
        buffers_.erase(dim_id);
        ++generation_;
    }
}

auto mapbuffer_registry::clear_all() -> void {
    // A worker that still makes a map reads the data and adds its squares to a buffer, also to a
    // new one, so it ends before the walk.
    submap_loader.discard_lazy_loads();
    for_each([](const dimension_id&, mapbuffer& buffer) { buffer.clear(); });
}

auto mapbuffer_registry::for_each(const std::function<void(const dimension_id&, mapbuffer&)>& fn)
    -> void {
    for (auto& kv : buffers_) { fn(kv.first, *kv.second); }
}

auto mapbuffer_registry::primary() -> mapbuffer& { return get(primary_dimension_id()); }

auto mapbuffer_registry::active() -> mapbuffer& { return get(g_active_dimension_id); }

auto mapbuffer_registry::active_dimension_ids() const -> std::vector<dimension_id> {
    std::vector<dimension_id> ids;
    ids.reserve(buffers_.size());
    for (const auto& kv : buffers_) { ids.push_back(kv.first); }
    return ids;
}

void mapbuffer_registry::save_all() {
    // The buffers are saved in parallel, so copy the ids first.
    const auto dim_ids = active_dimension_ids();
    parallel_for(0, static_cast<int>(dim_ids.size()), [&](int i) {
        buffers_.at(dim_ids[i])->save();
    });
}
