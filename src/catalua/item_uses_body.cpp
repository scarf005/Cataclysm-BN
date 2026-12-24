#include "catalua/item_uses_body.h"

#include "calendar.h"
#include "catalua/lua_options.h"
#include "catalua_bindings_utils.h"
#include "catalua_luna_doc.h"
#include "character.h"
#include "effect.h"
#include "item.h"
#include "iuse_actor.h"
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

auto treat_wound(Character& who, const sol::table& opts) -> sol::optional<bodypart_str_id> {
    static constexpr auto known = std::to_array<std::string_view>(
        {"item", "patient", "force", "limb_power", "head_power", "torso_power", "bleed", "bite",
         "infect", "move_cost"});
    cata::reject_unknown_options("Character:treat_wound", opts, known);
    auto treatment = heal_actor{};
    treatment.limb_power = opts.get_or("limb_power", 0.0f);
    treatment.head_power = opts.get_or("head_power", 0.0f);
    treatment.torso_power = opts.get_or("torso_power", 0.0f);
    treatment.bleed = opts.get_or("bleed", 0.0f);
    treatment.bite = opts.get_or("bite", 0.0f);
    treatment.infect = opts.get_or("infect", 0.0f);
    treatment.move_cost = opts.get_or("move_cost", 100);
    // An absent key reads as a null pointer, never as a missing value.
    auto* const given = opts.get_or<Character*>("patient", nullptr);
    auto* const patient = given ? given : &who;
    const auto part = treatment.use_healing_item(
        *who.as_player(), *patient->as_player(), opts.get<item&>("item"),
        opts.get_or("force", false));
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
    DOC("Lets the character choose a body part to treat, as with a bandage. An NPC takes the part "
        "that needs it most. Returns the part, or nil if there is none or the player cancels.");
    DOC("Options: `item` that treats, `patient`, the character itself if left out, and `force` to "
        "allow a healthy part. `limb_power`, `head_power` and `torso_power` are the hit points "
        "that it restores, `bleed`, `bite` and `infect` the chances from 0 to 1 to cure those.");
    DOC_PARAMS(
        "opts: { item: Item, patient: Character?, force: boolean?, limb_power: number?, "
        "head_power: number?, torso_power: number?, bleed: number?, bite: number?, infect: number?, "
        "move_cost: integer? }");
    DOC_RETURNS("BodyPartTypeId?");
    luna::set_fx(ut, "treat_wound", &treat_wound);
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

auto cata::item_uses_body::reg_methods(sol::state& lua) -> void {
    reg_character_methods(lua);
    reg_item_methods(lua);
}
