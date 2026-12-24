#include "catalua/item_uses_clothes.h"

#include "catalua_bindings_utils.h"
#include "catalua_luna_doc.h"
#include "character.h"
#include "flag.h"
#include "inventory.h"
#include "item.h"
#include "item/clothing_mod.h"
#include "item/material.h"
#include "itype.h"
#include "type_id.h"

#include <stdexcept>

namespace {

auto get_clothing_mods(sol::this_state state) -> sol::table {
    auto lua = sol::state_view(state);
    auto mods = lua.create_table();
    for (const auto& mod : clothing_mods::get_all()) {
        mods.add(lua.create_table_with(
            "id", mod.id.str(), "flag", mod.flag, "item", mod.item_string, "implement_prompt",
            mod.implement_prompt, "destroy_prompt", mod.destroy_prompt, "restricted",
            mod.restricted, "use_base_material", mod.use_base_material));
    }
    return mods;
}

auto armor_stats(const item& it, const Character& wearer, sol::this_state state) -> sol::table {
    return sol::state_view(state).create_table_with(
        "bash", it.bash_resist(), "cut", it.cut_resist(), "bullet", it.bullet_resist(), "acid",
        it.acid_resist(), "fire", it.fire_resist(), "warmth", it.get_warmth(), "encumbrance",
        it.get_avg_encumber(wearer), "storage", it.get_storage());
}

auto remove_item_keep_contents(Character& who, item& it) -> void {
    if (!who.has_item(it)) {
        throw std::invalid_argument(
            "Character:remove_item_keep_contents: the character does not have the item");
    }
    who.i_rem_keep_contents(who.get_item_position(&it));
}

auto reg_item_methods(sol::state& lua) -> void {
    auto ut = lua.get<sol::usertype<item>>("Item");
    DOC("Puts a clothing mod on, or takes it off if `on` is false, and works out the values of the "
        "clothes again.");
    DOC_PARAMS("flag: JsonFlagId", "on: boolean");
    luna::set_fx(ut, "set_clothing_mod", [](item& it, const flag_id& flag, const bool on) {
        if (on) {
            it.set_flag(flag);
        } else {
            it.unset_flag(flag);
        }
        it.update_clothing_mod_val();
    });
    DOC("How the item protects and hinders this character when worn.");
    DOC("@class ArmorStats");
    DOC("@field bash integer");
    DOC("@field cut integer");
    DOC("@field bullet integer");
    DOC("@field acid integer");
    DOC("@field fire integer");
    DOC("@field warmth integer");
    DOC("@field encumbrance integer");
    DOC("@field storage Volume");
    DOC_RETURNS("ArmorStats");
    luna::set_fx(ut, "armor_stats", &armor_stats);
}

} // namespace

auto cata::item_uses_clothes::reg_methods(sol::state& lua) -> void {
    reg_item_methods(lua);

    auto character = lua.get<sol::usertype<Character>>("Character");
    DOC("Destroys an item that the character has. What was in it falls to the ground.");
    luna::set_fx(character, "remove_item_keep_contents", &remove_item_keep_contents);

    auto stored = lua.get<sol::usertype<inventory>>("Inventory");
    DOC("Whether there are this many items of a type, or this many charges if the type counts by "
        "charges.");
    DOC_PARAMS("type: ItypeId", "count: integer");
    luna::set_fx(
        stored, "has_item_or_charges",
        [](const inventory& inv, const itype_id& type, const int count) -> bool {
            return item::count_by_charges(type)
                     ? inv.has_charges(type, count)
                     : inv.has_amount(type, count);
        });

    auto material = lua.get<sol::usertype<material_type>>("MaterialTypeRaw");
    DOC("The item that repairs this material. Its id is null if there is none.");
    luna::set_fx(material, "repaired_with", [](const material_type& type) -> itype_id {
        return type.repaired_with();
    });
}

auto cata::item_uses_clothes::reg_game_api(luna::userlib& lib) -> void {
    DOC("Every clothing mod, such as a fur lining. `item` is the item type that it takes. Without "
        "`restricted`, it fits on all clothes. With `use_base_material`, it can take what repairs "
        "the clothes instead of `item`.");
    DOC("@class ClothingMod");
    DOC("@field id string");
    DOC("@field flag JsonFlagId What clothes with this mod have.");
    DOC("@field item ItypeId");
    DOC("@field implement_prompt string Not translated.");
    DOC("@field destroy_prompt string Not translated.");
    DOC("@field restricted boolean");
    DOC("@field use_base_material boolean");
    DOC_RETURNS("ClothingMod[]");
    luna::set_fx(lib, "get_clothing_mods", &get_clothing_mods);
}
