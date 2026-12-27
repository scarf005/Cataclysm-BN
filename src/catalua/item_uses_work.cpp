#include "catalua/item_uses_work.h"

#include "activity_actor_definitions.h"
#include "avatar.h"
#include "avatar_functions.h"
#include "catalua/lua_options.h"
#include "catalua_bindings_utils.h"
#include "catalua_luna_doc.h"
#include "character.h"
#include "character_functions.h"
#include "craft_command.h"
#include "crafting.h"
#include "engine_client/engine_client_presentation.h"
#include "game.h"
#include "hsv_color.h"
#include "inventory.h"
#include "item.h"
#include "item/graffiti.h"
#include "itype.h"
#include "iuse.h"
#include "map/map.h"
#include "map_iterator.h"
#include "math/line.h"
#include "player.h"
#include "player_activity.h"
#include "recipe.h"
#include "requirements.h"
#include "vehicle/veh_type.h"
#include "vehicle/vehicle.h"
#include "vehicle/vehicle_part.h"
#include "vehicle/vpart_position.h"
#include "weather/weather.h"

#include <array>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

/// The items that a menu of the player lists for this radius.
auto items_in_reach(Character& who, const int radius) -> std::vector<item*> {
    auto found = std::vector<item*>{};
    who.visit_items([&](item* it) {
        if (who.is_wielding(*it) || who.is_worn(*it)) { found.push_back(it); }
        return VisitResponse::NEXT;
    });
    for (const auto* stack : who.inv_const_slice()) {
        for (auto* it : *stack) { found.push_back(it); }
    }
    if (radius < 0) { return found; }
    auto& here = get_map();
    const auto center = who.bub_pos();
    for (const auto& pos : closest_points_first(center, radius)) {
        if (pos != center && !here.clear_path(center, pos, rl_dist(center, pos), 1, 100)) {
            continue;
        }
        if (here.accessible_items(pos)) {
            for (auto* it : here.i_at(pos)) { found.push_back(it); }
        }
        if (const auto cargo = here.veh_at(pos).part_with_feature("CARGO", true)) {
            for (auto* it : cargo->vehicle().get_items(static_cast<int>(cargo->part_index()))) {
                found.push_back(it);
            }
        }
    }
    return found;
}

auto remove_gunmod(Character& who, const sol::table& opts) -> bool {
    static constexpr auto known = std::to_array<std::string_view>({"gun", "mod"});
    cata::reject_unknown_options("Character:remove_gunmod", opts, known);
    auto* you = who.as_avatar();
    if (you == nullptr) {
        throw std::invalid_argument("Character:remove_gunmod: only works for the avatar");
    }
    return avatar_funcs::gunmod_remove(*you, opts.get<item&>("gun"), opts.get<item&>("mod"));
}

auto write_on_ground(Character& who, const sol::table& opts) -> int {
    static constexpr auto known = std::to_array<std::string_view>({"pos", "prompt", "tool"});
    cata::reject_unknown_options("Character:write_on_ground", opts, known);
    return iuse::handle_ground_graffiti(
        *who.as_player(), opts.get_or<item*>("tool", nullptr), opts.get<std::string>("prompt"),
        opts.get<tripoint_bub_ms>("pos"));
}

/// Resolve the part again on write so Lua never retains a reference into a vehicle.
auto visible_part(const map& here, const sol::table& opts) -> std::optional<vpart_reference> {
    const auto vp = here.veh_at(opts.get<tripoint_bub_ms>("pos"));
    if (!opts.get_or("roof", false)) { return vp.part_displayed(); }
    if (!vp || vp.part_with_feature(VPFLAG_OBSTACLE, false)) { return std::nullopt; }
    auto& veh = vp->vehicle();
    const auto index = veh.roof_at_part(vp->part_index());
    if (index < 0) { return std::nullopt; }
    return vpart_reference(veh, index);
}

