#include "engine_client/engine_client_json_writer.h"

#include "engine_client/engine_client_contract.h"

#include <algorithm>
#include <cstdint>
#include <nlohmann/json.hpp>
#include <utility>

namespace engine_client {
namespace {
/// The bytes of the UTF-8 character that `text` starts with, 0 when it starts with none.
auto character_bytes(const std::string_view text) -> std::size_t {
    const auto byte = [&](const std::size_t at) {
        return at < text.size() ? static_cast<std::uint8_t>(text[at]) : std::uint8_t{0};
    };
    const auto continues = [&](const std::size_t at) { return (byte(at) & 0xC0U) == 0x80U; };
    const auto first = byte(0);
    const auto second = byte(1);
    if (first < 0x80) { return 1; }
    if (first < 0xC2 || first > 0xF4 || !continues(1)) { return 0; }
    if (first < 0xE0) { return 2; }
    // Overlong forms, surrogates and what lies past U+10FFFF are no characters.
    if ((first == 0xE0 && second < 0xA0) || (first == 0xED && second > 0x9F)
        || (first == 0xF0 && second < 0x90) || (first == 0xF4 && second > 0x8F) || !continues(2)) {
        return 0;
    }
    if (first < 0xF0) { return 3; }
    return continues(3) ? 4 : 0;
}
} // namespace

auto json_writer::separate() -> void {
    if (!separated_) { text_ += ','; }
    separated_ = false;
}
auto json_writer::open(const char bracket) -> void {
    separate();
    text_ += bracket;
    separated_ = true;
}
auto json_writer::close(const char bracket) -> void {
    text_ += bracket;
    separated_ = false;
}
auto json_writer::key(const std::string_view name) -> void {
    separate();
    text_ += '"';
    text_ += name;
    text_ += "\":";
    separated_ = true;
}
auto json_writer::raw(const std::string_view json) -> void {
    separate();
    text_ += json;
}
auto json_writer::size() const -> std::size_t { return text_.size(); }
auto json_writer::rewind(const std::size_t size) -> void {
    text_.resize(size);
    separated_ = false;
}
auto json_writer::text() const -> const std::string& { return text_; }
auto json_writer::take() -> std::string { return std::move(text_); }

auto json_writer::value(std::nullptr_t) -> void { raw("null"); }
auto json_writer::value(const double number) -> void { raw(to_wire(number)); }

auto json_writer::value(const std::string_view text) -> void {
    separate();
    const auto start = text_.size();
    text_ += '"';
    for (auto rest = text; !rest.empty();) {
        const auto plain = std::ranges::find_if(rest, [](const char letter) {
            const auto byte = static_cast<std::uint8_t>(letter);
            return byte < 0x20 || byte >= 0x80 || letter == '"' || letter == '\\';
        });
        text_.append(rest.begin(), plain);
        rest.remove_prefix(static_cast<std::size_t>(plain - rest.begin()));
        if (rest.empty()) { break; }
        if (rest.front() == '"' || rest.front() == '\\') {
            text_ += '\\';
            text_ += rest.front();
            rest.remove_prefix(1);
            continue;
        }
        if (rest.front() == '\n') {
            text_ += "\\n";
            rest.remove_prefix(1);
            continue;
        }
        const auto bytes = character_bytes(rest);
        if (bytes < 2) {
            // Other control characters and bytes that are not UTF-8 are rare: the library writes
            // them.
            text_.resize(start);
            text_ += to_wire(std::string(text));
            return;
        }
        text_ += rest.substr(0, bytes);
        rest.remove_prefix(bytes);
    }
    text_ += '"';
}

} // namespace engine_client
