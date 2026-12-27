#include "catalua/item_uses_body.h"

#include "calendar.h"
#include "catalua/catalua_icallback_actor.h"
#include "catalua/lua_options.h"
#include "catalua_bindings_utils.h"
#include "catalua_luna_doc.h"
#include "character.h"
#include "effect.h"
#include "game/bodypart.h"
#include "item.h"
#include "iuse.h"
#include "mutation.h"
#include "scent_map.h"
#include "type_id.h"
#include "units_energy.h"
#include "utils/string_formatter.h"

#include <array>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {

auto cross_threshold(Character& who, const sol::table& opts) -> void {
    static constexpr auto known = std::to_array<std::string_view>({"category", "tier"});
    cata::reject_unknown_options("Character:cross_threshold", opts, known);
    const auto category = opts.get<mutation_category_id>("category");
    if (!category.is_valid()) {
        throw std::invalid_argument(
            string_format("Character:cross_threshold: no category \"%s\"", category.str()));
    }
    test_crossing_threshold(who, *category, opts.get_or("tier", 1));
}

auto choose_part(Character& patient, const sol::table& opts) -> sol::optional<bodypart_str_id> {
    static constexpr auto known = std::to_array<std::string_view>(
        {"title", "force", "precise", "limbs", "head", "torso", "bleed", "bite", "infect",
         "bandage", "disinfect"});
    cata::reject_unknown_options("Character:choose_treatment_part", opts, known);
    const auto part = patient.body_window(
        opts.get<std::string>("title"), opts.get<bool>("force"), opts.get<bool>("precise"),
        opts.get<int>("limbs"), opts.get<int>("head"), opts.get<int>("torso"),
        opts.get<float>("bleed"), opts.get<float>("bite"), opts.get<float>("infect"),
        opts.get<float>("bandage"), opts.get<float>("disinfect"));
    return part ? sol::make_optional(part) : sol::nullopt;
}

auto reg_character_methods(sol::state& lua) -> void {
    auto ut = lua.get<sol::usertype<Character>>("Character");
    DOC("Lets the character try to cross the threshold of a mutation category, which works only if "
        "the category is its strongest, and then by chance.");
    DOC("Options: `category`, a MutationCategoryTraitId, and `tier`, 1 if left out. A tier below it "
        "that is not crossed yet comes first.");
    DOC_PARAMS("opts: { category: MutationCategoryTraitId, tier: integer? }");
    luna::set_fx(ut, "cross_threshold", &cross_threshold);
    luna::set_fx(ut, "can_use_heal_item", &Character::can_use_heal_item);
    DOC("Choose a body part with an estimate of the effects of treatment.");
    DOC_PARAMS(
        "opts: { title: string, force: boolean, precise: boolean, limbs: integer, head: integer, torso: integer, bleed: number, bite: number, infect: number, bandage: integer, disinfect: integer }");
    DOC_RETURNS("BodyPartTypeId?");
    luna::set_fx(ut, "choose_treatment_part", &choose_part);
    DOC("Marks all current damage of a body part as bandaged.");
    luna::set_fx(ut, "bandage_part", [](Character& who, const bodypart_str_id& part) {
        who.get_part(part).set_damage_bandaged(
            who.get_part_hp_max(part) - who.get_part_hp_cur(part));
    });
    DOC("The quality of a dressing or disinfectant as shown in the item description.");
    DOC_PARAMS("opts: { power: integer, base: boolean }");
    luna::set_fx(ut, "healing_quality", [](const sol::table& opts) {
        const auto power = opts.get<int>("power");
        return opts.get<bool>("base")
                 ? texitify_base_healing_power(power)
                 : texitify_healing_power(power);
    });
    auto part = lua.get<sol::usertype<bodypart_str_id>>("BodyPartTypeId");
    luna::set_fx(part, "is_essential", [](const bodypart_str_id& id) { return id->essential; });
    DOC("Whether the character has this many items of a type at hand. A type of tool stands for each "
        "tool of its kind, such as `apparatus`.");
    DOC_PARAMS("type: ItypeId", "count: integer");
    luna::set_fx(
        ut, "has_amount", [](const Character& who, const itype_id& type, const int count) -> bool {
            return who.has_amount(type, count);
        });
    DOC("How long one unit of a vitamin lasts in this body. 0 or less if the body needs none of it.");
    DOC_PARAMS("vitamin: VitaminId");
    luna::set_fx(
        ut, "vitamin_rate", [](const Character& who, const vitamin_id& vitamin) -> time_duration {
            return who.vitamin_rate(vitamin);
        });
    DOC("Changes a stat by its name in JSON, such as `hunger`, `thirst` or `str`.");
    DOC_PARAMS("stat: string", "amount: number");
    luna::set_fx(ut, "mod_stat", [](Character& who, const std::string& stat, const float amount) {
        who.mod_stat(stat, amount);
    });
    DOC("Applies what eating an item of this type does to the body, such as addiction, stimulation "
        "and morale. The character needs no such item.");
    DOC_PARAMS("type: ItypeId");
    luna::set_fx(ut, "apply_effects_of", [](Character& who, const itype_id& type) {
        who.consume_effects(*item::spawn_temporary(type, calendar::turn));
    });
    DOC("How much more storage for bionic power fits into the body.");
    luna::set_fx(ut, "get_power_storage_room", [](const Character& who) -> units::energy {
        return units::energy_max - who.get_max_power_level();
    });
    DOC("Now and then lets a character who is high enough share a thought.");
    luna::set_fx(ut, "share_high_thought", [](Character& who) { weed_msg(who); });
    DOC("The smell that monsters track the character by.");
    luna::set_fx(ut, "get_scent", [](const Character& who) -> scenttype_id {
        return who.get_type_of_scent();
    });
    DOC("Gives the character another smell. A changed mutation can replace it.");
    DOC_PARAMS("scent: ScentTypeId");
    luna::set_fx(ut, "set_scent", [](Character& who, const scenttype_id& scent) {
        if (!scent.is_valid()) {
            throw std::invalid_argument(
                string_format("Character:set_scent: no scent \"%s\"", scent.str()));
        }
        who.set_type_of_scent(scent);
    });
}

auto reg_item_methods(sol::state& lua) -> void {
    auto ut = lua.get<sol::usertype<item>>("Item");
    DOC("The name of this kind of item, in the singular or plural for `count`, without what is "
        "special about this one.");
    DOC_PARAMS("count: integer");
    luna::set_fx(ut, "type_name", [](const item& it, const int count) -> std::string {
        return it.type_name(count);
    });
}

} // namespace

auto cata::item_uses_body::describe(const use_function& use) -> treatment {
    const auto* actor = dynamic_cast<const lua_iuse_actor*>(use.get_actor_ptr());
    if (!actor) { return {}; }
    const auto opts = actor->get_options();
    return {
        .safe = opts.get_or("limb_power", -1.0f) >= 0 && opts.get_or("head_power", -1.0f) >= 0
             && opts.get_or("torso_power", -1.0f) >= 0,
        .bandage = opts.get_or("bandages_power", 0.0f) > 0,
        .disinfect = opts.get_or("disinfectant_power", 0.0f) > 0,
        .bleed = opts.get_or("bleed", 0.0f) > 0,
        .bite = opts.get_or("bite", 0.0f) > 0,
        .infect = opts.get_or("infect", 0.0f) > 0,
    };
}

auto cata::item_uses_body::reg_methods(sol::state& lua) -> void {
    reg_character_methods(lua);
    reg_item_methods(lua);
}
