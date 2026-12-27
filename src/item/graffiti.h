#pragma once

#include "coordinates.h"

#include <string>

class player;

struct graffiti_options {
    std::string prompt;
    tripoint_bub_ms pos;
};

/// Returns whether the player wrote or erased a message.
auto write_graffiti(player& p, const graffiti_options& opts) -> bool;
