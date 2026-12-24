-- Monster attacks for tests/lua_monster_attack_test.cpp.
game.monster_attack_functions["test_lua_attack"] = function(params)
  params.monster:set_value("test_lua_attack", "ran")
  return true
end

game.monster_attack_functions["test_lua_attack_refuses"] = function() return false end

game.monster_attack_functions["test_lua_attack_fails"] = function() error("broken test attack") end

-- A later mod replaces an attack, and can still call the one it replaces.
local dance = game.monster_attack_functions["DANCE"]
game.monster_attack_functions["DANCE"] = function(params)
  params.monster:set_value("test_dance", "replaced")
  return dance(params)
end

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
