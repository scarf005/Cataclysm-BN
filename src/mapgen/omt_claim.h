#pragma once

#include "coordinates.h"
#include "thread_pool.h"

#include <condition_variable>
#include <mutex>
#include <set>
#include <utility>

class mapbuffer;

/// The right of one thread to make a square. A lazy worker and the game thread can want the same
/// one at the same time, and its monsters, notes and people would come twice.
///
/// A worker never waits for it. The game thread can wait for a worker's job while it makes the
/// square of that job, for example when a Lua function of mapgen drains the lazy loads.
class omt_claim {
public:
    explicit omt_claim(const mapbuffer& buffer, const tripoint_abs_omt& pos): key_(&buffer, pos) {
        auto lock = std::unique_lock(mutex_);
        is_reentry_ = mine_.contains(key_);
        if (is_reentry_) { return; }
        if (!is_pool_worker_thread()) {
            is_free_.wait(lock, [&] { return !claimed_.contains(key_); });
        }
        is_owner_ = claimed_.insert(key_).second;
        if (is_owner_) { mine_.insert(key_); }
    }
    omt_claim(const omt_claim&) = delete;
    auto operator=(const omt_claim&) -> omt_claim& = delete;
    ~omt_claim() {
        if (!is_owner_) { return; }
        mine_.erase(key_);
        const auto lock = std::scoped_lock(mutex_);
        claimed_.erase(key_);
        is_free_.notify_all();
    }

    [[nodiscard]] auto is_owner() const -> bool { return is_owner_; }
    /// Whether this thread is making the square already, further up its stack. The inner caller gets
    /// nothing done: it sees a map without that square.
    [[nodiscard]] auto is_reentry() const -> bool { return is_reentry_; }

private:
    using key = std::pair<const mapbuffer*, tripoint_abs_omt>;

    inline static auto mutex_ = std::mutex{};
    inline static auto is_free_ = std::condition_variable{};
    inline static auto claimed_ = std::set<key>{};
    inline static thread_local auto mine_ = std::set<key>{};

    key key_;
    bool is_owner_ = false;
    bool is_reentry_ = false;
};
