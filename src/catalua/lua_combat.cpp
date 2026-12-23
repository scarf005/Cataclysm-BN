#include "lua_combat.h"

#include "catalua/catalua_coord.h"
#include "catalua/lua_options.h"
#include "catalua_luna.h"
#include "catalua_sol.h"
#include "creature.h"
#include "enums.h"
#include "game/creature_functions.h"
#include "item.h"
#include "messages.h"
#include "monster.h"
#include "npc.h"
#include "ranged.h"
#include "translations.h"
#include "type_id.h"

#include <algorithm>
#include <array>
#include <memory>
#include <string>
#include <string_view>
#include <utility>

namespace {

/// The person who holds the gun of a monster while it fires.
auto make_gunner(const monster& shooter, const sol::table& opts) -> std::unique_ptr<npc> {
    auto gunner = std::make_unique<npc>();
    gunner->name = _("The ") + shooter.name();
    gunner->set_fake(true);
    // No need to aim
    gunner->recoil = 0;
    gunner->setpos(shooter.bub_pos());
    gunner->str_cur = opts.get<int>("strength");
    gunner->dex_cur = opts.get<int>("dexterity");
    gunner->int_cur = opts.get<int>("intelligence");
    gunner->per_cur = opts.get<int>("perception");
    if (shooter.friendly != 0) {
        gunner->set_attitude(NPCATT_FOLLOW);
        gunner->set_fac(faction_id("your_followers"));
    } else {
        gunner->set_attitude(NPCATT_KILL);
    }
    for (const auto& [id, level] : opts.get<sol::table>("skills")) {
        gunner->set_skill_level(skill_id(id.as<std::string>()), level.as<int>());
    }
    return gunner;
}

} // namespace

auto cata::lua_combat::add_msg(const Creature& creature, const sol::table& opts) -> void {
    static constexpr auto known = std::to_array<std::string_view>({"player", "npc", "type"});
    cata::reject_unknown_options("Creature:add_msg", opts, known);
    const auto params = game_message_params(opts.get_or("type", game_message_type::m_neutral));
    const auto player = opts.get<std::string>("player");
    if (const auto npc = opts.get<sol::optional<std::string>>("npc")) {
        creature.add_msg_player_or_npc(params, player, *npc);
    } else {
        creature.add_msg_if_player(params, player);
    }
}

auto cata::lua_combat::find_hostile_target(
    const monster& shooter, const sol::table& opts, sol::this_state lua) -> sol::table {
    static constexpr auto known = std::to_array<std::string_view>({"range", "trail", "area"});
    cata::reject_unknown_options("Monster:find_hostile_target", opts, known);
    const auto found = creature_functions::auto_find_hostile_target(
        shooter,
        {
            .range = opts.get<int>("range"),
            .trail = opts.get_or("trail", false),
            .area = opts.get_or("area", 0),
        });
    auto result = sol::state_view(lua).create_table();
    result["blocked"] = found ? 0 : found.error();
    if (found) { result["target"] = &found->get(); }
    return result;
}

auto cata::lua_combat::fire_gun(monster& shooter, const sol::table& opts) -> int {
    static constexpr auto known = std::to_array<std::string_view>(
        {"target", "gun", "ammo", "strength", "dexterity", "intelligence", "perception", "skills"});
    cata::reject_unknown_options("Monster:fire_gun", opts, known);
    const auto ammo = opts.get<itype_id>("ammo");
    const auto gunner = make_gunner(shooter, opts);
    auto gun = item::spawn(opts.get<itype_id>("gun"));
    gun->ammo_set(ammo, shooter.ammo[ammo]);
    gunner->set_primary_weapon(std::move(gun));
    const auto burst = std::max(gunner->primary_weapon().gun_get_mode(gun_mode_id("AUTO")).qty, 1);
    const auto shots = ranged::fire_gun(*gunner, opts.get<tripoint_bub_ms>("target"), burst);
    shooter.ammo[ammo] -= shots * gunner->primary_weapon().ammo_required();
    return shots;
}
