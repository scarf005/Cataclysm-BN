#pragma once

#include "catalua_sol_fwd.h"

#include <array>
#include <string>
#include <string_view>
#include <vector>

namespace cata {
struct lua_state;

/// A table of `game` in which the scripts of mods register functions.
struct callback_table {
    std::string_view name;
    /// The game pairs the names in it with JSON while it loads, not at each call.
    bool read_at_load = false;
};

inline constexpr auto callback_tables = std::to_array<callback_table>({
    // items
    {"iuse_functions", true},
    {"iwieldable_functions", true},
    {"iwearable_functions", true},
    {"iequippable_functions", true},
    {"istate_functions", true},
    {"iconsume_functions", true},
    {"imelee_functions", true},
    {"iranged_functions", true},
    // the map
    {"itrap_functions", true},
    {"examine_functions", true},
    {"examine_checks"},
    {"harvest_functions"},
    {"construction_functions"},
    {"mapgen_functions"},
    // characters and crafting
    {"activity_functions"},
    {"menu_functions"},
    {"addiction_functions"},
    {"recipe_functions", true},
    {"bionic_functions", true},
    {"mutation_functions", true},
    {"spell_functions", true},
    {"dialogue_functions"},
    // monsters and NPCs
    {"horde_behaviours"},
    {"monster_ai_functions"},
    {"monster_attitude_functions"},
    {"monster_functions", true},
    {"monster_attack_functions", true},
    {"monster_death_functions"},
    {"npc_ai_functions"},
    // enchanters
    {"enchanter_can_make"},
    {"enchanter_can_use_on"},
});

/// A copy of a table of `game` for code that keeps its functions. Each function in the copy looks
/// up the current one when it runs, so a reload reaches whoever keeps it.
auto live_functions(sol::state& lua, const std::string& table) -> sol::table;

/// Remembers the hooks that exist when the scripts of all mods have run. A reload drops those,
/// because the scripts register them again, and keeps the ones that callbacks add later.
auto mark_script_hooks(sol::state& lua) -> void;

/// What a reload did. The names, such as `iuse_functions.BANDAGE`, need a restart.
struct reload_notes {
    /// How many mods ran their scripts.
    int mods = 0;
    /// New ones, which JSON could not find when it loaded.
    std::vector<std::string> added;
    /// Gone, or no longer the same kind of value. The old code stays.
    std::vector<std::string> kept;
};

/// Runs `preload.lua` and `main.lua` of the mods again and replaces what they registered. If a
/// script fails, everything stays as it was and the error is thrown on.
auto reload_mods(lua_state& state) -> reload_notes;

} // namespace cata
