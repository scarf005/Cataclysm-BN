// Standalone parser benchmark: yyjson, simdjson (default kernel) and simdjson (generic "fallback"
// kernel). Parses every *.json file under the given directories and walks the whole document.
#include "simdjson.h"
#include "yyjson.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

/// Number of values of each kind found while walking a document.
struct walk_counts {
    std::uint64_t objects = 0;
    std::uint64_t arrays = 0;
    std::uint64_t keys = 0;
    std::uint64_t strings = 0;
    std::uint64_t numbers = 0;
    std::uint64_t bools = 0;
    std::uint64_t nulls = 0;
    auto operator<=>(const walk_counts&) const = default;
};

/// Keeps the compiler from dropping the string and number reads.
volatile std::uint64_t sink = 0;

auto print_counts(const walk_counts& c) -> void {
    std::printf(
        "  objects=%llu arrays=%llu keys=%llu strings=%llu numbers=%llu bools=%llu nulls=%llu\n",
        static_cast<unsigned long long>(c.objects), static_cast<unsigned long long>(c.arrays),
        static_cast<unsigned long long>(c.keys), static_cast<unsigned long long>(c.strings),
        static_cast<unsigned long long>(c.numbers), static_cast<unsigned long long>(c.bools),
        static_cast<unsigned long long>(c.nulls));
}

auto yy_walk(yyjson_val* v, walk_counts& c) -> void {
    switch (yyjson_get_type(v)) {
        case YYJSON_TYPE_OBJ: {
            ++c.objects;
            auto iter = yyjson_obj_iter_with(v);
            while (auto* key = yyjson_obj_iter_next(&iter)) {
                ++c.keys;
                sink = sink + yyjson_get_len(key);
                yy_walk(yyjson_obj_iter_get_val(key), c);
            }
            break;
        }
        case YYJSON_TYPE_ARR: {
            ++c.arrays;
            auto iter = yyjson_arr_iter_with(v);
            while (auto* element = yyjson_arr_iter_next(&iter)) { yy_walk(element, c); }
            break;
        }
        case YYJSON_TYPE_STR:
            ++c.strings;
            sink = sink + yyjson_get_len(v);
            break;
        case YYJSON_TYPE_NUM:
            ++c.numbers;
            sink = sink + static_cast<std::uint64_t>(yyjson_get_num(v));
            break;
        case YYJSON_TYPE_BOOL:
            ++c.bools;
            break;
        case YYJSON_TYPE_NULL:
            ++c.nulls;
            break;
        default:
            break;
    }
}

auto sj_walk(const simdjson::dom::element& e, walk_counts& c) -> void {
    using simdjson::dom::element_type;
    switch (e.type()) {
        case element_type::OBJECT: {
            ++c.objects;
            // Keep the object in a local: iterating a temporary result dangles before C++23.
            const auto object = e.get_object().value();
            for (const auto field : object) {
                ++c.keys;
                sink = sink + field.key.size();
                sj_walk(field.value, c);
            }
            break;
        }
        case element_type::ARRAY: {
            ++c.arrays;
            const auto array = e.get_array().value();
            for (const auto element : array) { sj_walk(element, c); }
            break;
        }
        case element_type::STRING:
            ++c.strings;
            sink = sink + e.get_string().value().size();
            break;
        case element_type::INT64:
            ++c.numbers;
            sink = sink + static_cast<std::uint64_t>(e.get_int64().value());
            break;
        case element_type::UINT64:
            ++c.numbers;
            sink = sink + e.get_uint64().value();
            break;
        case element_type::DOUBLE:
            ++c.numbers;
            sink = sink + static_cast<std::uint64_t>(e.get_double().value());
            break;
        case element_type::BOOL:
            ++c.bools;
            break;
        case element_type::NULL_VALUE:
            ++c.nulls;
            break;
        default:
            ++c.numbers; // big integers
            break;
    }
}

/// Parses and walks the file with the given index; returns false when the parse fails.
using parse_fn = std::function<auto(std::size_t, walk_counts&)->bool>;

struct run_result {
    walk_counts counts;
    std::size_t failures = 0;
    double ms = 0;
};

auto run_all(std::size_t file_count, const parse_fn& parse, run_result& r) -> void {
    r.counts = {};
    r.failures = 0;
    for (auto i = std::size_t{}; i < file_count; ++i) {
        if (!parse(i, r.counts)) { ++r.failures; }
    }
}

