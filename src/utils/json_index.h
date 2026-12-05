#pragma once

// Prototype: member tables of every object of a JSON file, built before the file is loaded so
// that JsonObject can take them instead of scanning. CATA_JSON_INDEX picks the builder.

#include "json.h"

#include <cstdint>
#include <memory>
#include <string_view>
#include <vector>

/// Value of CATA_JSON_INDEX: off (default) builds nothing; the others name the builder.
enum class json_index_mode { off, scan, yyjson, simdjson };

/// Where one object's '}' is and which run of json_file_index::members holds its table.
struct json_indexed_object {
    /// Offset of the '{'.
    int start = 0;
    /// Offset of the '}'.
    int close = 0;
    uint32_t first = 0;
    uint32_t count = 0;
    /// False when JsonObject must scan the object itself (duplicate or escaped keys).
    bool indexed = true;
};

/// Every object of one file. Each object's members are sorted by name, as in JsonObject, and
/// stored back to back in one array for the whole file.
struct json_file_index {
    std::vector<json_member_position> members;
    /// Sorted by start.
    std::vector<json_indexed_object> objects;

    /// The indexed object whose '{' is at `start`, or nullptr.
    auto find(int start) const -> const json_indexed_object*;
};

/// How JsonObject constructions went, counted since the process started.
struct json_index_counts {
    /// Took the table from the index.
    int64_t hits = 0;
    /// The stream had an index without this object.
    int64_t not_found = 0;
    /// A memory stream without an index.
    int64_t unindexed_memory = 0;
    /// Any other stream.
    int64_t unindexed_other = 0;
};

auto json_index_mode_from_env() -> json_index_mode;
/// Indexes `text` with the builder of `mode`; nullptr when the builder rejects the file, so
/// that BN's own parser reports any error.
auto build_json_index(std::string_view text, json_index_mode mode)
    -> std::shared_ptr<const json_file_index>;
/// Defined in json.cpp.
auto get_json_index_counts() -> json_index_counts;
