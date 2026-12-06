#pragma once

#include "memory_fast.h"

#include <string>

struct json_source_location {
    shared_ptr_fast<std::string> path;
    int offset = 0;
    /// The offset is a JsonIn DOM position in the file's yyjson document (utils/json_dom.h),
    /// not a byte offset.
    bool dom = false;
};

/** Throw error at given JSON location. */
[[noreturn]]
void throw_error_at_json_loc(const json_source_location& loc, const std::string& message);

/** Show warning at given JSON location. */
void show_warning_at_json_loc(const json_source_location& loc, const std::string& message);
