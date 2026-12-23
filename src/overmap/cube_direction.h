#pragma once

#include "enum_traits.h"


// We have other direction enums, but for this purpose we need to have one for
// the six rectilinear directions.  These correspond to the faces of a cube, so
// I've called it cube_direction
enum class cube_direction : int { north, east, south, west, above, below, last };

template <> struct enum_traits<cube_direction> {
    static constexpr cube_direction last = cube_direction::last;
};

namespace std {
template <> struct hash<cube_direction> {
    auto operator()(const cube_direction& d) const -> std::size_t {
        return static_cast<std::size_t>(d);
    }
};
} // namespace std
