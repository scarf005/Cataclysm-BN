#pragma once

#include "coordinates.h"
#include "type_id.h"

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>

class overmap;

namespace overmap_store {

/// The active world's open handle. Never opens a world.
auto session() -> std::optional<std::uint64_t>;

auto open(const overmap& om) -> void;
auto create(const overmap& om, std::string_view document) -> void;

using tile = std::pair<tripoint_om_omt, oter_id>;
auto set(const overmap& om, const tile& edit) -> void;
auto set_batch(const overmap& om, std::span<const tile> edits) -> void;

/// Run one day and return the resulting save bins.
auto decay(const overmap& om) -> std::string;
auto flush_all() -> void;
auto discard(const dimension_id& dim) -> void;
/// Drop deferred discards after a world is opened or reopened.
auto forget_world() -> void;
/// Drop dimensions unloaded during the transaction once the server accepts changes again.
auto finish_save() -> void;

/// Whether the current thread is batching terrain edits on an overmap.
auto batching() -> bool;

/// Defers ter_set() updates into pending_tiles and flushes them as set_batch() on scope exit.
class tile_batch {
public:
    explicit tile_batch(overmap& om);
    tile_batch(const tile_batch&) = delete;
    auto operator=(const tile_batch&) -> tile_batch& = delete;
    ~tile_batch();

private:
    overmap* target = nullptr;
};

} // namespace overmap_store
