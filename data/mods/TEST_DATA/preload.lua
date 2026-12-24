-- Monster attacks for tests/lua_monster_attack_test.cpp.
game.monster_attack_functions["test_lua_attack"] = function(params)
  params.monster:set_value("test_lua_attack", "ran")
  return true
end

game.monster_attack_functions["test_lua_attack_refuses"] = function() return false end

game.monster_attack_functions["test_lua_attack_fails"] = function() error("broken test attack") end

-- The engine checks the conditions, so the function runs only when they hold.
game.monster_attack_functions["test_lua_attack_when"] = {
  when = { target_adjacent = true, without_effect = "downed" },
  attack = function(params)
    params.monster:set_value("test_lua_attack_when", "ran")
    return true
  end,
}

-- A later mod replaces an attack, and can still call the one it replaces.
local dance = game.monster_attack_functions["DANCE"]
game.monster_attack_functions["DANCE"] = function(params)
  params.monster:set_value("test_dance", "replaced")
  return dance(params)
end

-- For tests/lua_monster_death_test.cpp.
---@param params MonsterDeathParams
game.monster_death_functions["test_lua_death"] = function(params)
  params.monster:set_value("test_lua_death", params.killer and params.killer:get_name() or "nobody")
end
game.monster_death_functions["test_lua_death_fails"] = function() error("broken test death") end

-- For tests/mcp/lua_traps_test.cpp. Each callback notes whom it got.
local note_target = function(name)
  ---@param params ItrapParams
  return function(params)
    _G.test_trap_calls = (_G.test_trap_calls or "") .. name .. ":" .. (params.target and "someone" or "nobody") .. " "
    return true
  end
end
game.itrap_functions["tr_test_lua_table"] = {
  can_trigger = note_target("can"),
  on_trigger = note_target("on"),
  on_trigger_aftermath = note_target("after"),
}

-- For tests/mcp/lua_reload_test.cpp. Each callback notes that it ran.
---@generic T
---@param what string
---@param result T
---@return fun(): T
local note_run = function(what, result)
  return function()
    _G.reload_test_ran = what .. ":old"
    return result
  end
end
require("reload_counter")
game.iuse_functions["test_reload"] = note_run("use", 0)
game.examine_functions["test_reload"] = note_run("examine", nil)
game.activity_functions["test_reload"] = note_run("activity", nil)
game.itrap_functions["test_reload"] = note_run("trap", true)
game.monster_attack_functions["test_reload"] = note_run("attack", true)
game.iuse_functions["test_use_options"] = require("use_options")
-- A test edits this file by setting this code.
if _G.reload_test_code then _G.reload_test_run(_G.reload_test_code) end
