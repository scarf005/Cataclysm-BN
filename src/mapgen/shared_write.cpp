#include "shared_write.h"

namespace {
thread_local auto in_worker_mapgen = false;
} // namespace

worker_mapgen_scope::worker_mapgen_scope(const bool is_worker): previous_(in_worker_mapgen) {
    in_worker_mapgen = previous_ || is_worker;
}

worker_mapgen_scope::~worker_mapgen_scope() { in_worker_mapgen = previous_; }

auto is_worker_mapgen() -> bool { return in_worker_mapgen; }

auto require_game_thread(const char* const write) -> void {
    if (in_worker_mapgen) { throw needs_game_thread{write}; }
}
