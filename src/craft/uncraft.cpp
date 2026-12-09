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
    if (components.empty()) { return false; }
    // Give back components of any reversible recipe of the item. The uncraft recipe is only the
    // first reversible recipe by id. Check the full recipe, because the disassembly requirements
    // leave out unrecoverable components such as thread.
    const auto lists = [](const recipe& r, const item* comp) {
        return ranges::any_of(r.simple_requirements().get_components(), [&](const auto& alts) {
            return ranges::contains(alts, comp->typeId(), &item_comp::type);
        });
    };
    const auto& uncraft = recipe_dictionary::get_uncraft(it.typeId());
    return ranges::all_of(components, [&](const item* comp) {
        return lists(uncraft, comp) || ranges::any_of(recipe_dict, [&](const auto& entry) {
                   const auto& r = entry.second;
                   return r.is_reversible() && r.result() == it.typeId() && lists(r, comp);
               });
    });
}

auto uncraft_yield(const item& it) -> std::vector<item_comp> {
    using namespace std::views;
    if (uncrafts_into_stored_components(it)) { return it.get_uncraft_components(); }
    return recipe_dictionary::get_uncraft(it.typeId()).disassembly_requirements().get_components()
         | transform([](const auto& alts) { return alts.front(); })
         | std::ranges::to<std::vector>();
}
