#include "catalua/lua_examine_misc.h"

#include "avatar.h"
#include "catalua/catalua_coord.h"
#include "catalua/catalua_impl.h"
#include "catalua/lua_options.h"
#include "catalua_bindings_utils.h"
#include "catalua_hooks.h"
#include "catalua_luna_doc.h"
#include "color.h"
#include "coordinates.h"
#include "creature.h"
#include "engine_client/detail_list.h"
#include "event/event.h"
#include "flood_fill.h"
#include "game.h"
#include "item.h"
#include "item/item_stack.h"
#include "map/map.h"
#include "map_iterator.h"
#include "math/point_rotate.h"
#include "math/tileray.h"
#include "overmap/omdata.h"
#include "overmap/overmapbuffer.h"
#include "vehicle/vehicle.h"
#include "vehicle/vehicle_part.h"
#include "vehicle/vpart_range.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <iterator>
#include <ranges>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace {

using tiles = std::vector<tripoint_bub_ms>;

auto connected_tiles(const tripoint_bub_ms& start, const std::string& flag) -> tiles {
    auto visited = std::unordered_set<tripoint_bub_ms>{};
    return ff::point_flood_fill_4_connected(start, visited, [&](const tripoint_bub_ms& pos) {
        return get_map().has_flag(flag, pos);
    });
}

auto nearest_tile_with_flag(const sol::table& opts) -> sol::optional<tripoint_bub_ms> {
    static constexpr auto known = std::to_array<std::string_view>({"pos", "flag", "radius"});
    cata::reject_unknown_options("gapi.nearest_tile_with_flag", opts, known);
    const auto flag = opts.get<std::string>("flag");
    for (const auto& pos :
         closest_points_first(opts.get<tripoint_bub_ms>("pos"), opts.get<int>("radius"))) {
        if (get_map().has_flag(flag, pos)) { return pos; }
    }
    return sol::nullopt;
}

/// Where tiles of an overmap square come to lie on another level, where its terrain can be turned.
struct level_change {
    tripoint_bub_ms corner;
    int level = 0;
    int turns = 0;

    auto operator()(const tripoint_bub_ms& pos) const -> tripoint_bub_ms {
        return rotate_point_sm(tripoint_bub_ms(pos.xy(), level), corner, turns);
    }
};

auto read_level_change(const sol::table& opts) -> level_change {
    const auto from = project_to<coords::omt>(bub_to_abs(opts.get<tripoint_bub_ms>("around")));
    const auto level = opts.get<int>("level");
    auto& buffer = get_overmapbuffer(get_map().get_bound_dimension());
    return {.corner = abs_to_bub(project_to<coords::ms>(from)),
            .level = level,
            .turns = get_rot_turns(from, tripoint_abs_omt(from.xy(), level), buffer)};
}

auto tiles_on_level(const tiles& from, const sol::table& opts) -> tiles {
    static constexpr auto known = std::to_array<std::string_view>({"around", "level"});
    cata::reject_unknown_options("gapi.tiles_on_level", opts, known);
    return from | std::views::transform(read_level_change(opts)) | std::ranges::to<tiles>();
}

/// How many parts of a vehicle are over these tiles.
auto parts_over(const wrapped_vehicle& veh, const tiles& area) -> std::size_t {
    return static_cast<std::size_t>(
        std::ranges::count_if(veh.v->get_all_parts(), [&](const vpart_reference& part) {
            return std::ranges::contains(area, veh.pos + part.part().precalc[0]);
        }));
}

auto is_inside(const wrapped_vehicle& veh, const tiles& area) -> bool {
    return parts_over(veh, area) == veh.v->get_all_parts().part_count();
}

auto vehicles_over(const tiles& area, sol::this_state lua) -> sol::table {
    auto result = sol::state_view(lua).create_table();
    for (const auto& veh : get_map().get_vehicles()) {
        if (parts_over(veh, area) == 0) { continue; }
        result.add(sol::state_view(lua).create_table_with(
            "name", veh.v->name, "inside", is_inside(veh, area)));
    }
    return result;
}

/// Pushes creatures off the tiles, which others are about to take, to where `flag` is not.
auto clear_creatures(const tiles& area, const std::string& flag) -> void {
    const auto& here = get_map();
    const auto is_free = [&](const tripoint_bub_ms& pos) {
        return !here.has_flag(flag, pos) && here.passable(pos) && !g->critter_at(pos);
    };
    for (auto& critter : g->all_creatures()) {
        if (!std::ranges::contains(area, critter.bub_pos())) { continue; }
        const auto near = closest_points_first(critter.bub_pos(), 10);
        const auto free = std::ranges::find_if(near, is_free);
        if (free != near.end()) { critter.setpos(*free); }
    }
}

