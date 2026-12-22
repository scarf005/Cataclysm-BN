#pragma once

#include "utils/detached_ptr.h"

#include <vector>

class Character;
class item;
struct requirement_data;

namespace crafting {

/// Takes the components and the tool charges of `needed` from `who` and the surroundings, and
/// returns the components. Asks for every choice before it takes the first item: a save while a
/// menu waits would lose what is already taken.
auto consume_requirements(Character& who, const requirement_data& needed)
    -> std::vector<detached_ptr<item>>;

} // namespace crafting
