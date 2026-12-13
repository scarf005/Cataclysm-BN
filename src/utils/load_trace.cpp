#include "utils/load_trace.h"

#include <cstdlib>
#include <ctime>

// The trace uses Linux thread ids and clocks. Other platforms write no trace.
#if defined(__linux__)
#    include <sys/syscall.h>
#    include <unistd.h>

namespace load_trace {
namespace {

auto clock_ns(const clockid_t id) -> int64_t {
    auto ts = timespec{};
    clock_gettime(id, &ts);
    return static_cast<int64_t>(ts.tv_sec) * 1'000'000'000 + ts.tv_nsec;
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

auto tid() -> int {
    thread_local const auto id = static_cast<int>(syscall(SYS_gettid));
    return id;
}

scope::scope(const std::string_view name) {
    if (out() == nullptr) { return; }
    name_ = name;
    ++depth;
    real0_ = clock_ns(CLOCK_REALTIME);
    cpu0_ = clock_ns(CLOCK_THREAD_CPUTIME_ID);
    mono0_ = clock_ns(CLOCK_MONOTONIC);
}

scope::~scope() {
    if (out() == nullptr) { return; }
    const auto wall = clock_ns(CLOCK_MONOTONIC) - mono0_;
    const auto cpu = clock_ns(CLOCK_THREAD_CPUTIME_ID) - cpu0_;
    --depth;
    std::fprintf(
        out(), "%d\t%d\t%lld\t%lld\t%lld\t%s\n", tid(), depth, static_cast<long long>(real0_),
        static_cast<long long>(wall), static_cast<long long>(cpu), name_.c_str());
}

auto mark(const std::string_view name) -> void {
    if (out() == nullptr) { return; }
    std::fprintf(
        out(), "%d\t%d\t%lld\t0\t%lld\tMARK %.*s\n", tid(), depth,
        static_cast<long long>(clock_ns(CLOCK_REALTIME)),
        static_cast<long long>(clock_ns(CLOCK_THREAD_CPUTIME_ID)), static_cast<int>(name.size()),
        name.data());
}

auto ready() -> void {
    if (out() == nullptr || std::getenv("CATA_LOAD_EXIT") == nullptr) { return; }
    std::fprintf(out(), "%d\t0\t%lld\t0\t0\tREADY\n", tid(),
                 static_cast<long long>(clock_ns(CLOCK_REALTIME)));
    std::fflush(out());
    _exit(0);
}

} // namespace load_trace

#else

namespace load_trace {

auto out() -> FILE* { return nullptr; }
auto tid() -> int { return 0; }
scope::scope(const std::string_view /*name*/) {}
scope::~scope() = default;
auto mark(const std::string_view /*name*/) -> void {}
auto ready() -> void {}

} // namespace load_trace

#endif
