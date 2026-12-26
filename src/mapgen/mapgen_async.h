#pragma once

#include "calendar.h"
#include "coordinates.h"
#include "type_id.h"

#include <memory>
#include <string>
#include <vector>

class submap;

namespace cata {
struct lua_state;
} // namespace cata

/**
 * Deferred Lua mapgen post-process hook.
 *
 * When mapgen_constructor::generate() runs on a worker thread, the Lua
 * on_mapgen_postprocess hook cannot execute in place (Lua is not
 * thread-safe).  Instead, the hook parameters are pushed here and
 * drained on the main thread after worker mapgen completes.
 *
 * The submaps are already in the mapbuffer when the hook runs, so the main
 * thread binds a mapgen constructor to those resident submaps to give the hook
 * the same mapgen surface it would have received on the main thread.
 */
struct deferred_mapgen_hook {
    dimension_id dim;
    tripoint_abs_omt omt_pos;
    time_point when;
};

/// A map extra on a square that a map job made. exp-server hears of it, and it gets its note, only
/// when the main thread takes the square. A square that is given up leaves neither.
struct deferred_autonote {
    dimension_id dim;
    tripoint_abs_omt omt_pos;
    std::string extra_id; // raw string backing a string_id<map_extra>
};

/// A zone that mapgen adds. The zone manager belongs to the main thread.
struct deferred_zone {
    std::string name;
    zone_type_id type;
    faction_id fac;
    bool invert = false;
    bool enabled = true;
    tripoint_abs_ms start;
    tripoint_abs_ms end;
};

/// What one map job leaves for the main thread. The jobs end in any order, so each keeps its own
/// and the main thread takes them in the order of the places.
struct mapgen_outbox {
    std::vector<deferred_mapgen_hook> hooks;
    std::vector<deferred_autonote> autonotes;
    std::vector<deferred_zone> zones;
    /// Squares that the job gave up. Only the main thread may destroy what lies on them.
    std::vector<std::shared_ptr<submap>> given_up;
};

/// While it lives, what mapgen defers on this thread goes to the outbox and not to the queues.
class mapgen_outbox_scope {
public:
    explicit mapgen_outbox_scope(mapgen_outbox& outbox);
    mapgen_outbox_scope(const mapgen_outbox_scope&) = delete;
    auto operator=(const mapgen_outbox_scope&) -> mapgen_outbox_scope& = delete;
    ~mapgen_outbox_scope();

private:
    mapgen_outbox* outer_;
};

/// The outbox of this thread, or null without a scope.
auto current_mapgen_outbox() -> mapgen_outbox*;

/// Drops what the job of this thread has left so far, because the main thread makes its square
/// anew.
auto give_up_mapgen_job(std::vector<std::unique_ptr<submap>> squares) -> void;

/// Puts what a job left into the queues.
auto queue_mapgen_outbox(mapgen_outbox outbox) -> void;

/** Push a hook entry from a worker thread (thread-safe).
 *  No-op if no on_mapgen_postprocess hooks are registered — avoids queuing
 *  deferred entries that will be discarded anyway. */
void push_deferred_mapgen_hook(deferred_mapgen_hook h);

/**
 * Update the cached flag used by push_deferred_mapgen_hook() to decide
 * whether any on_mapgen_postprocess hooks are registered.
 *
 * Must be called on the main thread after all mod scripts have finished
 * loading (i.e. after init::load_main_lua_scripts).  Thread-safe write via
 * std::atomic — no Android fallback needed (plain bool, not atomic_ref).
 */
void refresh_mapgen_postprocess_hook_presence(cata::lua_state& state);

/**
 * Drain all deferred hooks and run each one on the main thread.
 *
 * For each entry, binds a mapgen constructor to the mapbuffer-owned submaps and
 * calls run_on_mapgen_postprocess_hooks(). Modifications from the hook land
 * directly on those submap objects.
 *
 * Must be called on the main thread only (Lua is not thread-safe).
 * Called by map::shift() and the submap load manager after worker mapgen completes.
 */
void run_deferred_mapgen_hooks();

/// The kind of map work that a seed is for. mapgen_rng_seed() takes it for a tile.
enum class mapgen_rng_use : int {
    /// The map of the tile, and the pick of who makes it.
    generate = 2,
    /// The Lua postprocess hooks of the tile, run at once or from the queue.
    hooks,
};

/// Input of mapgen_rng_seed().
struct mapgen_rng_seed_options {
    dimension_id dim;
    tripoint_abs_omt omt;
    mapgen_rng_use use;
};

/// A seed for map work at one overmap tile, from the world seed, the map rerolls, the place of the
/// tile and the kind of work. The map of a tile then does not depend on the thread, on the time of
/// the work, or on the client: tiles makes the edge of the loaded area while it draws.
auto mapgen_rng_seed(const mapgen_rng_seed_options& opts) -> unsigned int;

/// Put the extra on the overmap. When exp-server accepts it, mark its kind as discovered and leave
/// a note if the player wants one. Main thread only.
auto record_extra(const deferred_autonote& entry) -> void;

/// Leave an extra for the main thread. Any thread may call it.
void push_deferred_autonote(deferred_autonote entry);

/// Record all extras that wait. Without an open world, or for a dimension that is gone, they are
/// dropped. Called after map jobs, and before a save or a change of the world. Main thread only.
void run_deferred_autonotes();

/// Give the world all that waits: the extras, then the hooks, which see them as they do for a
/// square made on this thread, then the zones. Main thread only.
auto publish_deferred_mapgen() -> void;
