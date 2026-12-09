#pragma once

// JSON texts parsed with yyjson, which JsonIn reads.
//
// yyjson stores the values of a document in one array (the value pool) in document order. Object
// keys are values too, each followed by its value. JsonIn names a value by its index in the pool.

#include <cstdint>
#include <istream>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>
#include <yyjson.h>

// Value `i` of a document is `root + i` in the value pool of yyjson 0.13.0. Other versions can
// store values in another order.
static_assert(
    YYJSON_VERSION_HEX == 0x000D00,
    "JsonIn needs yyjson 0.13.0. Configure with -DCMAKE_DISABLE_FIND_PACKAGE_yyjson=ON to build it "
    "from source.");

/// A JSON text parsed with yyjson.
struct json_dom_doc {
    /// Marks object keys in `parent`.
    static constexpr auto key_bit = uint32_t{1} << 31;
    /// The parent of the root.
    static constexpr auto no_parent = key_bit - 1;

    /// Byte offsets in `text`, by value index; see JsonIn for the positions they belong to.
    struct source_offsets {
        /// Right after the token before the value: '[', '{', ',', ':' or the start.
        std::vector<int> before;
        /// The first byte of the value.
        std::vector<int> at;
        /// The closing bracket of an array or object.
        std::vector<int> close;
    };

    json_dom_doc() = default;
    json_dom_doc(const json_dom_doc&) = delete;
    auto operator=(const json_dom_doc&) -> json_dom_doc& = delete;
    ~json_dom_doc();

    /// The text, for error messages and JsonObject::str().
    std::string text;
    /// Where the JSON starts in `text`, after what a stream had read before it.
    size_t start = 0;
    /// Null when the text is empty or yyjson rejects it.
    yyjson_doc* doc = nullptr;
    /// Why yyjson rejects the text, at byte `error_offset`.
    std::string error;
    size_t error_offset = 0;
    const yyjson_val* root = nullptr;
    uint32_t count = 0;
    /// Per value: the index of its array or object, or `no_parent`, with `key_bit` for object keys.
    /// Value `i` is `root + i`.
    std::vector<uint32_t> parent;

    /// Why yyjson rejects a string by itself, at byte `offset` of `text`.
    struct string_error {
        std::string message;
        size_t offset = 0;
    };
    /// Strings with a raw control character, invalid UTF-8 or an invalid escape, by value index.
    /// Reading such a string with JsonIn gives an error. A skipped string, such as a "//" comment
    /// member, can have them.
    std::unordered_map<uint32_t, string_error> string_errors;

    /// Walks `text` once on first use. Thread-safe.
    auto offsets() const -> const source_offsets&;

private:
    mutable std::once_flag offsets_once_;
    mutable source_offsets offsets_;
};

/// Whether `c` is a whitespace character of JSON.
auto is_json_whitespace(char c) -> bool;

/// Parses `text` from byte `start`. Comments, trailing commas and numbers such as "1." and ".5"
/// are allowed. Text after the first value other than whitespace and comments is an error. A raw
/// line break in a string is an error. Other raw control characters, invalid UTF-8 and most
/// invalid escapes go to `string_errors`.
auto parse_json_dom(std::string text, size_t start = 0) -> std::shared_ptr<const json_dom_doc>;
/// Parses the rest of `stream`. Byte offsets count from the start of the stream.
auto parse_json_dom(std::istream& stream) -> std::shared_ptr<const json_dom_doc>;

/// Documents of loaded data files by path, for JSON read again from a json_source_location.
/// Kept until the loaded data is finalized. Thread-safe.
auto register_json_dom(const std::string& path, std::shared_ptr<const json_dom_doc> doc) -> void;
/// The registered document of `path`, else the file parsed again (the same text gives the same
/// value indices).
auto find_json_dom(const std::string& path) -> std::shared_ptr<const json_dom_doc>;
auto clear_json_dom_registry() -> void;
