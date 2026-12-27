#include "active_tile_data_def.h"
#include "activity/tile_work.h"
#include "avatar.h"
#include "bionics.h"
#include "catalua/catalua_impl.h"
#include "catalua/lua_items.h"
#include "catalua/lua_options.h"
#include "catalua_bindings.h"
#include "catalua_bindings_game_internal.h"
#include "catalua_bindings_utils.h"
#include "catalua_luna.h"
#include "catalua_luna_doc.h"
#include "color.h"
#include "craft/consume_requirements.h"
#include "craft/recipe_dictionary.h"
#include "crafting.h"
#include "flag.h"
#include "fluid_grid.h"
#include "game.h"
#include "game/power_link.h"
#include "handle_liquid.h"
#include "iexamine.h"
#include "inventory.h"
#include "item.h"
#include "itype.h"
#include "iuse.h"
#include "iuse_actor.h"
#include "magic/magic_teleporter_list.h"
#include "map/map.h"
#include "map/mapbuffer.h"
#include "map/mapbuffer_registry.h"
#include "map/mapdata.h"
#include "map/submap.h"
#include "map/utils/map_functions.h"
#include "map/utils/map_utils.h"
#include "monster.h"
#include "pickup.h"
#include "player.h"
#include "recipe.h"
#include "requirements.h"

#include <algorithm>
#include <array>
#include <memory>
#include <optional>
#include <ranges>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

auto omt_of(const tripoint_bub_ms& pos) -> tripoint_abs_omt {
    return project_to<coords::omt>(bub_to_abs(pos));
}

template <typename T> auto to_sol(const std::optional<T>& value) -> sol::optional<T> {
    return value ? sol::optional<T>(*value) : sol::nullopt;
}

/// The options of gapi.find_tiles.
auto find_tiles(const sol::table& opts) -> std::vector<tripoint_bub_ms> {
    static constexpr auto known = std::to_array<std::string_view>({"pos", "radius", "terrain"});
    cata::reject_unknown_options("gapi.find_tiles", opts, known);
    const auto terrain = opts.get<sol::table>("terrain");
    auto wanted = std::vector<ter_id>{};
    for (auto i = std::size_t{1}; i <= terrain.size(); ++i) {
        wanted.push_back(terrain.get<ter_str_id>(i).id());
    }
    auto& here = get_map();
    auto found = std::vector<tripoint_bub_ms>{};
    for (const auto& p :
         here.points_in_radius(opts.get<tripoint_bub_ms>("pos"), opts.get<int>("radius"))) {
        if (std::ranges::contains(wanted, here.ter(p))) { found.push_back(p); }
    }
    return found;
}

auto replace_terrain(const sol::table& opts) -> void {
    static constexpr auto known = std::to_array<std::string_view>({"pos", "radius", "from", "to"});
    cata::reject_unknown_options("gapi.replace_terrain", opts, known);
    get_map().translate_radius(
        opts.get<ter_str_id>("from").id(), opts.get<ter_str_id>("to").id(),
        opts.get<float>("radius"), opts.get<tripoint_bub_ms>("pos"), true);
}

/// The options of gapi.invoke_item.
auto invoke_item(Character& who, const sol::table& opts) -> void {
    static constexpr auto known = std::to_array<std::string_view>(
        {"item", "type", "action", "pos"});
    cata::reject_unknown_options("gapi.invoke_item", opts, known);
    const auto type = opts.get<sol::optional<itype_id>>("type");
    auto& used = type ? *item::spawn_temporary(*type, calendar::turn) : opts.get<item&>("item");
    const auto pos = opts["pos"].valid() ? opts.get<tripoint_bub_ms>("pos") : who.bub_pos();
    if (const auto action = opts.get<sol::optional<std::string>>("action")) {
        who.invoke_item(&used, *action, pos);
    } else {
        who.invoke_item(&used, pos);
    }
}

