#include "catch/catch.hpp"
#include "filesystem.h"
#include "json.h"
#include "utils/memory_stream.h"

#include <linux/perf_event.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstdio>
#include <string>
#include <vector>

namespace {

/// User-space instructions of this thread only, so worker threads and waits do not add noise.
auto instructions_counter() -> int {
    auto attr = perf_event_attr{};
    attr.type = PERF_TYPE_HARDWARE;
    attr.size = sizeof(attr);
    attr.config = PERF_COUNT_HW_INSTRUCTIONS;
    attr.exclude_kernel = 1;
    attr.exclude_hv = 1;
    return static_cast<int>(syscall(SYS_perf_event_open, &attr, 0, -1, -1, 0));
}

/// 0 when the counter is missing, e.g. under valgrind.
auto read_counter(const int fd) -> std::uint64_t {
    auto value = std::uint64_t{0};
    return fd >= 0 && read(fd, &value, sizeof(value)) == sizeof(value) ? value : 0;
}

/// Parses each file once. Out of line, so that callgrind can collect only this function.
[[gnu::noinline]] auto parse_all(const std::vector<std::string>& files) -> void {
    for (const auto& f : files) {
        auto stream = memory_istream(f);
        auto jsin = JsonIn(stream);
        jsin.skip_value();
    }
}

/// Contents of every .json and .jsonc file under `dir`, sorted by path.
auto data_files(const std::string& dir) -> std::vector<std::string> {
    auto paths = get_files_from_path(".json", dir, true);
    std::ranges::sort(paths);
    auto out = std::vector<std::string>{};
    for (const auto& path : paths) {
        if (path.ends_with(".json") || path.ends_with(".jsonc")) {
            out.push_back(read_entire_file(path));
        }
    }
    return out;
}

} // namespace

/// Parses every file of the data sets in BENCH_JSONC_SETS ("name=dir,name=dir") 3 times through
/// memory_istream, as the game does, and prints the fewest instructions and the fastest time per set.
TEST_CASE("jsonc_parse_bench", "[.]") {
    const auto* sets = std::getenv("BENCH_JSONC_SETS");
    REQUIRE(sets != nullptr);
    const auto fd = instructions_counter();
    auto spec = std::string(sets);
    for (auto start = size_t{0}; start < spec.size();) {
        const auto end = std::min(spec.find(',', start), spec.size());
        const auto item = spec.substr(start, end - start);
        start = end + 1;
        const auto eq = item.find('=');
        const auto files = data_files(item.substr(eq + 1));
        auto bytes = size_t{0};
        for (const auto& f : files) {
            bytes += f.size();
        }
        auto best_instructions = UINT64_MAX;
        auto best_ns = INT64_MAX;
        for (auto round = 0; round < 3; ++round) {
            const auto t0 = std::chrono::steady_clock::now();
            const auto i0 = read_counter(fd);
            parse_all(files);
            const auto i1 = read_counter(fd);
            const auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count();
            best_instructions = std::min(best_instructions, i1 - i0);
            best_ns = std::min<int64_t>(best_ns, ns);
        }
        std::printf("BENCH set=%s files=%zu bytes=%zu instructions=%llu ns=%lld\n", item.substr(0, eq).c_str(),
                    files.size(), bytes, static_cast<unsigned long long>(best_instructions),
                    static_cast<long long>(best_ns));
    }
    if (fd >= 0) {
        close(fd);
    }
}
