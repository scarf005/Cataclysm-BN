#include "load_trace.h"

#include <cstdlib>
#include <ctime>
#include <map>
#include <mutex>
#include <sys/syscall.h>
#include <unistd.h>

namespace load_trace {
namespace {

auto clock_ns(const clockid_t id) -> int64_t {
    auto ts = timespec{};
    clock_gettime(id, &ts);
    return static_cast<int64_t>(ts.tv_sec) * 1'000'000'000 + ts.tv_nsec;
}

/// Open scopes on the calling thread.
thread_local auto depth = 0;

struct acc_entry {
    int64_t count = 0;
    int64_t wall = 0;
};

auto acc_mutex = std::mutex{};
auto accs = std::map<std::string, acc_entry>{};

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

acc::acc(const std::string_view key) {
    if (out() == nullptr) { return; }
    key_ = key;
    mono0_ = clock_ns(CLOCK_MONOTONIC);
}

acc::~acc() {
    if (out() == nullptr) { return; }
    const auto wall = clock_ns(CLOCK_MONOTONIC) - mono0_;
    const auto lock = std::scoped_lock(acc_mutex);
    auto& entry = accs[key_];
    ++entry.count;
    entry.wall += wall;
}

auto mark(const std::string_view name) -> void {
    if (out() == nullptr) { return; }
    std::fprintf(
        out(), "%d\t%d\t%lld\t0\t%lld\tMARK %.*s\n", tid(), depth,
        static_cast<long long>(clock_ns(CLOCK_REALTIME)),
        static_cast<long long>(clock_ns(CLOCK_THREAD_CPUTIME_ID)), static_cast<int>(name.size()),
        name.data());
}

auto dump_accs() -> void {
    if (out() == nullptr) { return; }
    const auto lock = std::scoped_lock(acc_mutex);
    for (const auto& [key, entry] : accs) {
        std::fprintf(out(), "ACC\t%lld\t%lld\t%s\n", static_cast<long long>(entry.count),
                     static_cast<long long>(entry.wall), key.c_str());
    }
    accs.clear();
    std::fflush(out());
}

} // namespace load_trace
