#pragma once

#include "calendar.h"

#include <string>

/// What a tombstone says about the dead character.
struct life_end {
    std::string name;
    time_duration survived;
    int kills = 0;
};

/// Asks for the last words on a screen that says who died, after how long and with how many kills.
auto query_last_words(const life_end& life) -> std::string;
