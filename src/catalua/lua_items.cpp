#include "catalua/lua_items.h"

#include "catalua_sol.h"
#include "item.h"

#include <utility>

auto cata::to_lua_items(const sol::this_state lua, std::vector<detached_ptr<item>> items)
    -> sol::table {
    auto list = sol::state_view(lua).create_table();
    for (auto& it : items) { list.add(std::move(it)); }
    return list;
}