/// Why an item cannot be used, or nothing if it can.
auto item_use_problem(Character& who, const sol::table& opts) -> sol::optional<std::string> {
    static constexpr auto known = std::to_array<std::string_view>({"item", "action", "pos"});
    cata::reject_unknown_options("gapi.get_item_use_problem", opts, known);
    const auto& used = opts.get<item&>("item");
    const auto action = opts.get<std::string>("action");
    const auto* const use = used.type->get_use(action);
    if (!use) { throw std::invalid_argument(used.typeId().str() + " has no use action " + action); }
    const auto can_use = use->can_call(who, used, false, opts.get<tripoint_bub_ms>("pos"));
    return can_use.success() ? sol::nullopt : sol::optional<std::string>(can_use.str());
}

/// The carried items that can light a fire on a tile now, the quickest first.
auto fire_starters(Character& who, const tripoint_bub_ms& pos) -> std::vector<item*> {
    struct starter {
        int moves = 0;
        item* tool = nullptr;
    };
    auto starters = std::vector<starter>{};
    for (item* const it : who.items_with([](const item& it) {
             return it.has_flag(flag_FIRESTARTER) || it.has_flag(flag_FIRE);
         })) {
        const auto* const use = it->type->get_use("firestarter");
        const auto* const actor =
            use ? dynamic_cast<const firestarter_actor*>(use->get_actor_ptr()) : nullptr;
        if (actor && actor->can_use(who, *it, false, pos).success()) {
            starters.push_back({.moves = actor->moves_cost_fast, .tool = it});
        }
    }
    std::ranges::stable_sort(starters, {}, &starter::moves);
    return starters | std::views::transform(&starter::tool) | std::ranges::to<std::vector>();
}

auto start_lockpick(Character& who, const sol::table& opts) -> void {
    static constexpr auto known = std::to_array<std::string_view>(
        {"pos", "duration", "tool", "fake_tool"});
    cata::reject_unknown_options("gapi.start_lockpick", opts, known);
    tile_work::start_lockpick(
        who,
        {
            .pos = opts.get<tripoint_bub_ms>("pos"),
            .moves = to_moves<int>(opts.get<time_duration>("duration")),
            .tool = opts.get_or("tool", static_cast<item*>(nullptr)),
            .fake_tool =
                opts.get<sol::optional<itype_id>>("fake_tool").value_or(itype_id::NULL_ID()),
        });
}

auto translocator_at(const tripoint_bub_ms& pos) -> translocator_location {
    return {.dim = get_avatar().get_dimension(), .pos = omt_of(pos)};
}

auto link_end_at(const tripoint_bub_ms& pos) -> power_link::link_end {
    return {.dim = get_map().get_bound_dimension(), .pos = bub_to_abs(pos)};
}

auto power_link_at(const tripoint_bub_ms& pos, sol::this_state state) -> sol::optional<sol::table> {
    const auto* const tile = power_link::find(link_end_at(pos));
    if (!tile) { return sol::nullopt; }
    return sol::state_view(state).create_table_with(
        "linked", tile->linked, "paused", tile->paused, "dimension", tile->target_dim_id.str(),
        "target", tile->target_pos);
}

auto connect_power_link(const tripoint_bub_ms& pos, const sol::table& opts) -> void {
    static constexpr auto known = std::to_array<std::string_view>({"target", "dimension"});
    cata::reject_unknown_options("gapi.connect_power_link", opts, known);
    power_link::connect(
        link_end_at(pos),
        {
            .dim = dimension_id(opts.get<std::string>("dimension")),
            .pos = opts.get<tripoint_abs_ms>("target"),
        });
}

/// The crafting inventory of a character, with temporary tools as if they were at hand.
auto crafting_inventory_with(Character& who, const std::set<itype_id>& tools) -> inventory {
    auto at_hand = inventory(who.crafting_inventory());
    for (const auto& tool : tools) {
        at_hand.add_item(*item::spawn_temporary(tool, calendar::start_of_cataclysm), false);
    }
    at_hand.update_quality_cache();
    return at_hand;
}

