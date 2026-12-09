#pragma once

#include <vector>

class item;
struct item_comp;

/// Returns true if disassembly of @p it gives back the components it was crafted from.
/// This is true only when each stored component type is in the uncraft recipe or in a reversible
/// recipe of @p it.
/// Example: a large boiled egg made from a raw egg and water, with an uncraft recipe of 2 boiled
/// eggs, gives 2 boiled eggs.
auto uncrafts_into_stored_components(const item& it) -> bool;

/// Returns the components that disassembly of @p it gives.
/// The disassembly prompt, the YIELD column and the item search show this list.
auto uncraft_yield(const item& it) -> std::vector<item_comp>;
