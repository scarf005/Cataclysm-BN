#pragma once

#include <ios>

/// 1 when the document in `stream` starts with the packed masks of `overmap::serialize_view`, and 0
/// in every other stream. `world::write` passes it on, because raw contents can look the same.
inline auto packed_masks(std::ios_base& stream) -> long& {
    static const auto slot = std::ios_base::xalloc();
    return stream.iword(slot);
}
