#pragma once

#include "utils/detached_ptr.h"

#include <functional>
#include <vector>

class Character;
class inventory;
class item;
struct requirement_data;

namespace crafting {

/// Takes the components and the tool charges of `needed` from `who` and the surroundings, and
/// returns the components. Asks for every choice before it takes the first item: a save while a
/// menu waits would lose what is already taken.
auto consume_requirements(Character& who, const requirement_data& needed)
    -> std::vector<detached_ptr<item>>;

struct requirement_sources {
    inventory& nearby;
    std::function<auto(const item&)->bool> filter;
};
/// The same with only the surroundings in `from.nearby` and the components that pass the filter.
auto consume_requirements(
    Character& who, const requirement_data& needed, const requirement_sources& from)
    -> std::vector<detached_ptr<item>>;

} // namespace crafting
