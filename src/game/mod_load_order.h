#pragma once

#include "type_id.h"

#include <vector>

/// Keep absent IDs in place when deduplicating a world's mods and putting the core first.
auto normalize_mod_load_order(std::vector<mod_id> mods) -> std::vector<mod_id>;
