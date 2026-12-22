#pragma once

#include "avatar.h"
#include "catch/catch.hpp"
#include "coordinates.h"
#include "game.h"
#include "game/map_constants.h"
#include "game/mission.h"
#include "overmap/omdata.h"
#include "overmap/overmap.h"
#include "overmap/overmapbuffer.h"
#include "type_id.h"

#include <array>
#include <cstddef>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace overmap_helpers {

/// Sets every square the window can show, so that the picture comes from the code alone: terrain
/// that cycles through the kinds the cell logic tells apart, every fifth square unseen, some
/// explored and none with a note or a route mark an earlier case left.
auto lay_terrain(const tripoint_abs_omt& center) -> void;

/// Sets the generated cities one overmap around a square aside while it lives: they depend on the
/// seed and name the squares near them, so only the cities a case lays exist.
struct cities_aside {
    struct held {
        overmap* om;
        std::vector<city> cities;
    };
    std::vector<held> aside;

    explicit cities_aside(const tripoint_abs_omt& center) {
        // The closest city is looked for one overmap around the square.
        for (auto y = -1; y <= 1; ++y) {
            for (auto x = -1; x <= 1; ++x) {
                auto* const om =
                    ACTIVE_OVERMAP_BUFFER.get_existing_om_global(center.xy() + point(x, y) * OMAPX)
                        .om;
                if (om != nullptr) {
                    aside.push_back({.om = om, .cities = std::exchange(om->cities, {})});
                }
            }
        }
    }
    cities_aside(const cities_aside&) = delete;
    auto operator=(const cities_aside&) -> cities_aside& = delete;
    ~cities_aside() {
        for (auto& [om, cities] : aside) { om->cities = std::move(cities); }
    }
};

/// Use the same terrain and display settings to compare native and published overmaps.
struct fixed_world {
    tripoint_abs_omt center;
    std::optional<cities_aside> cities;
    fixed_world();
    ~fixed_world();
};

/// A city of the overmap the avatar stands on, `offset` squares from `center`.
auto lay_city(const tripoint_abs_omt& center, const point& offset, const std::string& name) -> void;

/// Makes the avatar's active mission and puts its target at `at`.
auto lay_mission(const tripoint_abs_omt& at) -> void;

} // namespace overmap_helpers