struct recipe_batch {
    recipe_id rec;
    const inventory* at_hand = nullptr;
    int batch = 1;
};

auto read_recipe_batch(const std::string& function, const sol::table& opts) -> recipe_batch {
    static constexpr auto known = std::to_array<std::string_view>(
        {"recipe", "inventory", "batch", "store_in"});
    cata::reject_unknown_options(function, opts, known);
    return {
        .rec = opts.get<recipe_id>("recipe"),
        .at_hand = &opts.get<const inventory&>("inventory"),
        .batch = opts.get_or("batch", 1),
    };
}

auto can_make_recipe(const sol::table& opts) -> bool {
    const auto work = read_recipe_batch("gapi.can_make_recipe", opts);
    return work.rec->deduped_requirements()
        .can_make_with_inventory(*work.at_hand, work.rec->get_component_filter(), work.batch);
}

/// Uses up the components of a recipe. Returns false if the player cancels the choice of them.
auto use_recipe_components(Character& who, const sol::table& opts) -> bool {
    const auto work = read_recipe_batch("gapi.use_recipe_components", opts);
    const auto* const chosen = work.rec->deduped_requirements().select_alternative(
        who, *work.at_hand, is_crafting_component, work.batch);
    if (!chosen) { return false; }
    auto used =
        crafting::consume_requirements(who, {{}, {}, (*chosen * work.batch).get_components()});
    if (auto target = opts.get<sol::optional<item&>>("store_in")) {
        for (auto& part : used) { target->add_component(std::move(part)); }
    }
    return true;
}

auto fluid_grid_role_name(const fluid_grid_role role) -> std::string {
    switch (role) {
        case fluid_grid_role::tank:
            return "tank";
        case fluid_grid_role::fixture:
            return "fixture";
        case fluid_grid_role::transformer:
            return "transformer";
        case fluid_grid_role::rain_collector:
            return "rain_collector";
    }
    return "";
}

auto fluid_grid_furniture(const furn_id& furn, sol::this_state state) -> sol::optional<sol::table> {
    const auto& data = furn->fluid_grid;
    if (!data) { return sol::nullopt; }
    return sol::state_view(state).create_table_with(
        "role", fluid_grid_role_name(data->role), "universal", data->universal_liquids,
        "allows_output", data->allow_output, "capacity",
        to_sol(iexamine::fluid_grid_tank_capacity(*furn)));
}

auto fluid_grid_storage(const tripoint_bub_ms& pos, sol::this_state state) -> sol::table {
    auto lua = sol::state_view(state);
    const auto stats = fluid_grid::storage_stats_at(omt_of(pos));
    auto liquids = lua.create_table();
    for (const auto& [type, stored] : stats.stored_by_type) {
        if (stored <= 0_ml) { continue; }
        liquids.add(lua.create_table_with(
            "type", type, "stored", stored, "capacity", stats.capacity_by_type.at(type), "color",
            string_from_color(item::spawn_temporary(type)->color())));
    }
    return lua
        .create_table_with("stored", stats.stored, "capacity", stats.capacity, "liquids", liquids);
}