auto move_vehicle(vehicle& veh, const level_change& change) -> void {
    const auto from = veh.bub_ms_location();
    get_map().displace_vehicle(veh, change(from) - from);
    veh.turn(change.turns * 90_degrees);
    veh.face = tileray(veh.turn_dir);
    veh.precalc_mounts(0, veh.turn_dir, veh.pivot_anchor[0]);
}

auto move_to_level(const tiles& from, const sol::table& opts) -> void {
    static constexpr auto known = std::to_array<std::string_view>({"around", "level", "flag"});
    cata::reject_unknown_options("gapi.move_to_level", opts, known);
    const auto change = read_level_change(opts);
    auto& here = get_map();
    auto vehicles = here.get_vehicles();
    std::erase_if(vehicles, [&](const wrapped_vehicle& veh) { return !is_inside(veh, from); });

    clear_creatures(from | std::views::transform(change) | std::ranges::to<tiles>(),
                    opts.get<std::string>("flag"));
    for (const auto& pos : from) {
        auto items = here.i_at(pos);
        auto there = here.i_at(change(pos));
        items.move_all_to(&there);
    }
    for (auto& critter : g->all_creatures()) {
        if (std::ranges::contains(from, critter.bub_pos())) {
            critter.setpos(change(critter.bub_pos()));
        }
    }
    for (const auto& veh : vehicles) { move_vehicle(*veh.v, change); }
    here.reset_vehicle_cache();
}

auto run_hook(const std::string& name, const sol::table& values) -> sol::table {
    return cata::run_hooks(
        name,
        [&](sol::table& params) {
            for (const auto& [key, value] : values) { params[key] = value; }
        },
        {.exit_early = true});
}

/// Reads `values`, which may be nil, with `read`.
template <typename T>
auto read_all(const sol::optional<sol::table>& values, auto (*read)(const sol::table&)->T)
    -> std::vector<T> {
    auto result = std::vector<T>{};
    for (auto i = std::size_t{1}; values && i <= values->size(); ++i) {
        result.push_back(read(values->get<sol::table>(i)));
    }
    return result;
}

auto read_stat(const sol::table& opts) -> engine_client::panel_stat {
    static constexpr auto known = std::to_array<std::string_view>({"key", "label", "value"});
    cata::reject_unknown_options("gapi.show_item_list: stats", opts, known);
    return {.key = opts.get<std::string>("key"),
            .label = opts.get<std::string>("label"),
            .value = opts.get<std::string>("value")};
}

auto read_column(const sol::table& opts) -> game_client::interaction_column {
    static constexpr auto known = std::to_array<std::string_view>(
        {"key", "label", "value", "color"});
    cata::reject_unknown_options("gapi.show_item_list: columns", opts, known);
    return {
        .key = opts.get<std::string>("key"),
        .label = opts.get<std::string>("label"),
        .value = opts.get<std::string>("value"),
        .color = opts.get<sol::optional<std::string>>("color").value_or(
            string_from_color(c_light_gray))};
}

struct listed_item {
    engine_client::row row;
    std::string note;
    const item* shown = nullptr;
};

auto read_listed_item(const sol::table& opts) -> listed_item {
    static constexpr auto known = std::to_array<std::string_view>(
        {"id", "item", "mark", "note", "columns"});
    cata::reject_unknown_options("gapi.show_item_list: rows", opts, known);
    const auto& shown = opts.get<const item&>("item");
    auto result = listed_item{
        .row = {.id = opts.get<std::string>("id"),
                .label = shown.tname(),
                .columns = read_all(opts.get<sol::optional<sol::table>>("columns"), &read_column),
                .color = string_from_color(shown.color_in_inventory())},
        .note = opts.get<sol::optional<std::string>>("note").value_or(""),
        .shown = &shown,
    };
    if (const auto mark = opts.get<sol::optional<std::string>>("mark")) {
        result.row.mark = {.glyph = *mark, .color = {}};
    }
    return result;
}

/// The value that a function of a script returns. An error in it fails the caller too.
template <typename T> auto call_lua(const sol::protected_function& function, auto&&... args) -> T {
    auto result = sol::protected_function_result{function(args...)};
    check_func_result(result);
    return result.get<T>();
}

