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
