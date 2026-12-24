-- Counts how often it is loaded, for tests/mcp/lua_reload_test.cpp.
_G.reload_test_loads = (_G.reload_test_loads or 0) + 1
return {}
