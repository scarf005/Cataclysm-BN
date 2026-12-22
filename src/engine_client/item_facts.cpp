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

#include <algorithm>
#include <functional>
#include <ranges>

namespace engine_client {

namespace {

auto volume_ml_of(const item& thing) -> std::int64_t {
    return units::to_milliliter(thing.volume());
}

auto weight_g_of(const item& thing) -> std::int64_t { return units::to_gram(thing.weight()); }

auto contained_of(const item* thing) -> contained_item {
    return {
        .name = remove_color_tags(thing->display_name()),
        .appearance = world::item_appearance(*thing),
        .volume_ml = volume_ml_of(*thing),
        .weight_g = weight_g_of(*thing),
        .count = thing->count(),
    };
}

auto slot_of(const Character& who, const item& thing) -> std::string {
    if (who.is_wielding(thing)) { return "wielded"; }
    if (who.is_worn(thing)) { return "worn"; }
    const auto at = thing.where();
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
    auto result = item_row_facts{
        .volume_ml = total([](const item* it) { return volume_ml_of(*it); }),
        .weight_g = total([](const item* it) { return weight_g_of(*it); }),
        .count = total([](const item* it) -> std::int64_t { return it->count(); }),
        .category = {.id = thing.get_category().get_id().str(), .name = thing.get_category().name()},
        .slot = slot_of(who, thing),
    };
    if (thing.max_damage() > 0) {
        result.damage = item_amount{.current = thing.damage(), .max = thing.max_damage()};
    }
    // The charges of a charges item are its count.
    if (!thing.count_by_charges() && thing.ammo_capacity() > 0) {
        result.charge =
            item_amount{.current = thing.ammo_remaining(), .max = thing.ammo_capacity()};
    }
    result.covers =
        thing.get_covered_body_parts() | transform([](const auto& part) { return part.str(); })
        | ranges::to<std::vector>();
    ranges::sort(result.covers);
    if (thing.get_storage() > 0_ml) {
        result.storage_ml = units::to_milliliter(thing.get_storage());
    }
    if (thing.is_container()) {
        result.capacity_ml = units::to_milliliter(thing.get_container_capacity());
    }
    if (thing.is_container() || thing.is_holster()) {
        result.contents =
            thing.contents.all_items_top() | transform(&contained_of) | ranges::to<std::vector>();
    }
    return result;
}

auto carry_load_of(const Character& who) -> carry_load {
    return {
        .volume_ml = units::to_milliliter(who.volume_carried()),
        .volume_capacity_ml = units::to_milliliter(who.volume_capacity()),
        .weight_g = units::to_gram(who.weight_carried()),
        .weight_capacity_g = units::to_gram(who.weight_capacity()),
    };
}

} // namespace engine_client
