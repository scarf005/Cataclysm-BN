#include "horde_rules.h"

#include "catalua.h"
// Without it a script's coordinates read as nothing.
#include "catalua/catalua_coord.h"
#include "catalua/catalua_impl.h"
#include "catalua_sol.h"
#include "init.h"
#include "mongroup.h"
#include "monster.h"
#include "mtype.h"
#include "type_id.h"

#include <stdexcept>

namespace horde_rules {
namespace {
const auto effect_pet = efftype_id("pet");
const auto mon_jabberwock = mtype_id("mon_jabberwock");
const auto ZOMBIE = species_id("ZOMBIE");

auto find_script(const std::string& behaviour) -> std::optional<sol::protected_function> {
    auto* const state = DynamicDataLoader::get_instance().lua.get();
    if (!state) { return std::nullopt; }
    auto game = state->lua.globals()["game"];
    auto behaviours = game["horde_behaviours"].get<sol::object>();
    if (!behaviours.is<sol::table>()) { return std::nullopt; }
    const auto script = behaviours.as<sol::table>().get_or<sol::object>(behaviour, sol::lua_nil);
    if (!script.is<sol::protected_function>() && !script.is<sol::function>()) {
        return std::nullopt;
    }
    return script.as<sol::protected_function>();
}
} // namespace

auto has_script(const std::string& behaviour) -> bool { return find_script(behaviour).has_value(); }

auto run_script(mongroup& group) -> choice {
    const auto script = find_script(group.horde_behaviour);
    if (!script) { return {}; }
    const auto at = group.abs_pos;
    const auto behaviour = group.horde_behaviour;
    auto& lua = DynamicDataLoader::get_instance().lua->lua;
    auto params = lua.create_table();
    auto results = lua.create_table();
    params["results"] = results;
    params["group"] = &group;
    params["pos_abs_sm"] = group.abs_pos;
    params["target_abs_sm"] = group.target;
    params["behaviour"] = group.horde_behaviour;

    auto res = (*script)(params);
    check_func_result(res);
    if (group.abs_pos != at) {
        throw std::runtime_error(
            "The horde script `" + behaviour
            + "` called set_pos, which a horde script cannot do. Return a target instead.");
    }

    auto chosen = choice{};
    if (const auto target = results.get<sol::optional<tripoint_abs_sm>>("target")) {
        chosen.target = *target;
    }
    if (const auto interest = results.get<sol::optional<int>>("interest")) {
        chosen.interest = *interest;
    }
    return chosen;
}

auto may_join(const monster& critter) -> bool {
    return critter.type->species.contains(ZOMBIE) && critter.type->id != mon_jabberwock
        && critter.get_speed() > 30 && !critter.has_flag(MF_IMMOBILE)
        && !critter.has_flag(MF_STATIONARY)
        && !critter.has_effect(effect_pet)
        // We mustn't delete monsters that are related to missions.
        && critter.mission_id == -1;
}

} // namespace horde_rules
