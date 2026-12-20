#include "catch/catch.hpp"
#include "engine_client/engine_client_contract.h"
#include "engine_client/engine_client_json_writer.h"

#include <cstdint>
#include <limits>
#include <nlohmann/json.hpp>
#include <ranges>
#include <string>
#include <vector>

namespace {
using engine_client::json_writer;
using engine_client::to_wire;

template <typename Value> auto written(const Value& value) -> std::string {
    auto out = json_writer{};
    out.value(value);
    return out.take();
}
/// Whether the writer gives `text` the bytes the library gives it.
auto as_library(const std::string& text) -> bool { return written(text) == to_wire(text); }
} // namespace

TEST_CASE("text is written as the JSON library writes it", "[engine_client_json_writer]") {
    // Every lead byte with every next byte, whole and cut off, between plain letters.
    auto differs = std::vector<std::string>{};
    const auto tails = std::vector<std::string>{"", "\x80", "\xBF\xBF", "\x80\x80\x80", "\"\\\n"};
    for (const auto first : std::views::iota(0, 256)) {
        for (const auto second : std::views::iota(0, 256)) {
            for (const auto& tail : tails) {
                const auto text =
                    std::string{static_cast<char>(first), static_cast<char>(second)} + tail;
                if (!as_library(text)) { differs.push_back(text); }
                if (!as_library("a" + text + "b")) { differs.push_back("a" + text + "b"); }
            }
        }
    }
    CHECK(differs.empty());
    CHECK(as_library(""));
    CHECK(as_library(
        "<color_red>\xEB\xAC\xB8</color> \xE2\x94\x80\xF0\x9F\x9A\xAA \"a\\b\"\t\x01\x7F"));
}

TEST_CASE("numbers are written as the JSON library writes them", "[engine_client_json_writer]") {
    for (const auto number :
         {0.0, -0.0, 1.0, 0.1, -2.5, 1e21, 1e-7, 123456789.125, static_cast<double>(0.3F),
          std::numeric_limits<double>::max(), std::numeric_limits<double>::quiet_NaN()}) {
        CHECK(written(number) == to_wire(number));
    }
    CHECK(written(std::numeric_limits<std::int64_t>::min()) == "-9223372036854775808");
    CHECK(written(std::numeric_limits<std::uint64_t>::max()) == "18446744073709551615");
    CHECK(written(true) == "true");
    CHECK(written(nullptr) == "null");
}

TEST_CASE("commas stand between values only", "[engine_client_json_writer]") {
    auto out = json_writer{};
    out.object([&] {
        out.key("empty");
        out.array([] {});
        out.key("values");
        out.array([&] {
            out.value(1);
            const auto before = out.size();
            out.object([&] {
                out.key("taken");
                out.value("back");
            });
            out.rewind(before);
            out.raw("2,3");
            out.object([] {});
        });
        out.key("last");
        out.value(false);
    });
    CHECK(out.text() == R"({"empty":[],"values":[1,2,3,{}],"last":false})");
}
