#include "catalua/monster_death_bindings.h"

#include "calendar.h"
#include "catalua_bindings_utils.h"
#include "catalua_luna_doc.h"
#include "creature.h"
#include "item.h"
#include "item/harvest.h"
#include "item_group.h"
#include "itype.h"
#include "mattack_actors.h"
#include "mattack_common.h"
#include "monster.h"
#include "mtype.h"
#include "type_id.h"
#include "value_ptr.h"

#include <optional>
#include <string>
#include <utility>

namespace {

/// Roll implants before butchering and hide them with the components that the monster carried.
auto pack_corpse(monster& mon, item& corpse) -> void {
    if (!corpse.is_corpse()) { return; }
    if (!mon.no_extra_death_drops) {
        for (const auto& entry : *mon.type->harvest) {
            const auto store = [&](detached_ptr<item> part) {
                for (const auto& flag : entry.flags) { part->set_flag(flag); }
                for (const auto& fault : entry.faults) { part->faults.emplace(fault); }
                corpse.add_component(std::move(part));
            };
            if (entry.type == "bionic" && itype_id(entry.drop).is_valid()) {
                store(item::spawn(itype_id(entry.drop), calendar::turn));
            } else if (entry.type == "bionic_group" && item_group_id(entry.drop).is_valid()) {
                for (auto& part :
                     item_group::items_from(item_group_id(entry.drop), calendar::turn)) {
                    store(std::move(part));
                }
            }
        }
    }
    for (auto& part : mon.remove_corpse_components()) { corpse.add_component(std::move(part)); }
}

auto magazine_for(const monster& mon, const itype_id& round) -> std::optional<itype_id> {
    if (!round.is_valid()) { return std::nullopt; }
    for (const auto& [name, attack] : mon.type->special_attacks) {
        const auto* gun = dynamic_cast<const gun_actor*>(attack.get());
        if (!gun || attack->id != "gun" || !gun->gun_type.is_valid()) { continue; }
        const auto& weapon = *item::spawn_temporary(gun->gun_type);
        const auto ammo = item::spawn_temporary(round)->ammo_type();
        if (!weapon.ammo_types().contains(ammo) || weapon.magazine_compatible().empty()) {
            continue;
        }
        const auto& mags = weapon.type->magazine_default;
        if (const auto it = mags.find(ammo);
            it != mags.end() && it->second.is_valid() && it->second->magazine
            && it->second->magazine->capacity > 0) {
            return it->second;
        }
    }
    return std::nullopt;
}

} // namespace

auto cata::detail::reg_monster_deaths(sol::usertype<monster>& ut) -> void {
    luna::set_fx(ut, "suppress_corpse", [](const monster& m) { return m.no_corpse_quiet; });
    luna::set_fx(ut, "bleed", [](const monster& m) { m.bleed(); });
    DOC_RETURNS("Creature?");
    luna::set_fx(ut, "get_killer", [](const monster& m) { return m.get_killer(); });
    DOC("A detached corpse with the monster's name and upgrade time.");
    luna::set_fx(ut, "make_corpse", [](const monster& m, int burnt) {
        auto body =
            item::make_corpse(m.type->id, calendar::turn, m.unique_name, m.get_upgrade_time());
        body->burnt += burnt;
        return body;
    });
    DOC("Move the monster's components and implants into its corpse.");
    luna::set_fx(ut, "pack_corpse", &pack_corpse);
    DOC("The default magazine of the first gun attack that accepts this round.");
    luna::set_fx(ut, "magazine_for", &magazine_for);
}

auto cata::detail::reg_monster_deaths(sol::usertype<mtype>& ut) -> void {
    DOC("The ids of what happens when a monster of this type dies, from its death_function in JSON.");
    DOC_RETURNS("string[]");
    luna::set_fx(ut, "get_death_functions", [](const mtype& type, sol::this_state state) {
        auto ids = sol::state_view(state).create_table();
        for (const auto& id : type.dies) { ids.add(id); }
        return ids;
    });
}
