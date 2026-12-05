#pragma once

// Prototype: CATA_LOAD_TRACE=<file> writes one tab-separated line per scope and mark:
//   tid depth start_realtime_ns wall_ns cpu_ns name
// Scope lines go on with the thread's voluntary and involuntary context switches and minor page
// faults during the scope: waits=N preempts=N minor_faults=N.

#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>

namespace load_trace {

/// The trace file, or nullptr when CATA_LOAD_TRACE is unset.
auto out() -> FILE*;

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
    long waits0_ = 0;
    long preempts0_ = 0;
    long faults0_ = 0;
};

/// Writes an instant marker; its CPU column holds the thread's CPU time so far.
auto mark(std::string_view name) -> void;

} // namespace load_trace
