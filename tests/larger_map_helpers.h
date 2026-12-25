#pragma once
#ifndef CATA_TESTS_LARGER_MAP_HELPERS_H
#    define CATA_TESTS_LARGER_MAP_HELPERS_H

#    include "coordinates.h"
#    include "map_helpers.h"
#    include "options_helpers.h"

/// The default of `REALITY_BUBBLE_SIZE` on desktop, a map 15 submaps wide.
inline constexpr auto desktop_bubble_size = 6;

/// Plays on a map larger than the one of the other cases, on clear ground, with the avatar in the
/// middle. `size` is a value of the option `REALITY_BUBBLE_SIZE`.
class larger_bubble {
public:
    explicit larger_bubble(int size);
    larger_bubble(const larger_bubble&) = delete;
    auto operator=(const larger_bubble&) -> larger_bubble& = delete;
    ~larger_bubble();

    /// Fails the case unless the map has its size and lies where it was cleared. The constructor
    /// does not check: a failure there would skip the destructor.
    auto require_ready() const -> void;
    auto last_tile() const -> tripoint_bub_ms;

private:
    int size_;
    int old_size_;
    tripoint_abs_ms old_position_;
    point_abs_sm old_origin_;
    point_abs_sm cleared_;
    tripoint_abs_ms middle_;
    override_option option_;
};

/// Checks light in the last corner of the map, and sight far beyond the map of the other cases.
/// Takes the fire and the wall for that away again.
auto check_light_and_sight(const larger_bubble& bubble) -> void;

#endif // CATA_TESTS_LARGER_MAP_HELPERS_H
