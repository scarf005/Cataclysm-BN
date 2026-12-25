#pragma once

#include <memory>
#include <set>

/// Map generation also adds missions, faction members and zones, which are kept outside of the
/// maps. Take this before the maps of a new game are made, and a start that drops them can put back
/// what the world had before.
class start_rollback {
public:
    start_rollback();
    ~start_rollback();
    start_rollback(const start_rollback&) = delete;
    auto operator=(const start_rollback&) -> start_rollback& = delete;

    /// Only after the overmaps are gone, because their NPCs point to the factions.
    auto restore() const -> void;

private:
    struct before;
    std::unique_ptr<const before> state;
};

/// Forget all missions except these.
auto keep_only_missions(const std::set<int>& ids) -> void;
