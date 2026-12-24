#include "catalua/item_uses_work.h"

#include "avatar.h"
#include "avatar_functions.h"
#include "catalua/lua_options.h"
#include "catalua_bindings_utils.h"
#include "catalua_luna_doc.h"
#include "character.h"
#include "item.h"
#include "itype.h"
#include "iuse.h"
#include "map/map.h"
#include "map_iterator.h"
#include "math/line.h"
#include "vehicle/vehicle.h"
#include "vehicle/vehicle_part.h"
#include "vehicle/vpart_position.h"

#include <array>
#include <stdexcept>
#include <string>
#include <string_view>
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

auto reg_character_methods(sol::state& lua) -> void {
    auto ut = lua.get<sol::usertype<Character>>("Character");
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
}

auto reg_item_methods(sol::state& lua) -> void {
    auto ut = lua.get<sol::usertype<item>>("Item");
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
    reg_character_methods(lua);
    reg_item_methods(lua);
}
