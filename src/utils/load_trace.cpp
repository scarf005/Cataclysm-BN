#include "load_trace.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <csignal>
#include <cstdlib>
#include <ctime>
#include <execinfo.h>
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

struct sample {
    int64_t realtime_ns = 0;
    int depth = 0;
    void* pc[128] = {};
};

constexpr auto sample_cap = size_t{40000};
auto samples = std::atomic<sample*>{nullptr};
auto sample_count = std::atomic<size_t>{0};
auto sample_timer = timer_t{};

auto on_sigprof(const int /*sig*/) -> void {
    const auto i = sample_count.fetch_add(1);
    if (i >= sample_cap) { return; }
    auto& s = samples.load()[i];
    s.realtime_ns = clock_ns(CLOCK_REALTIME);
    s.depth = backtrace(s.pc, static_cast<int>(std::size(s.pc)));
}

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

auto start_sampling() -> void {
    if (std::getenv("CATA_LOAD_SAMPLE") == nullptr) { return; }
    const auto* const us = std::getenv("CATA_LOAD_SAMPLE_US");
    const auto interval_ns = (us == nullptr ? 250 : std::max(1, std::atoi(us))) * 1000L;
    // The first backtrace() loads the unwinder, which must not happen in the signal handler.
    void* prime[4];
    backtrace(prime, static_cast<int>(std::size(prime)));
    samples = new sample[sample_cap];
    struct sigaction sa = {};
    sa.sa_handler = on_sigprof;
    sa.sa_flags = SA_RESTART;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGPROF, &sa, nullptr);
    auto sev = sigevent{};
    sev.sigev_notify = SIGEV_THREAD_ID;
    sev.sigev_signo = SIGPROF;
    sev._sigev_un._tid = tid();
    timer_create(CLOCK_THREAD_CPUTIME_ID, &sev, &sample_timer);
    auto its = itimerspec{};
    its.it_interval.tv_nsec = interval_ns;
    its.it_value.tv_nsec = interval_ns;
    timer_settime(sample_timer, 0, &its, nullptr);
}

auto dump_samples() -> void {
    const auto* const path = std::getenv("CATA_LOAD_SAMPLE");
    if (path == nullptr || samples.load() == nullptr) { return; }
    timer_delete(sample_timer);
    std::signal(SIGPROF, SIG_IGN);
    if (auto* const f = std::fopen(path, "w")) {
        const auto n = std::min(sample_count.load(), sample_cap);
        for (auto i = size_t{0}; i < n; ++i) {
            const auto& s = samples.load()[i];
            std::fprintf(f, "%lld", static_cast<long long>(s.realtime_ns));
            for (auto k = 0; k < s.depth; ++k) { std::fprintf(f, " %p", s.pc[k]); }
            std::fputc('\n', f);
        }
        std::fclose(f);
    }
    // The memory map, so that addresses can be symbolized offline.
    auto* const in = std::fopen("/proc/self/maps", "r");
    auto* const maps = std::fopen((std::string(path) + ".maps").c_str(), "w");
    auto line = std::array<char, 4096>{};
    while (in != nullptr && maps != nullptr
           && std::fgets(line.data(), static_cast<int>(line.size()), in) != nullptr) {
        std::fputs(line.data(), maps);
    }
    if (in != nullptr) { std::fclose(in); }
    if (maps != nullptr) { std::fclose(maps); }
}

} // namespace load_trace
