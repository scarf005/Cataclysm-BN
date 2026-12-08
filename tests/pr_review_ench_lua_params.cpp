#include "avatar.h"
#include "catalua.h"
#include "catalua/catalua_impl.h"
#include "catalua_sol.h"
#include "catch/catch.hpp"
#include "enchantments/enchantment_condition.h"
#include "init.h"
#include "item.h"
#include "state_helpers.h"

TEST_CASE("lua enchantment conditions receive condition_parameters",
          "[pr_review_ench_lua_params]") {
    clear_all_state();
    sol::state& lua = DynamicDataLoader::get_instance().lua->lua;
    sol::protected_function fn = lua.script(
        "return function(p) local c = p.condition_parameters; "
        "return c ~= nil and c['key'] == 'value' end");
    enchantment_condition_lua cond("test_cond", sol::protected_function(fn),
                                   sol::protected_function(fn), sol::protected_function(fn),
                                   sol::protected_function(fn));
    const cond_params params{{"key", "value"}};
    avatar& you = get_avatar();
    item& it = *item::spawn_temporary("test_rock");
    CHECK(cond.check_generic_condition(true, params));
    CHECK(cond.check_character_condition(you, true, params));
    CHECK(cond.check_item_condition(it, params));
    CHECK(cond.check_item_character_condition(you, it, params));
}
