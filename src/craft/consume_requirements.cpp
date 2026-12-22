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

auto crafting::consume_requirements(Character& who, const requirement_data& needed)
    -> std::vector<detached_ptr<item>> {
    auto nearby = inventory{};
    nearby.form_from_map(who.bub_pos(), PICKUP_RANGE, &who);
    return consume_requirements(who, needed, {.nearby = nearby, .filter = is_crafting_component});
}

auto crafting::consume_requirements(
    Character& who, const requirement_data& needed, const requirement_sources& from)
    -> std::vector<detached_ptr<item>> {
    auto components = std::vector<comp_selection<item_comp>>{};
    const auto chosen = [&](const itype_id& type) {
        auto amount = 0;
        for (const auto& choice : components) {
            if (choice.comp.type == type) { amount += choice.comp.count; }
        }
        return amount;
    };
    for (auto options : needed.get_components()) {
        // The items that an earlier choice takes are still there, but not for this one.
        std::erase_if(options, [&](auto option) {
            const auto earlier = chosen(option.type);
            option.count += earlier;
            return earlier > 0 && !option.has(who.crafting_inventory(), from.filter);
        });
        auto choice = who.select_item_component(options, 1, from.nearby, false, from.filter);
        if (choice.use_from == usage_from::cancel) { continue; }
        if (chosen(choice.comp.type) > 0 && from.nearby.size() > 0) {
            choice.use_from = usage_from::both;
        }
        components.push_back(choice);
    }
    auto tools = std::vector<comp_selection<tool_comp>>{};
    for (const auto& options : needed.get_tools()) {
        tools.push_back(select_tool_component(options, 1, from.nearby, &who));
    }

    auto taken = std::vector<detached_ptr<item>>{};
    for (const auto& choice : components) {
        auto items = who.consume_items(choice, 1, from.filter);
        std::ranges::move(items, std::back_inserter(taken));
    }
    for (const auto& choice : tools) { who.consume_tools(choice, 1); }
    return taken;
}
