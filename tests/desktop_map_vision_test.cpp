#include "catch/catch.hpp"
#include "larger_map_helpers.h"

/// The default map of a desktop game, in a file that build-scripts/run-test-parts.py runs with the
/// compute shaders.
TEST_CASE(
    "the desktop map has light and sight up to its border", "[map][light][vision][larger_map]") {
    const auto bubble = larger_bubble{desktop_bubble_size};
    bubble.require_ready();
    check_light_and_sight(bubble);
}