auto show_item_list(const sol::table& opts) -> void {
    static constexpr auto known = std::to_array<std::string_view>({"kind", "keys", "read", "pick"});
    cata::reject_unknown_options("gapi.show_item_list", opts, known);
    const auto read = opts.get<sol::protected_function>("read");
    const auto pick = opts.get<sol::protected_function>("pick");
    auto listed = std::vector<listed_item>{};
    detail_list::show({
        .kind = opts.get<std::string>("kind"),
        .keys = opts.get<std::string>("keys"),
        .read = [&]() -> detail_list::view {
            const auto view = call_lua<sol::table>(read);
            static constexpr auto view_keys = std::to_array<std::string_view>(
                {"title", "stats", "rows"});
            cata::reject_unknown_options("gapi.show_item_list: read", view, view_keys);
            listed = read_all(view.get<sol::optional<sol::table>>("rows"), &read_listed_item);
            return {
                .title = view.get<std::string>("title"),
                .stats = read_all(view.get<sol::optional<sol::table>>("stats"), &read_stat),
                .rows = listed | std::views::transform(&listed_item::row)
                      | std::ranges::to<std::vector>(),
            };
        },
        .describe = [&](const std::size_t index, int /*width*/) -> detail_list::details {
            const auto& entry = listed[index];
            return {
                .title = colorize(entry.shown->display_name(), entry.shown->color_in_inventory()),
                .subtitle = entry.note,
                .text = entry.shown->info_string()};
        },
        .pick = [&](const std::size_t index) { return call_lua<bool>(pick, listed[index].row.id); },
    });
}

} // namespace

auto cata::detail::reg_game_api_machines(luna::userlib& lib) -> void {
    DOC("Runs the hooks of this name until one returns false. `params` is what they get besides `results` and `prev`. Returns the results, where `allowed` is false if one refused.");
    DOC_PARAMS("name: string", "params: table<string, any>");
    DOC_RETURNS("HookResult");
    luna::set_fx(lib, "run_hook", &run_hook);
    DOC("The tiles with this flag that connect to a tile over their sides, with that tile. Empty if it has no such flag itself.");
    luna::set_fx(lib, "connected_tiles", &connected_tiles);
    DOC("The nearest tile with a flag on the same level, or nil. Options: `pos`, `flag` and `radius`.");
    DOC_PARAMS("opts: { pos: TripointBubMs, flag: string, radius: integer }");
    luna::set_fx(lib, "nearest_tile_with_flag", &nearest_tile_with_flag);
    DOC("The tiles that lie above or below these. They turn with the overmap terrain, which can face another way on each level. Options: `level`, and `around`, a tile in the overmap square to turn.");
    DOC_PARAMS("tiles: TripointBubMs[]", "opts: { around: TripointBubMs, level: integer }");
    luna::set_fx(lib, "tiles_on_level", &tiles_on_level);
    DOC("Moves the items, the creatures and the whole vehicles on these tiles to `tiles_on_level`. Creatures that are there step aside to tiles without `flag`.");
    DOC_PARAMS("tiles: TripointBubMs[]",
               "opts: { around: TripointBubMs, level: integer, flag: string }");
    luna::set_fx(lib, "move_to_level", &move_to_level);
    DOC("The vehicles with a part over these tiles, and whether all their parts are.");
    DOC_RETURNS("{ name: string, inside: boolean }[]");
    luna::set_fx(lib, "vehicles_over", &vehicles_over);
    DOC("Counts the last move of the avatar as a step, for achievements and statistics.");
    luna::set_fx(lib, "record_avatar_move", []() {
        auto& you = get_avatar();
        cata_event_dispatch::avatar_moves(you, get_map(), you.abs_pos());
    });
    DOC("Translated name of the overmap terrain at a place in the dimension of the map.");
    luna::set_fx(lib, "overmap_terrain_name", [](const tripoint_abs_omt& pos) -> std::string {
        return get_overmapbuffer(get_map().get_bound_dimension()).ter_existing(pos)->get_name();
    });
    DOC("Lists items beside the description of the one under the cursor until the player leaves, no item is left or `pick` returns true. `read` gives what to show, at the start and after each pick. `pick` gets the id of a row. A row shows its `mark` before the item and its `note` after the name in the description; `columns` are for clients.");
    DOC("@class ItemListRow");
    DOC("@field id string");
    DOC("@field item Item");
    DOC("@field mark string?");
    DOC("@field note string?");
    DOC("@field columns { key: string, label: string, value: string, color: string? }[]?");
    DOC("@class ItemListView");
    DOC("@field title string");
    DOC("@field stats { key: string, label: string, value: string }[]?");
    DOC("@field rows ItemListRow[]");
    DOC_PARAMS(
        "opts: { kind: string, keys: string, read: (fun(): ItemListView), pick: (fun(id: string): boolean) }");
    luna::set_fx(lib, "show_item_list", &show_item_list);
}
