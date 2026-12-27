#include "calendar.h"
#include "catalua/catalua_coord.h"
#include "catalua/item_uses_map.h"
#include "catalua_bindings_utils.h"
#include "catalua_luna_doc.h"
#include "character.h"
#include "coordinates.h"
#include "debug.h"
#include "dimension_info.h"
#include "game.h"
#include "game/map_constants.h"
#include "game/world_type.h"
#include "item.h"
#include "map/map.h"
#include "map/mapdata.h"
#include "map_iterator.h"
#include "overmap/overmap_place.h"
#include "overmap/overmap_special.h"
#include "overmap/overmapbuffer.h"
#include "overmap/overmapbuffer_registry.h"
#include "rng.h"
#include "type_id.h"
#include "utils/string_formatter.h"
#include "value_ptr.h"

#include <algorithm>
#include <functional>
#include <optional>
#include <string>

namespace {

/// Center the loaded submaps on the destination before moving the character.
auto origin(const tripoint_abs_ms& target) -> tripoint_abs_sm {
    return project_to<coords::sm>(target) - tripoint_rel_sm(g_half_mapsize, g_half_mapsize, 0);
}

auto travel_to_world(Character& who, const std::string& name) -> bool {
    const auto destination = world_type_id(name);
    if (!destination.is_valid()) { return false; }
    const auto id = dimension_id(name == "default" ? "" : name);
    const auto* current = g->get_current_dimension_info();
    auto load = std::optional<tripoint_abs_sm>{};
    auto target = std::optional<tripoint_abs_ms>{};
    if (current && current->pocket_info) {
        load = current->pocket_info->get_preload_point();
    } else {
        // Compose both scales through the overworld, retaining the integer scale of portals.
        const auto* source =
            current && current->world_type.is_valid() ? &current->world_type.obj() : nullptr;
        const auto numerator = (source ? source->scale_num : 1) * destination->scale_den;
        const auto denominator = (source ? source->scale_den : 1) * destination->scale_num;
        if (numerator != denominator) {
            target = tripoint_abs_ms(who.abs_pos().raw() * (numerator / denominator));
            load = origin(*target);
        }
    }
    if (!g->travel_to_dimension(id, destination, std::nullopt, load)) { return false; }
    if (target) { who.setpos(*target); }
    return true;
}

auto set_bounds(dimension_bounds& bounds, const overmap_special_id& special) -> void {
    if (!special.is_valid()) {
        debugmsg("iuse_pocket_dimension: invalid entry_mapgen '%s'", special.str());
        return;
    }
    const auto points = special->footprint();
    if (points.empty()) {
        debugmsg("iuse_pocket_dimension: overmap_special '%s' has no locations", special.str());
        return;
    }
    auto low = points.front();
    auto high = low;
    std::ranges::for_each(points, [&](const auto& p) {
        low.x() = std::min(low.x(), p.x());
        low.y() = std::min(low.y(), p.y());
        low.z() = std::min(low.z(), p.z());
        high.x() = std::max(high.x(), p.x());
        high.y() = std::max(high.y(), p.y());
        high.z() = std::max(high.z(), p.z());
    });
    bounds.min_bound = tripoint_abs_sm::zero() + project_to<coords::sm>(low);
    bounds.max_bound = tripoint_abs_sm::south_east() + project_to<coords::sm>(high);
}

auto remember_origin(pocket_dimension_data& pocket) -> void {
    pocket.return_dimension_id = g->get_current_dimension_id();
    const auto* current = g->get_current_dimension_info();
    pocket.return_world_type = current ? current->world_type : world_type_id{};
}

auto create_pocket(item& key, const sol::table& opts) -> void {
    const auto type = world_type_id(opts.get<std::string>("pocket_type"));
    if (!type.is_valid()) {
        debugmsg("iuse_pocket_dimension: invalid pocket_type %s", type.str());
        return;
    }
    auto info = dimension_info{};
    info.id = dimension_id(
        type->save_prefix + string_format("%d_%d_", to_turn<int>(calendar::turn), rng(0, 99999)));
    info.world_type = type;
    info.display_name = opts.get<std::string>("pocket_name");
    if (info.display_name.empty()) { info.display_name = type->name.translated(); }
    auto& pd = info.pocket_info.emplace();
    pd.is_initialized = true;
    remember_origin(pd);
    set_bounds(pd.bounds, overmap_special_id(opts.get<std::string>("entry_mapgen")));
    if (const auto hours = opts.get<sol::optional<float>>("lifetime_hours")) {
        pd.lifetime = time_duration::from_hours(*hours);
    }
    const auto terrain = ter_str_id(opts.get<std::string>("boundary_terrain"));
    pd.bounds.boundary_terrain =
        terrain.is_valid() ? terrain : type->boundary_terrain.value_or(ter_str_id("t_pd_border"));
    pd.bounds.boundary_overmap_terrain = oter_str_id("pd_border");
    key.pocket_dim = cata::make_value<dimension_info>(info);
}

auto pocket_info(const item& key, sol::this_state state) -> sol::optional<sol::table> {
    if (!key.pocket_dim || !key.pocket_dim->pocket_info) { return sol::nullopt; }
    const auto& pd = *key.pocket_dim->pocket_info;
    const auto expired =
        pd.lifetime && pd.last_player_exit && *pd.last_player_exit + *pd.lifetime < calendar::turn;
    return sol::state_view(state).create_table_with(
        "id", key.pocket_dim->id.str(), "home", pd.return_dimension_id.str(), "initialized",
        pd.is_initialized, "expired", expired);
}

/// On first entry and on return, look for the first free tile in expanding squares.
auto safe_spawn(const tripoint_abs_ms& target) -> tripoint_abs_ms {
    const auto& here = get_map();
    const auto center = abs_to_map_local(here, target);
    for (auto radius = 0; radius <= 10; ++radius) {
        for (const auto& pos : here.points_in_radius(center, radius)) {
            if (here.passable(pos) && !g->critter_at(pos)) { return map_local_to_abs(here, pos); }
        }
    }
    return target;
}

auto enter_pocket(Character& who, const sol::table& opts) -> std::optional<tripoint_abs_ms> {
    auto& key = opts.get<item&>("key");
    if (!key.pocket_dim || !key.pocket_dim->pocket_info) { return std::nullopt; }
    auto& info = *key.pocket_dim;
    auto& pd = *info.pocket_info;
    const auto before = pd;
    const auto special = opts.get<std::string>("special");
    remember_origin(pd);
    pd.return_point = who.abs_pos();
    pd.last_player_exit.reset();
    const auto first = !pd.terrain_generated && !special.empty();
    auto preload = std::function<auto()->void>{};
    if (first) {
        // Place the special before generating submaps. A failed placement cancels the trip.
        preload = dimension_preload{.place = [&] {
            pd.terrain_generated =
                get_overmapbuffer(info.id)
                    .place_special_at(
                        {.special = overmap_special_id(special),
                         .places = {project_to<coords::omt>(pd.entry_point)}})
                    .has_value();
            return pd.terrain_generated;
        }};
    }
    if (!g->travel_to_dimension(info.id, info.world_type, pd, origin(pd.entry_point), preload)) {
        pd = before;
        return std::nullopt;
    }
    if (first) { pd.entry_point = safe_spawn(pd.entry_point); }
    return pd.entry_point;
}

auto exit_pocket(Character& who, item& key) -> bool {
    if (!key.pocket_dim || !key.pocket_dim->pocket_info) { return false; }
    auto& pd = *key.pocket_dim->pocket_info;
    const auto before = pd;
    pd.return_dimension_id = dimension_id{};
    pd.return_world_type = world_type_id{};
    if (pd.lifetime) { pd.last_player_exit = calendar::turn; }
    if (!g->travel_to_dimension(
            before.return_dimension_id, before.return_world_type, std::nullopt,
            before.get_preload_point())) {
        pd = before;
        return false;
    }
    who.setpos(safe_spawn(before.return_point));
    return true;
}

} // namespace

auto cata::item_uses_map::reg_dimension_methods(sol::state& lua) -> void {
    auto it = lua.get<sol::usertype<item>>("Item");
    DOC_RETURNS("{ id: string, home: string, initialized: boolean, expired: boolean }?");
    luna::set_fx(it, "pocket_info", &pocket_info);
    DOC_PARAMS(
        "opts: { pocket_type: string, pocket_name: string, entry_mapgen: string, boundary_terrain: string, lifetime_hours: number? }");
    luna::set_fx(it, "create_pocket", &create_pocket);
    auto who = lua.get<sol::usertype<Character>>("Character");
    luna::set_fx(who, "dimension_region", [](const Character& user) {
        return get_overmapbuffer(user.get_dimension()).current_region_type;
    });
    DOC("Travel through a portal, applying the coordinate scale of both worlds.");
    luna::set_fx(who, "travel_to_world", &travel_to_world);
    DOC("Load the pocket and return its entry point, or nil if saving or placement failed.");
    DOC_PARAMS("opts: { key: Item, special: string }");
    luna::set_fx(who, "enter_pocket", &enter_pocket);
    luna::set_fx(who, "exit_pocket", &exit_pocket);
}
