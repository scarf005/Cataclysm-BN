#include "catalua/lua_reload.h"

#include "catalua.h"
#include "catalua/catalua_impl.h"
#include "catalua/lua_action_menu.h"
#include "catalua/lua_sidebar_widgets.h"
#include "catalua_hooks.h"
#include "catalua_sol.h"
#include "enchantments/enchantment_condition.h"
#include "init.h"
#include "mod_manager.h"
#include "panels.h"
#include "worldfactory.h"

#include <algorithm>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <ranges>
#include <utility>

namespace cata {

namespace {

/// Makes the copy for live_functions. An entry is a function, or a table with functions in it.
constexpr auto live_functions_source = R"lua(
local table_name = ...
local game = game

local function current(key, field)
  return function(...)
    local entry = game[table_name][key]
    if field then entry = entry[field] end
    return entry(...)
  end
end

local live = {}
for key, entry in pairs(game[table_name]) do
  if type(entry) == "function" then
    live[key] = current(key)
  elseif type(entry) == "table" then
    live[key] = {}
    for field, part in pairs(entry) do
      live[key][field] = type(part) == "function" and current(key, field) or part
    end
  else
    live[key] = entry
  end
end
return live
)lua";

auto is_function(const sol::object& value) -> bool {
    return value.get_type() == sol::type::function;
}

auto clear(sol::table& contents) -> void {
    auto keys = std::vector<sol::object>{};
    for (const auto& [key, value] : contents) { keys.push_back(key); }
    for (const auto& key : keys) { contents.raw_set(key, sol::lua_nil); }
}

auto add_all(sol::table& into, const sol::table& from) -> void {
    for (const auto& [key, value] : from) { into.raw_set(key, value); }
}

auto copy_of(sol::state& lua, const sol::table& from) -> sol::table {
    auto copy = lua.create_table();
    add_all(copy, from);
    return copy;
}

/// A table and what was in it. Scripts keep references to the table, so it stays the same one.
struct saved_table {
    sol::table where;
    sol::table contents;

