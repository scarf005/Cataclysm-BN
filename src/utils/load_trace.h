#pragma once

// Benchmark only. CATA_LOAD_TRACE=<file> writes one tab-separated line per scope and mark:
//   tid depth start_realtime_ns wall_ns cpu_ns name
// Marks have wall 0, their CPU column holds the thread's CPU time so far and their name starts with
// "MARK ". dump_accs() writes one line per accumulator: ACC count wall_ns name.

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

/// Adds the wall time of its lifetime to the accumulator `key`, written by dump_accs().
class acc {
public:
    explicit acc(std::string_view key);
    ~acc();
    acc(const acc&) = delete;
    auto operator=(const acc&) -> acc& = delete;

private:
    std::string key_;
    int64_t mono0_ = 0;
};

/// Writes an instant marker on the calling thread.
auto mark(std::string_view name) -> void;

/// Writes and clears the accumulators, then flushes the trace file.
auto dump_accs() -> void;

/// CATA_LOAD_SAMPLE=<file>: samples the stack of the calling thread every CATA_LOAD_SAMPLE_US
/// (default 250) microseconds of its CPU time into memory, until dump_samples().
auto start_sampling() -> void;

/// Writes the samples to the CATA_LOAD_SAMPLE file, one line per sample: realtime_ns and the return
/// addresses, innermost first. Writes the memory map of the process to <file>.maps.
auto dump_samples() -> void;

} // namespace load_trace
