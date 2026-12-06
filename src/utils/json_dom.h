#pragma once

// Prototype: game data files parsed with yyjson, for JsonIn's DOM mode.
//
// yyjson stores the values of a document in one array (the value pool) in document order. Object
// keys are values too, each followed by its value. JsonIn names a value by its index in the pool.

#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>
#include <yyjson/yyjson.h>

/// A data file parsed with yyjson.
struct json_dom_doc {
    /// Marks object keys in `parent`.
    static constexpr auto key_bit = uint32_t{1} << 31;
    /// The parent of the root.
    static constexpr auto no_parent = key_bit - 1;

    /// Byte offsets in `text`, by value index; see JsonIn for the positions they belong to.
    struct source_offsets {
        /// Right after the token before the value: '[', '{', ',', ':' or the file start.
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

    /// The file text, for error messages and JsonObject::str().
    std::string text;
    yyjson_doc* doc = nullptr;
    const yyjson_val* root = nullptr;
    uint32_t count = 0;
    /// Per value: the index of its array or object, or `no_parent`, with `key_bit` for object keys.
    /// Value `i` is `root + i`.
    std::vector<uint32_t> parent;

    /// Walks `text` once on first use. Thread-safe.
    auto offsets() const -> const source_offsets&;

private:
    mutable std::once_flag offsets_once_;
    mutable source_offsets offsets_;
};

/// A data file read for DOM mode: its document, or its text and why the text parser reads it.
struct json_dom_file {
    std::shared_ptr<const json_dom_doc> doc;
    /// The file text when `doc` is null.
    std::string text;
    /// Why `doc` is null.
    std::string fallback;
};

/// Parses `text`. Gives no document when yyjson rejects the text, or when the text parser would
/// read a value differently (\u0000 and surrogate escapes, a lone '\r'), so that the text parser
/// reads it and reports its errors as before.
auto parse_json_dom(std::string text) -> json_dom_file;

/// Whether data files are read in DOM mode: yes unless the environment sets CATA_JSON_DOM=0.
auto json_dom_enabled() -> bool;

/// Documents of loaded data files by path, for JSON read again from a json_source_location.
/// Kept as long as the loaded data streams. Thread-safe.
auto register_json_dom(const std::string& path, std::shared_ptr<const json_dom_doc> doc) -> void;
/// The registered document of `path`, else the file parsed again (the same text gives the same
/// value indices). Null when the file cannot be read or parsed.
auto find_json_dom(const std::string& path) -> std::shared_ptr<const json_dom_doc>;
auto clear_json_dom_registry() -> void;
