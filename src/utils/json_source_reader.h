#pragma once

#include "json.h"

#include <istream>
#include <optional>

/// A JsonIn at a saved location in a data file. Reads the DOM document of the file when the
/// location came from one (utils/json_dom.h), else the data loader's cached stream of the file.
/// Usable while DynamicDataLoader::get_cached_stream is.
class json_source_reader {
public:
    /// Throws JsonError when the file cannot be read.
    explicit json_source_reader(const json_source_location& loc);

    auto jsin() -> JsonIn&;

private:
    shared_ptr_fast<std::istream> stream_;
    std::optional<JsonIn> jsin_;
};