    auto restore() -> void {
        clear(where);
        add_all(where, contents);
    }
};

/// Everything that the scripts of mods set up.
struct lua_code {
    std::map<std::string_view, sol::table> callbacks;
    sol::table hooks;
    sol::table script_hooks;
    std::vector<on_every_x_hooks> timers;
    std::vector<saved_table> runtime;
    std::vector<saved_table> storage;
    saved_table modules;
    std::vector<lua_action_menu::entry> actions;
    std::vector<lua_sidebar_widgets::widget_entry> widgets;
    decltype(enchantment_condition::condition_functions) conditions;
};

auto game_table(sol::state& lua) -> sol::table { return lua.globals()["game"]; }

auto internal_table(sol::state& lua) -> sol::table { return game_table(lua)["cata_internal"]; }

auto timers_of(sol::state& lua) -> std::vector<on_every_x_hooks>& {
    return internal_table(lua)["on_every_x_hooks"];
}

/// The table of each mod in `mod_runtime` or `mod_storage`.
auto save_mod_tables(sol::state& lua, const std::string& name) -> std::vector<saved_table> {
    auto saved = std::vector<saved_table>{};
    const auto tables = internal_table(lua).get<sol::table>(name);
    const auto mods = internal_table(lua).get<sol::table>("active_mods");
    // The list of tables is read-only for scripts, so it also holds the functions that make it so.
    for (auto i = size_t{1}; i <= mods.size(); ++i) {
        const auto where = tables.get<sol::table>(mods.get<std::string>(i));
        saved.push_back({.where = where, .contents = copy_of(lua, where)});
    }
    return saved;
}

auto save_code(sol::state& lua) -> lua_code {
    const auto game = game_table(lua);
    const auto modules = lua["package"]["loaded"].get<sol::table>();
    auto saved = lua_code{
        .callbacks = {},
        .hooks = game["hooks"],
        .script_hooks = internal_table(lua)["script_hooks"],
        .timers = timers_of(lua),
        .runtime = save_mod_tables(lua, "mod_runtime"),
        .storage = save_mod_tables(lua, "mod_storage"),
        .modules = {.where = modules, .contents = copy_of(lua, modules)},
        .actions = lua_action_menu::get_entries(),
        .widgets = lua_sidebar_widgets::get_widgets(),
        .conditions = enchantment_condition::condition_functions,
    };
    for (const auto& table : callback_tables) {
        saved.callbacks.emplace(table.name, game.get<sol::table>(table.name));
    }
    return saved;
}

auto restore_code(sol::state& lua, lua_code& saved) -> void {
    auto game = game_table(lua);
    for (const auto& [name, functions] : saved.callbacks) { game[name] = functions; }
    game["hooks"] = saved.hooks;
    internal_table(lua)["script_hooks"] = saved.script_hooks;
    timers_of(lua) = std::move(saved.timers);
    for (auto& table : saved.runtime) { table.restore(); }
    for (auto& table : saved.storage) { table.restore(); }
    saved.modules.restore();
    lua_action_menu::set_entries(std::move(saved.actions));
    lua_sidebar_widgets::set_widgets(std::move(saved.widgets));
    panel_manager::get_manager().sync_lua_panels();
    enchantment_condition::condition_functions = std::move(saved.conditions);
}

/// Empties what the scripts fill.
auto start_fresh(lua_state& state) -> void {
    auto game = game_table(state.lua);
    for (const auto& table : callback_tables) { game[table.name] = state.lua.create_table(); }
    define_hooks(state);
    timers_of(state.lua).clear();
    lua_action_menu::clear_entries();
    lua_sidebar_widgets::clear_widgets();
    auto modules = state.lua["package"]["loaded"].get<sol::table>();
    clear(modules);
}

/// Adds the hooks that callbacks registered in the middle of the game. No script would do it again.
auto keep_later_hooks(sol::state& lua, const lua_code& old) -> void {
    const auto hooks = game_table(lua).get<sol::table>("hooks");
    for (const auto& [name, entries] : old.hooks) {
        auto list = hooks.get<sol::table>(name);
        const auto before = entries.as<sol::table>();
        for (auto i = size_t{1}; i <= before.size(); ++i) {
            const auto entry = before.raw_get<sol::object>(i);
            if (!old.script_hooks.raw_get_or(entry, false)) { list.add(entry); }
        }
    }

    auto& timers = timers_of(lua);
    for (auto timer : old.timers) {
        std::erase_if(timer.functions, [](const auto& function) { return function.from_script; });
        if (timer.functions.empty()) { continue; }
        const auto same = std::ranges::find(timers, timer.interval, &on_every_x_hooks::interval);
        if (same == timers.end()) {
            timers.push_back(std::move(timer));
        } else {
            std::ranges::copy(timer.functions, std::back_inserter(same->functions));
        }
    }
}

auto run_preload_scripts(lua_state& state, const std::vector<mod_id>& mods) -> void {
    for (const auto& mod : mods) {
        if (!mod.is_valid() || !mod->lua_api_version) { continue; }
        set_mod_being_loaded(state, mod);
        run_mod_preload_script(state, mod);
    }
}

/// Puts back each function that the new scripts did not register, and lists what needs a restart.
auto keep_missing(sol::state& lua, const lua_code& old) -> reload_notes {
    auto notes = reload_notes{};
    const auto game = game_table(lua);
    for (const auto& table : callback_tables) {
        const auto& before = old.callbacks.at(table.name);
        auto now = game.get<sol::table>(table.name);
        const auto label = [&](const sol::object& key) {
            return std::string{table.name} + "." + key.as<std::string>();
        };
        // The entries are copied, because the loops below change the tables that they read.
        for (const auto& [key, entry] : copy_of(lua, before)) {
            if (!key.is<std::string>()) { continue; }
            const auto fresh = now.raw_get<sol::object>(key);
            if (fresh.get_type() != entry.get_type()) {
                now.raw_set(key, entry);
                notes.kept.push_back(label(key));
                continue;
            }
            if (entry.get_type() != sol::type::table) { continue; }
            auto parts = fresh.as<sol::table>();
            for (const auto& [field, part] : copy_of(lua, entry.as<sol::table>())) {
                if (field.is<std::string>() && is_function(part)
                    && !is_function(parts.raw_get<sol::object>(field))) {
                    parts.raw_set(field, part);
                    notes.kept.push_back(label(key) + "." + field.as<std::string>());
                }
            }
        }
        if (!table.read_at_load) { continue; }
        for (const auto& [key, entry] : now) {
            if (!key.is<std::string>()) { continue; }
            const auto known = before.raw_get<sol::object>(key);
            if (known.get_type() == sol::type::lua_nil) {
                notes.added.push_back(label(key));
                continue;
            }
            if (entry.get_type() != sol::type::table) { continue; }
            const auto known_parts = known.as<sol::table>();
            for (const auto& [field, part] : entry.as<sol::table>()) {
                if (field.is<std::string>() && is_function(part)
                    && !is_function(known_parts.raw_get<sol::object>(field))) {
                    notes.added.push_back(label(key) + "." + field.as<std::string>());
                }
            }
        }
    }
    std::ranges::sort(notes.added);
    std::ranges::sort(notes.kept);
    return notes;
}

} // namespace

auto live_functions(sol::state& lua, const std::string& table) -> sol::table {
    const auto make =
        lua.load(live_functions_source, "live_functions").get<sol::protected_function>();
    auto made = make(table);
    check_func_result(made);
    return made;
}

auto mark_script_hooks(sol::state& lua) -> void {
    auto marked = lua.create_table();
    for (const auto& [name, entries] : game_table(lua).get<sol::table>("hooks")) {
        for (const auto& [index, entry] : entries.as<sol::table>()) { marked.raw_set(entry, true); }
    }
    internal_table(lua)["script_hooks"] = marked;
    for (auto& timer : timers_of(lua)) {
        for (auto& function : timer.functions) { function.from_script = true; }
    }
}

auto reload_mods(lua_state& state) -> reload_notes {
    auto& lua = state.lua;
    const auto& mods = world_generator->active_world->info->active_mod_order;
    auto old = save_code(lua);
    try {
        start_fresh(state);
        run_preload_scripts(state, mods);
        // A script sets the defaults of a new world here. This world has values already.
        for (auto& table : old.storage) { add_all(table.where, table.contents); }
        const auto count = init::load_main_lua_scripts(state, mods);
        keep_later_hooks(lua, old);
        auto notes = keep_missing(lua, old);
        notes.mods = count;
        clear_mod_being_loaded(state);
        return notes;
    } catch (...) {
        restore_code(lua, old);
        clear_mod_being_loaded(state);
        throw;
    }
}

} // namespace cata
