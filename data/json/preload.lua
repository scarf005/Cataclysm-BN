gdebug.log_info("bn: preloaded.")

local mod = game.mod_runtime[game.current_mod]
local storage = game.mod_storage[game.current_mod]

mod.storage = storage

-- itrap_functions must be registered during preload: reg_lua_icallback_actors
-- runs before main.lua and trap JSON resolves lua callbacks at load time.
require("lua/traps")
for name, action in pairs(require("lua/trap_actions")) do
  game.itrap_functions[name] = action
end

game.iuse_functions["VOLTMETER"] = function(...) return mod.voltmeter.menu(...) end
game.iuse_functions["sonar_scan"] = function(...) return mod.sonar_scan(...) end
---@param params ItemUseParams
game.iuse_functions["CORRUPTED_FILE"] = function(params) return mod.corrupted_file.open(params) end
game.iuse_functions["ARTIFACT_ANALYZER"] = function(...) return mod.artifact_analyzer.menu(...) end
game.iuse_functions["OBJ_VAR_VIEWER"] = function(...) return mod.item_var_viewer.menu(...) end
game.examine_functions["PLUMBING_SHOWER_EXAMINE"] = function(...) mod.plumbing.examine_shower(...) end
game.examine_functions["PLUMBING_BATHTUB_EXAMINE"] = function(...) mod.plumbing.examine_bathtub(...) end
game.activity_functions["PLUMBING_FINISH_WASH"] = function(...) mod.plumbing.finish_wash(...) end
local butchery = require("lua/activities/butchery")
for _, functions in ipairs({
  require("lua/activities"),
  butchery.activities,
  require("lua/activities/gear"),
  require("lua/activities/operation"),
  require("lua/activities/repair"),
  require("lua/activities/study"),
  require("lua/activities/tasks"),
}) do
  for name, activity in pairs(functions) do
    game.activity_functions[name] = activity
  end
end
game.menu_functions["BUTCHERY"] = butchery.menu
for _, file in ipairs({
  "lua/examine",
  "lua/examine_atm",
  "lua/examine_autodoc",
  "lua/examine_controls",
  "lua/examine_food",
  "lua/examine_ledges",
  "lua/examine_machines",
  "lua/examine_plants",
  "lua/examine_shop",
  "lua/examine_tiles",
  "lua/examine_kegs",
  "lua/examine_locks",
  "lua/examine_stations",
}) do
  for name, examine in pairs(require(file)) do
    game.examine_functions[name] = examine
  end
end
for name, harvest in pairs(require("lua/harvests")) do
  game.harvest_functions[name] = harvest
end
game.examine_checks["jump_over_tile"] = require("lua/jump").can_jump
for name, attack in pairs(require("lua/monster_attacks")) do
  game.monster_attack_functions[name] = attack
end
for name, death in pairs(require("lua/monster_deaths")) do
  game.monster_death_functions[name] = death
end
-- Native item queries still need the JSON defaults when a mod replaces a use with a function.
local iuse_readers = {}
game.cata_internal.iuse_readers = iuse_readers
for _, uses in ipairs({
  require("lua/iuse/items"),
  require("lua/iuse/mutagens"),
  require("lua/iuse/tile_work"),
  require("lua/iuse/flowerpots"),
  require("lua/iuse/multicooker"),
  require("lua/iuse/traps"),
  require("lua/iuse/gadgets"),
  require("lua/iuse/furniture_timers"),
  require("lua/iuse/genomes"),
  require("lua/iuse/camera").uses,
  require("lua/iuse/digital_reader").uses,
  require("lua/iuse/electronics").uses,
  require("lua/iuse/active_items"),
  require("lua/iuse/artifacts"),
  require("lua/iuse/cables"),
  require("lua/iuse/devices"),
  require("lua/iuse/explosives"),
  require("lua/iuse/grids"),
  require("lua/iuse/overmap"),
  require("lua/iuse/remote_controls"),
  require("lua/iuse/kits"),
  require("lua/iuse/noise"),
  require("lua/iuse/spells"),
  require("lua/iuse/training"),
  require("lua/iuse/doses"),
  require("lua/iuse/bionics"),
  require("lua/iuse/guns"),
  require("lua/iuse/inscriptions"),
  require("lua/iuse/paint"),
  require("lua/iuse/dimensions"),
  require("lua/iuse/heal"),
  require("lua/iuse/wounds"),
  require("lua/iuse/repair"),
  require("lua/iuse/sewing"),
  require("lua/iuse/furniture"),
  require("lua/iuse/transform"),
  require("lua/iuse/deploy_monster"),
  require("lua/iuse/firestarter"),
  require("lua/iuse/holsters"),
}) do
  for name, use in pairs(uses) do
    game.iuse_functions[name] = use
    if type(use) == "table" then iuse_readers[name] = use.read end
  end