/// Lets Lua use the liquid of a grid as if it lay on a tile, and takes from the grid what is used.
auto use_fluid_grid_liquid(const tripoint_bub_ms& pos, const sol::table& opts) -> int {
    static constexpr auto known = std::to_array<std::string_view>({"type", "use"});
    cata::reject_unknown_options("fluid_grid.use_liquid", opts, known);
    const auto type = opts.get<itype_id>("type");
    const auto use = opts.get<sol::protected_function>("use");
    const auto omt = omt_of(pos);
    const auto available = fluid_grid::liquid_charges_at(omt, type);
    const auto square = project_remain<coords::sm>(bub_to_abs(pos));
    auto* const sm =
        MAPBUFFER_REGISTRY.get(get_map().get_bound_dimension())
            .lookup_submap(square.quotient_tripoint);
    if (!sm || available <= 0) { return 0; }

    // Not map::add_item, since tanks take no items and the map would tell the grid about them.
    auto& items = sm->get_items(square.remainder);
    auto* const liquid = *items.insert(items.end(), item::spawn(type, calendar::turn, available));
    auto result = sol::protected_function_result(use(liquid));
    auto used = available;
    if (std::ranges::contains(items.as_vector(), liquid)) {
        used -= liquid->charges;
        items.remove(liquid);
    }
    if (used > 0) { fluid_grid::drain_liquid_charges(omt, type, used); }
    check_func_result(result);
    return used;
}

auto is_fixture(const tripoint_bub_ms& pos) -> bool {
    const auto& data = get_map().furn(pos)->fluid_grid;
    return data && data->role == fluid_grid_role::fixture;
}

} // namespace

