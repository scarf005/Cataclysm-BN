#pragma once

#include "coordinates.h"
#include "type_id.h"

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

class overmap;
class overmapbuffer;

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

/// Let the server move, signal or drop hordes on these overmaps. Pointers to their groups end.
/// Each returns false and changes nothing if the server does not own all of them or a save is open.
/// The caller then applies the rule itself. Game thread only.
auto advance_hordes(overmapbuffer& buffer, const std::vector<overmap*>& maps) -> bool;
/// Every open overmap takes part. Makes the overmap that a nemesis walks into.
auto advance_nemesis(overmapbuffer& buffer) -> bool;
struct signal {
    tripoint_abs_sm at;
    int power = 0;
};
auto signal_hordes(const std::vector<overmap*>& maps, const signal& heard) -> bool;
auto track_nemesis(const std::vector<overmap*>& maps, const tripoint_abs_sm& at) -> bool;
auto drop_nemesis(const std::vector<overmap*>& maps) -> bool;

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
