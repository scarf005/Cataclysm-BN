#pragma once

#include "engine_client/engine_client_state.h"

#include <vector>

class Character;
class item;

namespace engine_client {

/// The facts of a row of equal items, `items`, which is not empty, as `who` holds or sees them.
auto facts_of(const Character& who, const std::vector<item*>& items) -> item_row_facts;
auto carry_load_of(const Character& who) -> carry_load;

} // namespace engine_client