/// Median of 5 rounds; each round is the best of 5 repeats over the whole file set.
auto measure(std::size_t file_count, const parse_fn& parse) -> run_result {
    auto result = run_result{};
    auto rounds = std::vector<double>{};
    for (auto round = 0; round < 5; ++round) {
        auto best = 1e300;
        for (auto repeat = 0; repeat < 5; ++repeat) {
            const auto start = std::chrono::steady_clock::now();
            run_all(file_count, parse, result);
            const auto stop = std::chrono::steady_clock::now();
            best = std::min(best, std::chrono::duration<double, std::milli>(stop - start).count());
        }
        rounds.push_back(best);
    }
    std::ranges::sort(rounds);
    result.ms = rounds[2];
    return result;
}

auto load_files(const std::vector<std::string>& dirs) -> std::vector<std::string> {
    auto paths = std::vector<fs::path>{};
    for (const auto& dir : dirs) {
        if (!fs::is_directory(dir)) { continue; }
        for (const auto& entry : fs::recursive_directory_iterator(dir)) {
            if (entry.is_regular_file() && entry.path().extension() == ".json") {
                paths.push_back(entry.path());
            }
        }
    }
    std::ranges::sort(paths);
    auto files = std::vector<std::string>{};
    for (const auto& path : paths) {
        auto in = std::ifstream(path, std::ios::binary);
        files.emplace_back(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }
    return files;
}

} // namespace

auto main(int argc, char** argv) -> int {
    const auto dirs = std::vector<std::string>(argv + 1, argv + argc);
    if (dirs.empty()) {
        std::fprintf(stderr, "usage: %s <dir>...\n", argv[0]);
        return 2;
    }
    const auto files = load_files(dirs);
    auto bytes = std::size_t{};
    for (const auto& f : files) { bytes += f.size(); }
    std::printf("files=%zu bytes=%zu\n", files.size(), bytes);
    if (files.empty()) { return 2; }

    // simdjson needs padded input; the copies are made once, outside the timed region.
    auto padded = std::vector<simdjson::padded_string>{};
    for (const auto& f : files) { padded.emplace_back(f); }

    auto failed = false;
    auto reference = std::optional<walk_counts>{};
    const auto report = [&](const char* name, const std::string& kernel, const run_result& r) {
        std::printf("%s\n  kernel=%s\n", name, kernel.c_str());
        print_counts(r.counts);
        std::printf("  parse_failures=%zu\n  time_ms=%.3f\n", r.failures, r.ms);
        if (r.failures != 0) { failed = true; }
        if (!reference) {
            reference = r.counts;
        } else if (*reference != r.counts) {
            std::printf("  COUNTS DIFFER from the first variant\n");
            failed = true;
        }
        std::fflush(stdout);
    };

    const auto yy_parse = [&](std::size_t i, walk_counts& c) {
        auto* doc = yyjson_read(files[i].data(), files[i].size(), 0);
        if (doc == nullptr) { return false; }
        yy_walk(yyjson_doc_get_root(doc), c);
        yyjson_doc_free(doc);
        return true;
    };
    report("yyjson", "n/a", measure(files.size(), yy_parse));

    const auto run_simdjson = [&](const char* name) {
        const auto kernel = std::string(simdjson::get_active_implementation()->name());
        auto parser = simdjson::dom::parser{};
        const auto parse = [&](std::size_t i, walk_counts& c) {
            auto doc = parser.parse(padded[i]);
            if (doc.error()) { return false; }
            sj_walk(doc.value(), c);
            return true;
        };
        report(name, kernel, measure(files.size(), parse));
    };
    run_simdjson("simdjson");

    auto fallback = static_cast<const simdjson::implementation*>(nullptr);
    std::printf("simdjson kernels in this build:");
    for (const auto* impl : simdjson::get_available_implementations()) {
        std::printf(" %s%s", impl->name().c_str(),
                    impl->supported_by_runtime_system() ? "" : "(unsupported-here)");
        if (impl->name() == "fallback") { fallback = impl; }
    }
    std::printf("\n");
    if (fallback == nullptr) {
        std::printf("simdjson-fallback\n  no kernel named fallback in this build, skipped\n");
    } else {
        simdjson::get_active_implementation() = fallback;
        run_simdjson("simdjson-fallback");
    }
    return failed ? 1 : 0;
}
