#include "load_trace.h"

#include <cstdlib>
#include <ctime>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>

namespace load_trace {
namespace {

auto clock_ns(const clockid_t id) -> int64_t {
    auto ts = timespec{};
    clock_gettime(id, &ts);
    return static_cast<int64_t>(ts.tv_sec) * 1'000'000'000 + ts.tv_nsec;
}

auto tid() -> int {
    thread_local const auto id = static_cast<int>(syscall(SYS_gettid));
    return id;
}

auto thread_usage() -> rusage {
    auto usage = rusage{};
    getrusage(RUSAGE_THREAD, &usage);
    return usage;
}

/// Open scopes on the calling thread.
thread_local auto depth = 0;

} // namespace

auto out() -> FILE* {
    static auto* const file = [] {
        const auto* const path = std::getenv("CATA_LOAD_TRACE");
        return path == nullptr ? nullptr : std::fopen(path, "w");
    }();
    return file;
}

scope::scope(const std::string_view name) {
    if (out() == nullptr) { return; }
    name_ = name;
    ++depth;
    real0_ = clock_ns(CLOCK_REALTIME);
    cpu0_ = clock_ns(CLOCK_THREAD_CPUTIME_ID);
    const auto usage = thread_usage();
    waits0_ = usage.ru_nvcsw;
    preempts0_ = usage.ru_nivcsw;
    faults0_ = usage.ru_minflt;
    mono0_ = clock_ns(CLOCK_MONOTONIC);
}

scope::~scope() {
    if (out() == nullptr) { return; }
    const auto wall = clock_ns(CLOCK_MONOTONIC) - mono0_;
    const auto cpu = clock_ns(CLOCK_THREAD_CPUTIME_ID) - cpu0_;
    const auto usage = thread_usage();
    --depth;
    std::fprintf(
        out(), "%d\t%d\t%lld\t%lld\t%lld\t%s\twaits=%ld\tpreempts=%ld\tminor_faults=%ld\n", tid(),
        depth, static_cast<long long>(real0_), static_cast<long long>(wall),
        static_cast<long long>(cpu), name_.c_str(), usage.ru_nvcsw - waits0_,
        usage.ru_nivcsw - preempts0_, usage.ru_minflt - faults0_);
}

auto mark(const std::string_view name) -> void {
    if (out() == nullptr) { return; }
    std::fprintf(
        out(), "%d\t%d\t%lld\t0\t%lld\tMARK %.*s\n", tid(), depth,
        static_cast<long long>(clock_ns(CLOCK_REALTIME)),
        static_cast<long long>(clock_ns(CLOCK_THREAD_CPUTIME_ID)), static_cast<int>(name.size()),
        name.data());
}

} // namespace load_trace
