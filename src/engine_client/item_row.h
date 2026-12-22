#pragma once

#include "engine_client/look.h"

#include <compare>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace engine_client {

/// The native condition marker at the start of an item name (`||`, `|\`, ...) and its color name.
struct item_durability {
    std::string symbol = {};
    std::string color = {};
    auto operator<=>(const item_durability&) const = default;
};
/// A quantity out of the most it can be.
struct item_amount {
    std::int64_t current = 0;
    std::int64_t max = 0;
    auto operator<=>(const item_amount&) const = default;
};
struct item_category_facts {
    std::string id = {};
    /// The translated category heading the native lists print.
    std::string name = {};
    auto operator<=>(const item_category_facts&) const = default;
};
/// One item held by a container, which has no row of its own.
struct contained_item {
    std::string name = {};
    look appearance = {};
    std::int64_t volume_ml = 0;
    std::int64_t weight_g = 0;
    std::int64_t count = 0;
    /// The volume and weight in the player's units.
    std::string volume_text = {};
    std::string weight_text = {};
    auto operator<=>(const contained_item&) const = default;
};
/// What the game knows of the items one row stands for, as numbers and ids rather than text.
struct item_row_facts {
    /// Of the whole row.
    std::int64_t volume_ml = 0;
    std::int64_t weight_g = 0;
    /// Charges of a charges item, else items.
    std::int64_t count = 0;
    item_category_facts category = {};
    /// `wielded`, `worn`, `carried` or `ground`.
    std::string slot = {};
    /// Damage taken out of the most the item takes; negative when reinforced.
    std::optional<item_amount> damage = std::nullopt;
    /// Ammunition or power loaded out of what it holds, of a tool, gun or magazine.
    std::optional<item_amount> charge = std::nullopt;
    /// Ids of the body parts the item covers when worn.
    std::vector<std::string> covers = {};
    /// The carry volume the item adds while worn.
    std::optional<std::int64_t> storage_ml = std::nullopt;
    /// The volume a container or holster holds at most, and what it holds now.
    std::optional<std::int64_t> capacity_ml = std::nullopt;
    std::vector<contained_item> contents = {};
    /// The volumes and the weight above in the player's units, empty where the number is absent,
    /// and for a container what its contents take out of what it holds.
    std::string volume_text = {};
    std::string weight_text = {};
    std::string storage_text = {};
    std::string capacity_text = {};
    std::string fill_text = {};
    auto operator<=>(const item_row_facts&) const = default;
};
/// The character's one shared carry volume and weight, and the most of each.
struct carry_load {
    std::int64_t volume_ml = 0;
    std::int64_t volume_capacity_ml = 0;
    std::int64_t weight_g = 0;
    std::int64_t weight_capacity_g = 0;
    /// The volume and weight carried out of the most of each, in the player's units.
    std::string volume_text = {};
    std::string weight_text = {};
    auto operator<=>(const carry_load&) const = default;
};

struct inventory_entry {
    /// Names the row for the item operations; stable while the stack stays what it is.
    std::string id = {};
    look appearance;
    /// The display name the native UI shows, without color markup.
    std::string name = {};
    /// How much the row holds in native units, charges of a charges item, else items: the most a
    /// pickup or drop of the row takes.
    std::optional<std::uint64_t> count = std::nullopt;
    /// "wielded", "worn" or "carried"; absent for items on the ground.
    std::optional<std::string> slot = std::nullopt;
    /// Present when `name` starts with the native condition marker: the marker and the color it is
    /// drawn in.
    std::optional<item_durability> durability = std::nullopt;
    /// The row the way the native lists word it: the stack's display name with its count and
    /// condition marker as color markup, then the translated slot for a wielded or worn item.
    std::string label = {};
    item_row_facts facts = {};
    /// The `item_operation` verbs a client may run on the row by its `id`. The game may still
    /// refuse one as it runs, and says why.
    std::vector<std::string> actions = {};
    auto operator<=>(const inventory_entry&) const = default;
};

} // namespace engine_client
