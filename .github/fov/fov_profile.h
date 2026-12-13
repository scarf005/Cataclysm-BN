#pragma once

#include <chrono>

namespace fov_probe {
using clock = std::chrono::steady_clock;
struct counters {
    clock::duration seen{};
    clock::duration cast{};
    clock::duration fill{};
    clock::duration flat{};
    int calls = 0;
    int layers = 0;
};
inline thread_local counters times;
struct timer {
    clock::duration& dest;
    clock::time_point start = clock::now();
    ~timer() { dest += clock::now() - start; }
};
} // namespace fov_probe
