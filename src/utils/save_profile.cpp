#include "utils/save_profile.h"

#include <chrono>

namespace save_profile {

auto now_ns() -> int64_t {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

auto kind_of(std::string_view path) -> kind {
    const auto slash = path.find_last_of('/');
    const auto base = slash == std::string_view::npos ? path : path.substr(slash + 1);
    if (base.starts_with("o.")) { return kind::overmap; }
    if (base.starts_with(".seen.")) { return kind::overmap_view; }
    if (base.ends_with(".map")) { return kind::submap; }
    if (base.ends_with(".mmr")) { return kind::map_memory; }
    return kind::other;
}

auto add_phase(const char* name, int64_t ns) -> void {
    const auto i = phase_count.fetch_add(1);
    if (i < static_cast<int>(phases.size())) { phases[i] = {.name = name, .ns = ns}; }
}

auto reset() -> void {
    for (auto& k : kinds) {
        k.writes = 0;
        k.serialize_ns = 0;
        k.compress_ns = 0;
        k.raw_bytes = 0;
        k.stored_bytes = 0;
    }
    for (auto* db : {&map_db, &player_db}) {
        db->lock_wait_ns = 0;
        db->insert_ns = 0;
        db->commit_ns = 0;
    }
    phase_count = 0;
}

} // namespace save_profile
