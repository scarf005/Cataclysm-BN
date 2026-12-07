#include "../src/map/mapdata.h"
#include "catch/catch.hpp"

/// Checks that each curtained window opens and closes back to the state it came from.
/// A curtained window opens in steps, for example the curtain first and then the window. If the
/// open state closes to a different state, or has no close state, the player skips a step, gets
/// a window of a different material, or cannot close it.
/// See https://github.com/cataclysmbn/Cataclysm-BN/issues/7026
/// How: for each terrain with curtains, read its `open` terrain and expect that terrain to close
/// to the first terrain. Then read its `close` terrain and expect that terrain to open to the
/// first terrain.
TEST_CASE("closes_curtained_window_to_the_state_it_opened_from", "[terrain][window]") {
    const auto is_set = [](const ter_str_id& id) { return !id.is_empty() && !id.is_null(); };
    for (const auto& ter : ter_t::get_all()) {
        if (!ter.has_curtains()) { continue; }
        CAPTURE(ter.id.str());
        if (is_set(ter.open)) {
            CAPTURE(ter.open.str());
            CHECK(ter.open->close == ter.id);
        }
        if (is_set(ter.close)) {
            CAPTURE(ter.close.str());
            CHECK(ter.close->open == ter.id);
        }
    }
}
