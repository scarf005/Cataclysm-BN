#include "consume_requirements.h"

#include "character.h"
#include "craft_command.h"
#include "crafting.h"
#include "inventory.h"
#include "item.h"
#include "requirements.h"

#include <algorithm>
#include <iterator>
#include <ranges>

namespace {

/// Selects one of each group. What earlier selections take of a type is still there, so it is added
/// to the amount to look for.
template <typename Comp, typename Select>
auto select_each(const std::vector<std::vector<Comp>>& groups, const Select& select) {
    auto chosen = std::vector<comp_selection<Comp>>{};
    const auto add_earlier = [&](Comp& option, const int sign) {
        if (option.count <= 0) { return; }
        auto earlier = 0;
        for (const auto& [_, comp] : chosen) {
            if (comp.type == option.type) { earlier += std::max(comp.count, 0); }
        }
        option.count += sign * earlier;
    };
    for (auto options : groups) {
        for (auto& option : options) { add_earlier(option, 1); }
        auto choice = select(options);
        add_earlier(choice.comp, -1);
        chosen.push_back(choice);
    }
    return chosen;
}

} // namespace

auto crafting::has_requirements(const requirement_data& needed, const inventory& available)
    -> bool {
    // The first check also marks in `needed` what is missing.
    return needed.can_make_with_inventory(available, is_crafting_component)
        && deduped_requirement_data(needed, recipe_id())
               .can_make_with_inventory(available, is_crafting_component);
}

auto crafting::consume_requirements(
    Character& who, const requirement_data& needed,
    const std::function<auto(const item&)->bool>& filter) -> std::vector<detached_ptr<item>> {
    auto nearby = inventory{};
    nearby.form_from_map(who.bub_pos(), PICKUP_RANGE, &who);
    return consume_requirements(
        who, needed, {.nearby = nearby, .filter = filter ? filter : is_crafting_component});
}

auto crafting::consume_requirements(
    Character& who, const requirement_data& needed, const requirement_sources& from)
    -> std::vector<detached_ptr<item>> {
    auto cancelled = false;
    const auto components = select_each(needed.get_components(), [&](const auto& options) {
        if (cancelled) { return comp_selection<item_comp>{}; }
        auto choice = who.select_item_component(
            options, 1, from.nearby, from.cancelled != nullptr, from.filter);
        cancelled = from.cancelled != nullptr && choice.use_from == usage_from::cancel;
        return choice;
    });
    if (cancelled) {
        *from.cancelled = true;
        return {};
    }
    const auto tools = select_each(needed.get_tools(), [&](const auto& options) {
        return select_tool_component(options, 1, from.nearby, &who);
    });

    auto taken = std::vector<detached_ptr<item>>{};
    for (const auto& choice : components) {
        if (choice.use_from == usage_from::cancel) { continue; }
        auto items = who.consume_items(choice, 1, from.filter);
        std::ranges::move(items, std::back_inserter(taken));
    }
    for (const auto& choice : tools) { who.consume_tools(choice, 1); }
    return taken;
}
