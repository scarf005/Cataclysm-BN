#pragma once

#include <compare>
#include <string>
#include <tuple>

namespace engine_client {

/// Absolute map square. `dim` is the game dimension_id; "" is the primary dimension.
struct position {
    std::string dim = {};
    int x = 0;
    int y = 0;
    int z = 0;
    auto operator==(const position&) const -> bool = default;
    /// By place before dimension: places of one dimension, as in every map of cells, compare as
    /// numbers.
    auto operator<=>(const position& other) const -> std::strong_ordering {
        if (const auto order = std::tie(x, y, z) <=> std::tie(other.x, other.y, other.z);
            order != 0) {
            return order;
        }
        return dim <=> other.dim;
    }
};
struct bounds {
    position min;
    position max;
    auto operator<=>(const bounds&) const = default;
};
/// Whether `at` is a square of `area`: in its dimension and within its corners, both included.
auto inside(const bounds& area, const position& at) -> bool;
/// A direction the native game names: a stable id (`north`, `southwest_above`, `center`, `above`)
/// and its name in the connection's language.
struct heading {
    std::string id = {};
    std::string name = {};
    auto operator<=>(const heading&) const = default;
};

} // namespace engine_client
