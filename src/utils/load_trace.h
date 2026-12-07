#pragma once

// Benchmark only. CATA_LOAD_TRACE=<file> writes one tab-separated line per scope and mark:
//   tid depth start_realtime_ns wall_ns cpu_ns name
// Marks have wall 0, their CPU column holds the thread's CPU time so far and their name starts with
// "MARK ".

#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>

namespace load_trace {

/// The trace file, or nullptr when CATA_LOAD_TRACE is unset.
auto out() -> FILE*;

/// The kernel id of the calling thread.
auto tid() -> int;

/// Writes the wall and CPU time of its lifetime on the calling thread when it ends.
class scope {
public:
    explicit scope(std::string_view name);
    ~scope();
    scope(const scope&) = delete;
    auto operator=(const scope&) -> scope& = delete;

private:
    std::string name_;
    int64_t real0_ = 0;
    int64_t mono0_ = 0;
    int64_t cpu0_ = 0;
};

/// Writes an instant marker on the calling thread.
auto mark(std::string_view name) -> void;

/// With CATA_LOAD_TRACE and CATA_LOAD_EXIT set, writes the line
/// `<tid>\t0\t<realtime_ns>\t0\t0\tREADY`, flushes the trace and ends the process.
auto ready() -> void;

} // namespace load_trace