namespace cata::detail {

auto reg_game_api_examine_stations(luna::userlib& lib) -> void {
    DOC("The tiles up to `radius` away from `pos` that have one of these kinds of terrain, a list of TerId.");
    luna::set_fx(lib, "find_tiles", &find_tiles);
    DOC("Turns the terrain `from` into `to` up to `radius` tiles away from `pos`, within the same overmap tile.");
    luna::set_fx(lib, "replace_terrain", &replace_terrain);
    DOC("Uses an item as the character would. Options: `item`, or `type` for an item that exists only for this use, `action` such as `CROWBAR`, asked if left out, and `pos`, the tile to use it on.");
    luna::set_fx(lib, "invoke_item", &invoke_item);
    DOC("Tells why a character cannot use an item now, or nil if it can. Options: `item`, `action` such as `PICK_LOCK`, and `pos`.");
    luna::set_fx(lib, "get_item_use_problem", &item_use_problem);
    DOC("The carried items that can light a fire on a tile now with their action `firestarter`, the quickest first.");
    luna::set_fx(lib, "get_fire_starters", &fire_starters);
    DOC("Whether furniture, a vehicle door or terrain on a tile has a lock to pick.");
    luna::set_fx(lib, "has_pickable_lock", &tile_work::is_pickable);
    DOC("Asks the avatar which lock to pick. Returns nil on cancellation or an invalid target.");
    luna::set_fx(lib, "select_lock", [] { return to_sol(tile_work::select_lock(get_avatar())); });
    DOC("Starts to cut a tile. Options: `type` (activity), `kind` (cut data), `pos` and `tool`.");
    luna::set_fx(lib, "start_cut", [](Character& who, const sol::table& opts) {
        static constexpr auto known = std::to_array<std::string_view>(
            {"type", "kind", "pos", "tool"});
        cata::reject_unknown_options("gapi.start_cut", opts, known);
        tile_work::start_cut(
            who,
            {.type = opts.get<activity_id>("type"),
             .kind = opts.get<std::string>("kind"),
             .pos = opts.get<tripoint_bub_ms>("pos"),
             .tool = opts.get<item&>("tool")});
    });
    DOC("Opens the mi-go cages connected to `pos` and replaces the nerve cluster with `result` in the character's dimension.");
    luna::set_fx(lib, "remove_nerve_cages", [](Character& who, const sol::table& opts) {
        static constexpr auto known = std::to_array<std::string_view>({"pos", "result"});
        cata::reject_unknown_options("gapi.remove_nerve_cages", opts, known);
        auto& buffer = who.get_mapbuffer();
        const auto pos = who.abs_pos() + (opts.get<tripoint_bub_ms>("pos") - who.bub_pos());
        map_funcs::migo_nerve_cage_removal(buffer, pos, false);
        buffer.set_furn(pos, opts.get<furn_str_id>("result").id());
    });
    DOC("Starts to pick a lock. Options: `pos`, `duration`, and either `tool` or `fake_tool`, the item type that stands in for the tool.");
    luna::set_fx(lib, "start_lockpick", &start_lockpick);
    DOC("Lets the player pick up what lies on a tile.");
    luna::set_fx(lib, "pick_up_at", [](const tripoint_bub_ms& pos) { pickup::pick_up(pos, 0); });
    DOC("Takes charges off an item. Gives the whole item if it has no more than that.");
    luna::set_fx(lib, "split_item", [](item& it, const int charges) -> detached_ptr<item> {
        return it.split(charges);
    });
    DOC("Tells the player that they won the game.");
    luna::set_fx(lib, "win_game", []() { g->win(); });

    DOC("Asks the player what to do with the endless water or other liquid of a tile.");
    luna::set_fx(lib, "handle_liquid_source", [](const tripoint_bub_ms& pos) {
        liquid_handler::handle_liquid(pos);
    });
    DOC("How much liquid the furniture on a tile can hold as a keg or tank. Zero if none.");
    luna::set_fx(lib, "get_keg_capacity", &iexamine::get_keg_capacity);
    DOC("Pours a liquid into the keg or tank on a tile. Returns what does not fit, or nil.");
    DOC_RETURNS("Detached<Item>?");
    luna::set_fx(
        lib, "pour_into_keg",
        [](const tripoint_bub_ms& pos, detached_ptr<item>& liquid) -> detached_ptr<item> {
            return iexamine::pour_into_keg(pos, std::move(liquid));
        });
    DOC("Gives the furniture on a tile the default variables of its type that it lacks, as in older saves.");
    luna::set_fx(lib, "add_default_furn_vars", [](const tripoint_bub_ms& pos) {
        auto& here = get_map();
        if (auto* const vars = here.furn_vars(pos)) {
            vars->merge(here.furn(pos)->default_vars, true);
        }
    });

    DOC("Whether the avatar can travel to the translocator gate on a tile.");
    luna::set_fx(lib, "knows_translocator", [](const tripoint_bub_ms& pos) -> bool {
        return get_avatar().translocators->knows_translocator(translocator_at(pos));
    });
    DOC("Adds the translocator gate on a tile to the ones that the avatar can travel to, or removes it.");
    luna::set_fx(lib, "set_translocator_known", [](const tripoint_bub_ms& pos, const bool known) {
        auto& gates = *get_avatar().translocators;
        if (known) {
            gates.activate_teleporter(translocator_at(pos));
        } else {
            gates.deactivate_teleporter(translocator_at(pos));
        }
    });

    DOC("The long distance power link of the furniture on a tile, or nil if it cannot have one. Keys: `linked`, `paused`, `dimension` and `target`, the TripointAbsMs of the other end.");
    luna::set_fx(lib, "get_power_link", &power_link_at);
    DOC("Links the electric grid at a tile with one far away. Options: `target`, a TripointAbsMs, and `dimension`, empty for the primary one.");
    luna::set_fx(lib, "connect_power_link", &connect_power_link);
    DOC("Stops or restarts the transfer of a power link.");
    luna::set_fx(lib, "set_power_link_paused", [](const tripoint_bub_ms& pos, const bool paused) {
        power_link::set_paused(link_end_at(pos), paused);
    });
    DOC("Removes a power link from both of its ends.");
    luna::set_fx(lib, "cut_power_link", [](const tripoint_bub_ms& pos) {
        power_link::cut(link_end_at(pos));
    });

    DOC("The recipes that the avatar has learned.");
    luna::set_fx(lib, "get_learned_recipes", []() -> std::vector<recipe_id> {
        auto learned = std::vector<recipe_id>{};
        for (const auto* const rec : get_avatar().get_learned_recipes()) {
            learned.push_back(rec->ident());
        }
        return learned;
    });
    DOC("Whether a character has containers at hand for the liquid that a recipe makes.");
    luna::set_fx(
        lib, "has_containers_for_recipe", [](const Character& who, const recipe_id& rec) -> bool {
            return who.check_eligible_containers_for_crafting(*rec, 1);
        });
    DOC("The crafting inventory of a character with the tools that some furniture stands in for.");
    luna::set_fx(lib, "get_crafting_inventory_with", [](Character& who, const furn_id& furn) {
        return crafting_inventory_with(who, furn->crafting_pseudo_items);
    });
    DOC("The crafting inventory including a list of temporary tool types.");
    DOC_PARAMS("who: Character", "tools: ItypeId[]");
    luna::set_fx(
        lib, "get_crafting_inventory_with_tools", [](Character& who, const sol::table& tools) {
            auto types = std::set<itype_id>{};
            for (auto i = std::size_t{1}; i <= tools.size(); ++i) {
                types.insert(tools.get<itype_id>(i));
            }
            return crafting_inventory_with(who, types);
        });
    DOC("Removes an item's components, leaving its contents and magazine in place.");
    DOC_RETURNS("Detached<Item>[]");
    luna::set_fx(lib, "take_components", [](item& source, sol::this_state state) {
        return cata::to_lua_items(state, source.remove_components());
    });
    DOC("Makes a result from stored components, inheriting flags, nutrients and rot without a skill bonus. Options: `result` (ItypeId) and `count`.");
    luna::set_fx(lib, "craft_from_components", [](item& source, const sol::table& opts) {
        static constexpr auto known = std::to_array<std::string_view>({"result", "count"});
        cata::reject_unknown_options("gapi.craft_from_components", opts, known);
        const auto count = opts.get<int>("count");
        auto result = item::spawn(opts.get<itype_id>("result"), calendar::turn, count);
        const auto used = source.get_components().as_vector();
        result->inherit_flags(used, recipe{});
        if (result->is_food() && !result->has_flag(flag_NUTRIENT_OVERRIDE)) {
            set_components(*result, used, count, 0);
        }
        if (result->goes_bad()) { result->set_relative_rot(highest_component_relative_rot(used)); }
        if (!result->ammo_remaining()) { result->ammo_unset(); }
        if (result->has_flag(flag_id("CRAFT_WITH_FULL_MAG"))) {
            result->ammo_set(result->ammo_default(), result->ammo_capacity());
        }
        source.remove_components();
        return result;
    });
    DOC("Whether an inventory has all that a recipe needs. Options: `recipe`, `inventory` and `batch`, 1 if left out.");
    luna::set_fx(lib, "can_make_recipe", &can_make_recipe);
    DOC("Uses up the components of a recipe, but no tools. Asks the player which ones if there is a choice, and returns false if they cancel. Options as for `can_make_recipe`, with an optional item `store_in` that keeps the components.");
    luna::set_fx(lib, "use_recipe_components", &use_recipe_components);
}

auto reg_fluid_grid(sol::state& lua) -> void {
    DOC("The network of pipes and tanks that a tile belongs to.");
    auto lib = luna::begin_lib(lua, "fluid_grid");

    DOC("How a kind of furniture takes part in fluid grids, or nil if it does not. Keys: `role` (`tank`, `fixture`, `transformer` or `rain_collector`), `universal`, whether it takes every liquid, `allows_output`, and `capacity`, nil if it is no tank.");
    luna::set_fx(lib, "get_furniture_data", &fluid_grid_furniture);
    DOC("Whether a kind of furniture can take this liquid from a grid.");
    luna::set_fx(lib, "allows_liquid", [](const furn_id& furn, const itype_id& type) -> bool {
        return furn->fluid_grid && furn->fluid_grid->allows_liquid(type);
    });
    DOC("What a tank turns into when it joins a grid. Nil if it cannot.");
    luna::set_fx(lib, "get_connected_variant", [](const furn_id& furn) -> sol::optional<furn_id> {
        return to_sol(fluid_grid_connected_variant(furn));
    });
    DOC("What a tank turns into when it leaves a grid. Nil if it cannot.");
    luna::set_fx(lib, "get_disconnected_variant", [](const furn_id& furn) -> sol::optional<furn_id> {
        return to_sol(fluid_grid_disconnected_variant(furn));
    });
    DOC("What the grid at a tile holds. Keys: `stored` and `capacity`, both a Volume, and `liquids`, a list with `type`, `stored`, `capacity` and `color` of each liquid.");
    luna::set_fx(lib, "get_storage", &fluid_grid_storage);

    DOC("Whether the tank on a tile can hold this liquid.");
    luna::set_fx(
        lib, "tank_allows_liquid", [](const tripoint_bub_ms& pos, const itype_id& type) -> bool {
            return fluid_grid::tank_allows_liquid(bub_to_abs(pos), type);
        });
    DOC("Lets the tank on a tile hold a liquid unless it is assigned to another one. Returns whether it can.");
    luna::set_fx(lib, "assign_tank", [](const tripoint_bub_ms& pos, const itype_id& type) -> bool {
        return fluid_grid::assign_tank_liquid(bub_to_abs(pos), type);
    });
    DOC("Makes the tank or fixture on a tile dispense only this liquid. Returns whether it worked.");
    luna::set_fx(
        lib, "set_assigned_liquid", [](const tripoint_bub_ms& pos, const itype_id& type) -> bool {
            const auto where = bub_to_abs(pos);
            return is_fixture(pos)
                     ? fluid_grid::set_fixture_assigned_liquid(where, type)
                     : fluid_grid::set_tank_assigned_liquid(where, type);
        });
    DOC("Undoes `set_assigned_liquid`. Returns whether it worked.");
    luna::set_fx(lib, "unassign_liquid", [](const tripoint_bub_ms& pos) -> bool {
        const auto where = bub_to_abs(pos);
        return is_fixture(pos)
                 ? fluid_grid::unassign_fixture_liquid(where)
                 : fluid_grid::unassign_tank_liquid(where);
    });

    DOC("Asks the player before a liquid spoils the water of the grid at a tile. Returns true at once if it does not.");
    luna::
        set_fx(lib, "confirm_mixing", [](const tripoint_bub_ms& pos, const itype_id& type) -> bool {
            return iexamine::confirm_fluid_grid_contamination(omt_of(pos), type);
        });
    DOC("Adds a liquid to the grid at a tile. Options: `type` and `charges`. Returns the charges that fit.");
    luna::set_fx(lib, "add_liquid", [](const tripoint_bub_ms& pos, const sol::table& opts) -> int {
        static constexpr auto known = std::to_array<std::string_view>({"type", "charges"});
        cata::reject_unknown_options("fluid_grid.add_liquid", opts, known);
        return fluid_grid::
            add_liquid_charges(omt_of(pos), opts.get<itype_id>("type"), opts.get<int>("charges"));
    });
    DOC("Calls `use` with all of one liquid of the grid as an Item, and takes from the grid what is gone after it. Options: `type` and `use`. Returns the charges used.");
    luna::set_fx(lib, "use_liquid", &use_fluid_grid_liquid);
    DOC("Tells the grid that a tank or fixture on a tile was added, changed or removed.");
    luna::set_fx(lib, "on_structure_changed", [](const tripoint_bub_ms& pos) {
        fluid_grid::on_structure_changed(bub_to_abs(pos));
    });
    DOC("Takes the tank on a tile and its share of the liquid out of the grid. Returns false if the other tanks cannot hold the rest.");
    luna::set_fx(lib, "disconnect_tank", [](const tripoint_bub_ms& pos) -> bool {
        return fluid_grid::disconnect_tank(bub_to_abs(pos));
    });

    luna::finalize_lib(lib);
}

} // namespace cata::detail
