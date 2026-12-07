#pragma once

// Benchmark only. Do not merge. Time and byte counters for each part of game::save().

#include <array>
#include <atomic>
#include <cstdint>
#include <string_view>

namespace save_profile {

enum class kind : int { overmap, overmap_view, submap, map_memory, other, count };

struct kind_counters {
    std::atomic<int64_t> writes{0};
    std::atomic<int64_t> serialize_ns{0};
    std::atomic<int64_t> compress_ns{0};
    std::atomic<int64_t> raw_bytes{0};
    std::atomic<int64_t> stored_bytes{0};
};

struct db_counters {
    std::atomic<int64_t> lock_wait_ns{0};
    std::atomic<int64_t> insert_ns{0};
    std::atomic<int64_t> commit_ns{0};
};

inline std::array<kind_counters, static_cast<int>(kind::count)> kinds;
inline db_counters map_db;
inline db_counters player_db;

/// Steady clock time in nanoseconds.
auto now_ns() -> int64_t;
/// Sorts a save file path into a counter group.
auto kind_of(std::string_view path) -> kind;

/// Wall time of one game::save() step, in call order. Worker threads add the mapbuffer steps.
struct phase {
    const char* name;
    int64_t ns;
};
inline std::array<phase, 32> phases;
inline auto phase_count = std::atomic<int>{0};

/// Records one phase. Phases past the 32nd are dropped.
auto add_phase(const char* name, int64_t ns) -> void;
/// Sets every counter to zero and drops the phases.
auto reset() -> void;

/// Adds the wall time of the enclosing scope as one phase.
struct scoped_phase {
    const char* name;
    int64_t start = now_ns();
    ~scoped_phase() { add_phase(name, now_ns() - start); }
};

} // namespace save_profile
