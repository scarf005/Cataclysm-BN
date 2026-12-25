#pragma once

/// Thrown by a worker that makes a square and reaches a write to what the whole game shares:
/// people, missions, factions, the liquid of a tank, the types of artifacts. The worker keeps
/// nothing of the square, and the game thread makes it. Not a std::exception, so that the reading
/// of an answer does not take it for a wrong answer.
struct needs_game_thread {
    const char* write;
};

/// Marks the thread that holds it as one that makes a square for a worker.
class worker_mapgen_scope {
public:
    explicit worker_mapgen_scope(bool is_worker);
    worker_mapgen_scope(const worker_mapgen_scope&) = delete;
    auto operator=(const worker_mapgen_scope&) -> worker_mapgen_scope& = delete;
    ~worker_mapgen_scope();

private:
    bool previous_;
};

[[nodiscard]] auto is_worker_mapgen() -> bool;

/// Call before such a write, and before anything that it changes.
auto require_game_thread(const char* write) -> void;