auto reg_part_methods(sol::state& lua) -> void {
    auto ut = lua.get<sol::usertype<map>>("Map");
    DOC("Whether the items on a tile provide at least this much fuel.");
    DOC_PARAMS("pos: TripointBubMs", "threshold: integer");
    luna::set_fx(ut, "has_fuel_at", &map::flammable_items_at);
    DOC("The displayed vehicle part, or the roof above an unobstructed tile.");
    DOC_PARAMS("opts: { pos: TripointBubMs, roof: boolean }");
    DOC_RETURNS("{ base: Item, name: string, fg: RGBColor, bg: RGBColor }?");
    luna::set_fx(
        ut, "visible_part",
        [](const map& here, const sol::table& opts) -> sol::optional<sol::table> {
            const auto part = visible_part(here, opts);
            if (!part) { return sol::nullopt; }
            const auto& p = part->part();
            const auto color = p.get_color();
            return sol::state_view(opts.lua_state())
                .create_table_with(
                    "base", &p.get_base(), "name", p.name(false), "fg", color.fg, "bg", color.bg);
        });
    DOC_PARAMS("opts: { pos: TripointBubMs, roof: boolean, fg: RGBColor, bg: RGBColor }");
    luna::set_fx(ut, "set_part_color", [](map& here, const sol::table& opts) {
        if (const auto part = visible_part(here, opts)) {
            part->part().set_color(opts.get<RGBColor>("bg"), opts.get<RGBColor>("fg"));
        }
    });
}

/// Check the adjacent squares once for all the qualities of a use, including vehicle tools.
auto missing_qualities(const Character& who, const sol::table& needed) -> std::vector<std::string> {
    auto nearby = inventory{};
    nearby.form_from_map(who.bub_pos(), 1, &who, true, true);
    auto levels = std::map<quality_id, int>{};
    for (const auto& entry : needed.as<std::vector<sol::table>>()) {
        levels.emplace(quality_id(entry.get<std::string>("id")), entry.get<int>("amount"));
    }
    auto missing = std::vector<std::string>{};
    for (const auto& [id, level] : levels) {
        if (!who.has_quality(id, level) && !nearby.has_quality(id, level)) {
            missing.push_back(id->name.translated() + " " + std::to_string(level));
        }
    }
    return missing;
}

auto finish_transform(Character& who, const sol::table& opts) -> void {
    auto& it = opts.get<item&>("item");
    if (who.is_worn(it)) {
        who.reset_encumbrance();
        who.update_bodytemp(get_map(), get_weather());
        who.on_item_wear(it);
    }
    who.inv_update_invlet_cache_with_item(it);
    get_map().update_lum(it, true);
    if (opts.get<bool>("active")) {
        it.activate();
        engine_client::presentation::record_activation(
            {.at = who.bub_pos(),
             .lit = it,
             .turns = it.get_use("explosion") ? std::optional<int>(it.charges) : std::nullopt});
    } else {
        it.deactivate();
    }
    it.set_counter(opts.get<int>("countdown"));
    who.recalc_sight_limits();
    get_map().invalidate_lightmap_caches();
}

