#include "engine_client/item_facts.h"

#include "calendar.h"
#include "character.h"
#include "color.h"
#include "engine_client/engine_client_world.h"
#include "item.h"
#include "item_category.h"
#include "item_contents.h"
#include "output.h"
#include "units.h"
#include "units/units_utility.h"

#include <algorithm>
#include <functional>
#include <ranges>

namespace engine_client {

namespace {

auto volume_ml_of(const item& thing) -> std::int64_t {
    return units::to_milliliter(thing.volume());
}

/// A volume or a weight as the game words it, in the player's units.
auto worded(const units::volume& volume) -> std::string {
    return string_format("%s %s", format_volume(volume), volume_units_abbr());
}
auto worded(const units::mass& weight) -> std::string {
    return string_format("%.2f %s", convert_weight(weight), weight_units());
}
/// `used` out of `most`, with the unit said once.
auto worded(const units::volume& used, const units::volume& most) -> std::string {
    return string_format("%s/%s", format_volume(used), worded(most));
}
auto worded(const units::mass& used, const units::mass& most) -> std::string {
    return string_format("%.2f/%s", convert_weight(used), worded(most));
}

auto contained_of(const item* thing) -> contained_item {
    return {
        .name = remove_color_tags(thing->display_name()),
        .appearance = world::item_appearance(*thing),
        .volume_ml = volume_ml_of(*thing),
        .weight_g = units::to_gram(thing->weight()),
        .count = thing->count(),
        .volume_text = worded(thing->volume()),
        .weight_text = worded(thing->weight()),
    };
}

/// The most entries `contents` of one row has.
constexpr auto maximum_contents = std::size_t{32};

/// What `holders` hold: equal things, by name and look, make one entry with their amounts summed.
auto contents_of(const std::vector<item*>& holders) -> std::vector<contained_item> {
    struct joined {
        contained_item entry;
        units::volume volume;
        units::mass weight;
    };
    auto found = std::vector<joined>{};
    for (const auto* holder : holders) {
        for (const auto* thing : holder->contents.all_items_top()) {
            auto entry = contained_of(thing);
            const auto same = std::ranges::find_if(found, [&](const joined& other) {
                return other.entry.name == entry.name && other.entry.appearance == entry.appearance;
            });
            if (same == found.end()) {
                if (found.size() < maximum_contents) {
                    found.push_back({std::move(entry), thing->volume(), thing->weight()});
                }
                continue;
            }
            same->volume += thing->volume();
            same->weight += thing->weight();
            same->entry.count += entry.count;
        }
    }
    auto result = std::vector<contained_item>{};
    for (auto& [entry, volume, weight] : found) {
        entry.volume_ml = units::to_milliliter(volume);
        entry.weight_g = units::to_gram(weight);
        entry.volume_text = worded(volume);
        entry.weight_text = worded(weight);
        result.push_back(std::move(entry));
    }
    return result;
}

auto slot_of(const Character& who, const item& thing) -> std::string {
    if (who.is_wielding(thing)) { return "wielded"; }
    if (who.is_worn(thing)) { return "worn"; }
    // An item inside another lies where the outermost one does.
    const auto* outer = &thing;
    while (const auto* holder = outer->parent_item()) { outer = holder; }
    const auto at = outer->where();
    return at == item_location_type::map || at == item_location_type::vehicle ? "ground" : "carried";
}

} // namespace

auto facts_of(const Character& who, const std::vector<item*>& items) -> item_row_facts {
    using namespace std::views;
    namespace ranges = std::ranges;
    const auto& thing = *items.front();
    const auto total = [&](const auto& amount) {
        return ranges::fold_left(items | transform(amount), std::int64_t{0}, std::plus<>{});
    };
    // Summed before they are rounded to millilitres and grams, so that light items add up.
    const auto volume = ranges::fold_left(
        items | transform([](const item* it) { return it->volume(); }), 0_ml, std::plus<>{});
    const auto weight = ranges::fold_left(
        items | transform([](const item* it) { return it->weight(); }), 0_gram, std::plus<>{});
    auto result = item_row_facts{
        .volume_ml = units::to_milliliter(volume),
        .weight_g = units::to_gram(weight),
        .count = total([](const item* it) -> std::int64_t { return it->count(); }),
        .category = {.id = thing.get_category().get_id().str(), .name = thing.get_category().name()},
        .slot = slot_of(who, thing),
        .volume_text = worded(volume),
        .weight_text = worded(weight),
    };
    if (thing.max_damage() > 0) {
        result.damage = item_amount{.current = thing.damage(), .max = thing.max_damage()};
    }
    // The charges of a charges item are its count.
    if (!thing.count_by_charges() && thing.ammo_capacity() > 0) {
        result.charge = item_amount{
            .current = total([](const item* it) { return it->ammo_remaining(); }),
            .max = total([](const item* it) { return it->ammo_capacity(); })};
    }
    // A gun that is not worn would otherwise report the torso its strap mods stand on.
    if (thing.is_armor()) {
        result.covers =
            thing.get_covered_body_parts() | transform([](const auto& part) { return part.str(); })
            | ranges::to<std::vector>();
        ranges::sort(result.covers);
    }
    const auto room = [&](const auto& amount) {
        return ranges::fold_left(items | transform(amount), 0_ml, std::plus<>{});
    };
    if (thing.get_storage() > 0_ml) {
        const auto storage = room([](const item* it) { return it->get_storage(); });
        result.storage_ml = units::to_milliliter(storage);
        result.storage_text = worded(storage);
    }
    if (thing.is_container()) {
        const auto capacity = room([](const item* it) { return it->get_container_capacity(); });
        result.capacity_ml = units::to_milliliter(capacity);
        result.capacity_text = worded(capacity);
        const auto held = room([](const item* it) {
            return ranges::fold_left(
                it->contents.all_items_top() | transform([](const item* inside) {
                    return inside->volume();
                }),
                0_ml, std::plus<>{});
        });
        result.fill_text = worded(held, capacity);
    }
    if (thing.is_container() || thing.is_holster()) { result.contents = contents_of(items); }
    return result;
}

auto carry_load_of(const Character& who) -> carry_load {
    const auto volume = who.volume_carried();
    const auto most = who.volume_capacity();
    const auto weight = who.weight_carried();
    const auto heaviest = who.weight_capacity();
    return {
        .volume_ml = units::to_milliliter(volume),
        .volume_capacity_ml = units::to_milliliter(most),
        .weight_g = units::to_gram(weight),
        .weight_capacity_g = units::to_gram(heaviest),
        .volume_text = worded(volume, most),
        .weight_text = worded(weight, heaviest),
    };
}

} // namespace engine_client
