#pragma once

#include "coordinates.h"
#include "map_memory.h"
#include "type_id.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

class avatar;
class map;
class vehicle;

namespace map_perception {

struct orientation {
    int subtile = 0;
    int rotation = 0;
};

/// The native tile selection of a cell's furniture and trap, and of its terrain with the connection
/// mask.
struct cell_orientations {
    uint8_t terrain_mask = 0;
    orientation terrain;
    orientation furniture;
    orientation trap;
};

/// What decides which squares the avatar sees, read once when many squares are looked at.
struct sight {
    bool blind = false;
    int clairvoyance = 0;
};
auto current_sight() -> sight;

/// Connections to the neighbours the avatar knows and, for unconnected furniture, the alignment to
/// walls or workbenches, for a currently visible cell.
auto visible_orientations(const map& here, const tripoint_bub_ms& p, const sight& view)
    -> cell_orientations;

/// The orientation of the terrain of a square in sight alone, `visible_orientations( ...
/// ).terrain`.
auto terrain_orientation(const map& here, const tripoint_bub_ms& p, const sight& view)
    -> orientation;

/// The multitile key `tile_config.json` names a native subtile index by; empty for an unknown
/// index.
auto multitile_key(int subtile) -> std::string;

/// Pure SEWN connection mask conversion, shared by knowledge and presentation.
auto orient(uint8_t connections) -> orientation;

/// Wall line glyph of a memorized terrain tile, `fallback` when the tile carries no connections.
auto remembered_wall_symbol(const memorized_terrain_tile& tile, int fallback) -> int;

/// Terrain symbol of a visible cell; auto-wall terrain draws the lines it connects to known
/// neighbours.
auto connected_wall_symbol(const map& here, const tripoint_bub_ms& p) -> int;

/// Detailed ordinary sight from the completed visibility cache, without refreshing it.
auto visible_at(const map& here, const tripoint_bub_ms& p) -> bool;
/// The same for a pass over many squares, which takes the avatar's sight once.
auto visible_at(const map& here, const tripoint_bub_ms& p, const sight& view) -> bool;

/// What the avatar knows of the ground of a square: what it sees there, else what it remembers. A
/// null id where it knows nothing.
struct known_ground {
    ter_id terrain{};
    furn_id furniture{};
};
auto known_ground_at(const map& here, const tripoint_bub_ms& p) -> known_ground;

/// Every position ordinary sight shows, found by one pass over the completed visibility caches.
auto visible_cells(const map& here) -> std::vector<tripoint_bub_ms>;
/// Which squares of each level ordinary sight shows, 1 for those it does, by z-level up from
/// -OVERMAP_DEPTH and by the index of the level's cache; a level without a visibility cache is
/// empty.
using clear_squares_t = std::vector<std::shared_ptr<const std::vector<uint8_t>>>;
struct seen_squares {
    /// `visible_cells`.
    std::vector<tripoint_bub_ms> squares = {};
    /// The grids that mark the same squares; none when the squares do not come from grids.
    std::shared_ptr<const clear_squares_t> grids = nullptr;
};
/// The same squares as a list that every caller shares until the visibility caches change.
auto shared_visible_cells(const map& here) -> std::shared_ptr<const seen_squares>;
struct sight_change {
    /// The squares only the list before holds, and those only the list after holds, both in the
    /// order of the lists.
    std::vector<tripoint_bub_ms> left = {};
    std::vector<tripoint_bub_ms> arrived = {};
};
/// What differs between two lists of the same map where it is now.
auto change_between(const map& here, const seen_squares& before, const seen_squares& after)
    -> sight_change;

/// Makes ready to look at many squares in sight from several threads at once: what they would
/// otherwise look up for the first time and keep is kept before.
auto prepare_shared_reads(const map& here) -> void;
/// Some of the squares of a pass: the numbers from `first` up to `end`, in the part `index`.
struct part {
    std::size_t index = 0;
    std::size_t first = 0;
    std::size_t end = 0;
};
struct part_options {
    std::size_t squares = 0;
    /// How many squares a part has, which the last one may lack.
    std::size_t size = 64;
    auto parts() const -> std::size_t;
};
/// Calls `each` for every part of a pass, on several threads when there are many squares and the
/// game may use them. `each` may only read the game and write what belongs to its part.
auto for_each_part(const part_options& options, const std::function<auto(part)->void>& each)
    -> void;

/// Read completed engine visibility, including exposed vehicle roofs and actor self-awareness.
auto detailed_at(const map& here, const tripoint_bub_ms& p) -> bool;
auto detailed_at(const map& here, const tripoint_bub_ms& p, const sight& view) -> bool;
auto vehicle_known(const map& here, const vehicle& veh) -> bool;

struct acquisition_counts {
    /// Actual acquisition work, including checks performed on the unchanged fast path.
    /// cache_checks counts native build calls, not work inside those calls.
    size_t cache_checks = 0;
    size_t visibility_updates = 0;
    size_t fields_checked = 0;
    size_t traps_checked = 0;
    size_t vehicle_points_checked = 0;
    size_t candidates = 0;
    size_t acquired = 0;
    size_t full_rescans = 0;
    size_t memory_writes = 0;
};

/// Native cache/knowledge producers invalidate acquisition, never acquire it.
auto invalidate_visibility(const map& here) -> void;
/// Also look at every column again, not only those whose sight changed: the seen flags were reset.
auto invalidate_all(const map& here) -> void;
auto invalidate_cell(const map& here, const tripoint_bub_ms& p) -> void;
/// Report writes to the current player's map memory to the next capture.
auto memory_changed(const avatar& who, const tripoint_abs_ms& p) -> void;
/// The squares the avatar's memory was written at since the last call, the one consumer's way to
/// learn what changed. None when that is not known: on the first call, after the memory was
/// replaced as a whole, or when more squares changed than are kept.
auto take_memory_changes() -> std::optional<std::vector<tripoint_abs_ms>>;
/// Clear/load/session replacement must not reuse the previous knowledge baseline.
auto reset() -> void;

/// Intermediate redraws of a simulation step may show transient states but never write knowledge.
/// Knowledge is acquired only at engine boundaries, so animation speed cannot change it.
class presentation_scope {
public:
    presentation_scope();
    ~presentation_scope();
    presentation_scope(const presentation_scope&) = delete;
    auto operator=(const presentation_scope&) -> presentation_scope& = delete;
};
/// True inside a presentation_scope in the headless protocol engine. Native frontends memorize what
/// their animations draw.
auto presenting() -> bool;

struct acquire_options {
    /// Rebuild the map caches first. Gameplay reads them until the next rebuild, so a boundary that
    /// follows the turn's own rebuild reads them as they are and leaves later changes to the next
    /// one.
    bool build_caches = true;
    /// Called while the GPU computes the sight, and not at all when nothing needs computing. It
    /// must not read or change what the avatar sees or remembers.
    std::function<auto()->void> while_waiting = {};
};

/// Game-thread boundary only. Complete lighting/visibility, then acquire both memory channels.
/// Never call from a renderer or a passive observation. Does nothing outside the headless protocol
/// engine.
auto acquire(const acquire_options& options = {}) -> acquisition_counts;

/// Dirty the visibility caches only when the avatar's position or vision differ from what the last
/// acquisition saw; other changes mark the caches themselves. Lets a turn reuse the refresh that
/// acquisition already paid for. Does nothing outside the headless protocol engine.
auto invalidate_stale_visibility(map& here) -> void;

/// Number of visibility cache rebuilds so far.
auto visibility_refresh_count() -> size_t;

/// Called by map::update_visibility_cache.
auto visibility_refreshed() -> void;

/// Called when the visibility cache of one z-level of any map takes new contents.
auto visibility_level_changed(int zlev) -> void;
/// Called when a map takes new visibility caches. Safe on worker threads, which build small maps.
auto visibility_levels_replaced() -> void;

} // namespace map_perception
