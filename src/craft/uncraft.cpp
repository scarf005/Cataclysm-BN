#include "craft/uncraft.h"

#include "craft/recipe_dictionary.h"
#include "item.h"
#include "recipe.h"
#include "requirements.h"

#include <algorithm>
#include <ranges>

auto uncrafts_into_stored_components(const item& it) -> bool {
    namespace ranges = std::ranges;
    const auto& components = it.get_components();
    // Check the full recipe. The disassembly requirements leave out unrecoverable components
    // such as thread.
    const auto& alternatives =
        recipe_dictionary::get_uncraft(it.typeId()).simple_requirements().get_components();
    const auto listed = [&](const item* comp) {
        return ranges::any_of(alternatives, [&](const auto& alts) {
            return ranges::contains(alts, comp->typeId(), &item_comp::type);
        });
    };
    return !components.empty() && ranges::all_of(components, listed);
}

auto uncraft_yield(const item& it) -> std::vector<item_comp> {
    using namespace std::views;
    if (uncrafts_into_stored_components(it)) { return it.get_uncraft_components(); }
    return recipe_dictionary::get_uncraft(it.typeId()).disassembly_requirements().get_components()
         | transform([](const auto& alts) { return alts.front(); })
         | std::ranges::to<std::vector>();
}