end
game.bionic_functions["bio_minirose"] = { on_activate = function(...) mod.minirose.on_activate(...) end }

gapi.add_on_every_x_hook(TimeDuration.from_turns(1), function(...)
  if not mod.needs_trait_tick() then return end
  if mod.on_nyctophobia_tick then mod.on_nyctophobia_tick(...) end
  if mod.on_morale_traits_tick then mod.on_morale_traits_tick(...) end
end)

gapi.add_on_every_x_hook(TimeDuration.from_turns(300), function(...)
  if mod.on_clutter_intolerant_tick then mod.on_clutter_intolerant_tick(...) end
end)

for _, hook in ipairs({ "on_control_npc", "on_game_load", "on_game_started" }) do
  game.add_hook(hook, function() mod.forget_trait_tick() end)
end
game.add_hook("on_character_try_move", function(...) return mod.on_character_try_move(...) end)
game.add_hook("on_elevator_try_use", function(...) return mod.robofac.on_elevator_try_use(...) end)
game.add_hook("on_dialogue_end", function(...) return mod.robofac.authorize_hub01_after_dialogue(...) end)
game.add_hook("on_mission_end", function(...) return mod.robofac.authorize_hub01_after_mission(...) end)
game.add_hook("on_npc_spawn", function(...) return mod.robofac.authorize_hub01_security(...) end)
game.add_hook("on_npc_loaded", function(...) return mod.robofac.authorize_hub01_security(...) end)
game.add_hook("on_monster_spawn", function(...) return mod.robofac.authorize_hub01_turret(...) end)
game.add_hook("on_monster_loaded", function(...) return mod.robofac.authorize_hub01_turret(...) end)
game.add_hook("on_craft_result", function(...)
  mod.cooking.on_craft_result(...)
  mod.spray_can.on_craft_result(...)
end)
game.add_hook("on_explosion_start", function(...) return mod.nuclear_tear.on_explosion(...) end)
game.add_hook("on_character_death", function(...) return mod.minirose.on_character_death(...) end)
game.add_hook("on_character_try_wear", function(...) return mod.wool.on_character_try_wear(...) end)

-- Mapgen
game.mapgen_functions["slimepit"] = function(...) return mod.slimepit.draw(...) end
game.mapgen_functions["lab"] = function(...) return mod.lab.draw(...) end
game.mapgen_functions["lab_ice"] = function(...) return mod.lab.ice_draw(...) end

-- Enchanter
game.enchanter_can_use_on["cvd_machine"] = function(...) return mod.cvd_machine.can_use_on(...) end

game.add_hook("on_make_mapgen_factory_list", function(params)
  params.results:insert(#params.results + 1, "lab_1side")
  params.results:insert(#params.results + 1, "lab_4side")
  params.results:insert(#params.results + 1, "lab_4side_filler")
  params.results:insert(#params.results + 1, "lab_finale_1level")
  params.results:insert(#params.results + 1, "lab_1side_ice")
  params.results:insert(#params.results + 1, "lab_finale_1level_ice")
end)

game.examine_functions["ORE_SMELTER_EMPTY"] = function(...) mod.ore_smelter.examine_empty(...) end
game.examine_functions["ORE_SMELTER_FULL"] = function(...) mod.ore_smelter.examine_full(...) end
