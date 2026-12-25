#include "dimension_world_type.h"

#include "dimension_info.h"
#include "game.h"
#include "game/world_type.h"

#include <algorithm>

auto world_type_of(const dimension_id& dimension) -> world_type_id {
    const auto* const known = g ? g->get_dimension_info(dimension) : nullptr;
    if (known && known->world_type.is_valid()) { return known->world_type; }
    if (dimension.is_empty()) { return world_types::get_default(); }
    // A portal enters a dimension with the world type of the same name.
    const auto same_name = world_type_id(dimension.str());
    if (same_name.is_valid()) { return same_name; }
    const auto& all = world_types::get_all();
    const auto by_prefix = std::ranges::find_if(all, [&](const world_type& type) {
        return !type.save_prefix.empty() && dimension.str().starts_with(type.save_prefix);
    });
    return by_prefix != all.end() ? by_prefix->id : world_types::get_default();
}
