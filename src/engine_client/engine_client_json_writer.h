#pragma once

#include <charconv>
#include <concepts>
#include <cstddef>
#include <string>
#include <string_view>
#include <utility>

namespace engine_client {

/// Writes JSON text straight into one string, the same bytes `to_wire` gives for the same value.
/// A published event holds thousands of cells: a tree of them costs an allocation for every member
/// before the first byte is written.
class json_writer {
public:
    /// Lists go whole, not their first rows: for a document whose rows no other request reads.
    bool whole_lists = false;
    /// The object whose members `fill` writes.
    template <std::invocable Fill> auto object(Fill&& fill) -> void {
        open('{');
        std::forward<Fill>(fill)();
        close('}');
    }
    /// The array whose values `fill` writes.
    template <std::invocable Fill> auto array(Fill&& fill) -> void {
        open('[');
        std::forward<Fill>(fill)();
        close(']');
    }
    /// The name of the next value, which needs no escapes.
    auto key(std::string_view name) -> void;
    auto value(std::nullptr_t) -> void;
    template <std::same_as<bool> Flag> auto value(const Flag flag) -> void {
        raw(flag ? "true" : "false");
    }
    template <std::integral Number>
        requires(!std::same_as<Number, bool>)
    auto value(const Number number) -> void {
        char digits[24];
        const auto end = std::to_chars(digits, digits + sizeof digits, number).ptr;
        raw({digits, end});
    }
    auto value(double number) -> void;
    /// A byte that is not UTF-8 becomes U+FFFD, as in `to_wire`.
    auto value(std::string_view text) -> void;
    /// One value, or several with commas between them, that is JSON already.
    auto raw(std::string_view json) -> void;
    /// `raw` of what `write` puts at the place it is given, which has `room` bytes, and whose size
    /// it returns.
    template <std::invocable<char*> Write>
    auto raw_of(const std::size_t room, Write&& write) -> void {
        separate();
        const auto before = text_.size();
        text_.resize_and_overwrite(before + room, [&](char* const text, std::size_t) {
            return before + std::forward<Write>(write)(text + before);
        });
    }

    auto size() const -> std::size_t;
    /// Takes back all but the first `size` bytes, which end in a value.
    auto rewind(std::size_t size) -> void;
    auto text() const -> const std::string&;
    auto take() -> std::string;

private:
    auto separate() -> void;
    auto open(char bracket) -> void;
    auto close(char bracket) -> void;

    std::string text_ = {};
    /// Whether the next value follows an opening bracket, a name or nothing, and so needs no comma.
    bool separated_ = true;
};

} // namespace engine_client