auto reg_character_methods(sol::state& lua) -> void {
    auto ut = lua.get<sol::usertype<Character>>("Character");
    luna::set_fx(ut, "can_continue_craft", [](Character& who, item& craft) {
        return craft.is_craft() && craft.get_making().ident().is_valid()
            && who.can_continue_craft(craft);
    });
    DOC("The result name if the recipe is missing even with books and nearby helpers.");
    luna::set_fx(
        ut, "missing_craft_recipe",
        [](Character& who, const item& craft) -> std::optional<std::string> {
            if (!craft.is_craft() || !craft.get_making().ident().is_valid()) {
                return std::nullopt;
            }
            const auto& rec = craft.get_making();
            if (who.has_recipe(
                    &rec, who.crafting_inventory(), character_funcs::get_crafting_helpers(who))
                == -1) {
                return rec.result_name();
            }
            return std::nullopt;
        });
    DOC("Resume this craft with its saved progress, selected tools and prepaid charges.");
    luna::set_fx(ut, "resume_craft", [](Character& who, item& craft) {
        if (!craft.is_craft() || !craft.get_making().ident().is_valid()) { return; }
        auto actor = std::make_unique<craft_activity_actor>(
            &craft.get_making(), craft.charges, craft.get_counter(),
            find_best_bench(who, craft).position, std::vector<comp_selection<item_comp>>{},
            craft.get_cached_tool_selections(), craft.get_var("craft_tools_fully_prepaid", 0) == 1);
        auto act = std::make_unique<player_activity>(std::move(actor));
        act->targets.emplace_back(&craft);
        who.assign_activity(std::move(act));
    });
    luna::set_fx(ut, "can_interface_armor", &character_funcs::can_interface_armor);
    DOC("Names and levels of the tool qualities missing on the character and adjacent tiles.");
    DOC_PARAMS("needed: { id: string, amount: integer }[]");
    luna::set_fx(ut, "missing_adjacent_qualities", &missing_qualities);
    DOC("Remove light and worn effects before converting an item.");
    luna::set_fx(ut, "begin_transform", [](Character& who, item& it) {
        get_map().update_lum(it, false);
        if (who.is_worn(it)) { who.on_item_takeoff(it); }
    });
    DOC("Apply worn effects, light, activation and sight changes after converting an item.");
    DOC_PARAMS("opts: { item: Item, active: boolean, countdown: integer }");
    luna::set_fx(ut, "finish_transform", &finish_transform);
    auto activity = lua.get<sol::usertype<player_activity>>("PlayerActivity");
    DOC("Remember the tool, tile and initial daylight of ACT_START_FIRE.");
    DOC_PARAMS("opts: { tool: Item, pos: TripointBubMs }");
    luna::set_fx(activity, "set_fire_target", [](player_activity& act, const sol::table& opts) {
        if (act.id() != activity_id("ACT_START_FIRE")) {
            throw std::invalid_argument("set_fire_target needs an active fire-starting attempt");
        }
        const auto pos = opts.get<tripoint_bub_ms>("pos");
        act.add_tool(&opts.get<item&>("tool"));
        act.values.push_back(g->natural_light_level(pos.z()));
        act.placement = bub_to_abs(pos);
    });
    DOC("The items that the character holds, wears and carries, and those on the ground and in "
        "vehicles up to `radius` tiles away. With a negative radius, only the first.");
    DOC_PARAMS("radius: integer");
    DOC_RETURNS("Item[]");
    luna::set_fx(ut, "items_in_reach", &items_in_reach);
    DOC("Takes a mod off a gun, after unloading the mod. Only for the avatar. Returns whether it "
        "worked.");
    DOC("Options: `gun` and `mod`, both an Item.");
    DOC_PARAMS("opts: { gun: Item, mod: Item }");
    luna::set_fx(ut, "remove_gunmod", &remove_gunmod);
    DOC("Asks the player for a text and writes it on a tile, or removes the text that is there. "
        "Returns the charges that the tool uses, 0 if the player cancels.");
    DOC("Options: `pos`, `prompt` above the field, and `tool`, the Item to write with.");
    DOC_PARAMS("opts: { pos: TripointBubMs, prompt: string, tool: Item? }");
    luna::set_fx(ut, "write_on_ground", &write_on_ground);
    DOC("Asks for graffiti and returns whether the player wrote or erased a message.");
    DOC_PARAMS("opts: { pos: TripointBubMs, prompt: string }");
    luna::set_fx(ut, "write_graffiti", [](Character& who, const sol::table& opts) {
        return write_graffiti(
            *who.as_player(),
            {.prompt = opts.get<std::string>("prompt"), .pos = opts.get<tripoint_bub_ms>("pos")});
    });
}

auto reg_item_methods(sol::state& lua) -> void {
    auto ut = lua.get<sol::usertype<item>>("Item");
    luna::set_fx(ut, "count", &item::count);
    luna::set_fx(ut, "get_var_col", [](const item& it, const std::string& key) -> RGBColor {
        return it.get_var<RGBColor>(key, {});
    });
    DOC("Takes the item into the inventory of a character, which costs moves. A worn or held item "
        "stays where it is. Returns the item, which can have become part of a stack.");
    DOC_PARAMS("who: Character");
    luna::set_fx(ut, "obtain", [](item& it, Character& who) -> item* { return &it.obtain(who); });
    DOC("How many more mods fit on a gun at a location, such as `stock`.");
    DOC_PARAMS("location: string");
    luna::set_fx(ut, "free_mod_locations", [](const item& it, const std::string& location) -> int {
        return it.get_free_mod_locations(gunmod_location(location));
    });
}

} // namespace

auto cata::item_uses_work::reg_methods(sol::state& lua) -> void {
    reg_part_methods(lua);
    reg_character_methods(lua);
    reg_item_methods(lua);
}
