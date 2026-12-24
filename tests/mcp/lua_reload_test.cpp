#include "avatar.h"
#include "calendar.h"
#include "cata_utility.h"
#include "catalua.h"
#include "catalua/catalua_impl.h"
#include "catalua/lua_reload.h"
#include "catalua_hooks.h"
#include "catalua_sol.h"
#include "catch/catch.hpp"
#include "debug.h"
#include "init.h"
#include "item.h"
#include "itype.h"
#include "map/map.h"
#include "map_helpers.h"
#include "monster.h"
#include "player_helpers.h"
#include "state_helpers.h"
#include "trap.h"
#include "type_id.h"

#include <algorithm>
#include <string>

namespace {

auto lua() -> sol::state& { return DynamicDataLoader::get_instance().lua->lua; }

/// Runs at the end of preload.lua of TEST_DATA from now on, like an edit of that file.
/// Scripts cannot compile text themselves.
auto edit(const std::string& code) -> void {
    lua()["reload_test_run"] = [](const std::string& text) { lua().script(text); };
    lua()["reload_test_code"] = code;
}

/// Undoes the edit when a test ends, also in the functions that the game uses.
auto undo_edit_later() {
    return on_out_of_scope([] {
        lua()["reload_test_code"] = sol::lua_nil;
        cata::reload_lua_code();
        clear_all_state();
    });
}

/// What the test callback that ran last left, such as "use:old".
auto last_run() -> std::string {
    const auto ran = lua()["reload_test_ran"].get_or(std::string{"nothing"});
    lua()["reload_test_ran"] = sol::lua_nil;
    return ran;
}

auto use_item() -> std::string {
    auto& you = get_avatar();
    auto it = item::spawn("test_reload_item");
    it->type->invoke(you, *it, you.bub_pos());
    return last_run();
}

auto examine() -> std::string {
    auto& you = get_avatar();
    const auto pos = you.bub_pos() + point_east;
    get_map().furn_set(pos, furn_id("f_test_reload"));
    get_map().examine(you, pos);
    return last_run();
}

auto set_off(const std::string& id) -> std::string {
    auto& you = get_avatar();
    get_map().trap_set(you.bub_pos(), trap_id(id));
    get_map().tr_at(you.bub_pos()).trigger(you.bub_pos(), &you, nullptr);
    return last_run();
}

auto start_activity() -> void {
    lua().script(R"(
        gapi.get_avatar():assign_lua_activity({
            type = ActivityTypeId.new("ACT_WAIT"),
            duration = TimeDuration.from_turns(0),
            on_finish = "test_reload",
        }))");
}

auto finish_activity() -> std::string {
    process_activity(get_avatar());
    return last_run();
}

auto hook_count(const std::string& name) -> int {
    return lua()["game"]["hooks"][name].get<sol::table>().size();
}

auto timers() -> std::vector<cata::on_every_x_hooks>& {
    return lua()["game"]["cata_internal"]["on_every_x_hooks"];
}

auto timer_count() -> int {
    return std::ranges::fold_left(timers(), 0, [](const int sum, const auto& timer) {
        return sum + static_cast<int>(timer.functions.size());
    });
}

constexpr auto new_functions = R"(
    game.iuse_functions["test_reload"] = function() _G.reload_test_ran = "use:new" return 0 end
    game.examine_functions["test_reload"] = function() _G.reload_test_ran = "examine:new" end
    game.activity_functions["test_reload"] = function() _G.reload_test_ran = "activity:new" end
    game.itrap_functions["test_reload"] = function() _G.reload_test_ran = "trap:new" return true end
    game.monster_attack_functions["test_reload"] = function() _G.reload_test_ran = "attack:new" return true end
    game.itrap_functions["tr_test_lua_table"].on_trigger = function() _G.reload_test_ran = "table:new" end
)";

} // namespace

/// Items, traps and monsters keep the function that they got while the JSON loaded. A reload must
/// reach them, and also a monster and an activity that were there before it.
TEST_CASE("a reload changes what content does", "[lua][lua_reload]") {
    clear_all_state();
    const auto undo = undo_edit_later();
    auto& mon = spawn_test_monster("mon_test_reload", get_avatar().bub_pos() + point(2, 0));
    const auto attack = [&] {
        mon.set_special_attack_cooldown("test_reload", 0);
        mon.clear_special_attack_budget();
        CHECK(mon.use_special_attack("test_reload"));
        return last_run();
    };
    CHECK(use_item() == "use:old");
    CHECK(examine() == "examine:old");
    CHECK(set_off("tr_test_reload") == "trap:old");
    CHECK(attack() == "attack:old");
    start_activity();

    const auto loads = lua()["reload_test_loads"].get<int>();
    edit(new_functions);
    CHECK(capture_debugmsg_during([] { cata::reload_lua_code(); }).empty());

    CHECK(finish_activity() == "activity:new");
    CHECK(use_item() == "use:new");
    CHECK(examine() == "examine:new");
    CHECK(set_off("tr_test_reload") == "trap:new");
    CHECK(set_off("tr_test_lua_table") == "table:new");
    CHECK(attack() == "attack:new");
    // A file that preload.lua requires must be read again too.
    CHECK(lua()["reload_test_loads"].get<int>() == loads + 1);
}

/// A file with a mistake must not take away what works. That holds when the mistake comes after
/// some functions were already registered, and for the hooks and the values of the mod.
TEST_CASE("a reload that fails changes nothing", "[lua][lua_reload]") {
    clear_all_state();
    const auto undo = undo_edit_later();
    const auto mistake = GENERATE(as<std::string>{}, "local = 1", "error('late mistake')");
    CAPTURE(mistake);
    const auto hooks = hook_count("on_game_load");
    const auto every = timer_count();
    auto mod = lua()["game"]["mod_runtime"]["test_data"].get<sol::table>();
    mod["value"] = "old";

    edit(std::string{new_functions} + R"(
        game.mod_runtime[game.current_mod].value = "new"
        game.add_hook("on_game_load", function() end)
        _G.reload_test_run([[)"
         + mistake + "]])");
    const auto message = capture_debugmsg_during([] { cata::reload_lua_code(); });

    CHECK_THAT(message, Catch::Contains("old Lua code still runs"));
    CHECK(use_item() == "use:old");
    CHECK(examine() == "examine:old");
    CHECK(set_off("tr_test_reload") == "trap:old");
    CHECK(hook_count("on_game_load") == hooks);
    CHECK(timer_count() == every);
    CHECK(mod["value"].get<std::string>() == "old");
    mod["value"] = sol::lua_nil;
}

/// A script registers its hooks each time it runs, also one that adds to the list itself. A hook
/// that a callback added in the middle of the game is not in any script, so it must survive.
TEST_CASE("hooks run once after two reloads", "[lua][lua_reload]") {
    clear_all_state();
    const auto undo = undo_edit_later();
    edit(R"(
        game.add_hook("on_game_save", function() _G.reload_test_hooks = _G.reload_test_hooks + 1 end)
        table.insert(game.hooks.on_game_save, function() _G.reload_test_listed = _G.reload_test_listed + 1 end)
        gapi.add_on_every_x_hook(TimeDuration.from_days(400), function() end)
    )");
    const auto undo_hooks = on_out_of_scope([] {
        lua().script(R"(
            local list = game.hooks.on_game_save
            for i = #list, 1, -1 do
              if type(list[i]) == "table" and list[i].mod_id == "<unknown>" then table.remove(list, i) end
            end)");
        std::erase_if(timers(), [](const auto& timer) { return timer.interval == 401_days; });
    });
    cata::reload_lua_code();
    lua().script(R"(
        game.add_hook("on_game_save", function() _G.reload_test_added = _G.reload_test_added + 1 end)
        gapi.add_on_every_x_hook(TimeDuration.from_days(401), function() end)
    )");
    const auto hooks = hook_count("on_game_save");
    const auto every = timer_count();

    cata::reload_lua_code();
    cata::reload_lua_code();

    CHECK(hook_count("on_game_save") == hooks);
    CHECK(timer_count() == every);
    lua()["reload_test_hooks"] = 0;
    lua()["reload_test_listed"] = 0;
    lua()["reload_test_added"] = 0;
    cata::run_hooks("on_game_save");
    CHECK(lua()["reload_test_hooks"].get<int>() == 1);
    CHECK(lua()["reload_test_listed"].get<int>() == 1);
    CHECK(lua()["reload_test_added"].get<int>() == 1);
}

/// JSON found its functions when it loaded. A name that is gone keeps its old code and is reported,
/// and so is a new name, which nothing can use yet.
TEST_CASE("a reload reports what needs a restart", "[lua][lua_reload]") {
    clear_all_state();
    const auto undo = undo_edit_later();
    edit(R"(
        game.iuse_functions["test_reload"] = nil
        game.iuse_functions["test_reload_new"] = function() return 0 end
        game.itrap_functions["tr_test_lua_table"].can_trigger = nil
        game.examine_functions["test_reload"] = {}
    )");
    const auto notes = cata::reload_mods(*DynamicDataLoader::get_instance().lua);
    CHECK(notes.added == std::vector<std::string>{"iuse_functions.test_reload_new"});
    CHECK(
        notes.kept
        == std::vector<std::string>{
            "examine_functions.test_reload", "itrap_functions.tr_test_lua_table.can_trigger",
            "iuse_functions.test_reload"});
    CHECK(use_item() == "use:old");
    CHECK(examine() == "examine:old");
}

/// preload.lua may set the values that a new world starts with. A reload in the middle of a game
/// must not put them back, because the storage is what the world saves.
TEST_CASE("a reload keeps what mods stored", "[lua][lua_reload]") {
    clear_all_state();
    const auto undo = undo_edit_later();
    auto storage = lua()["game"]["mod_storage"]["test_data"].get<sol::table>();
    storage["points"] = 5;
    edit(R"(
        game.mod_storage[game.current_mod].points = 0
        game.mod_storage[game.current_mod].level = 1
    )");
    cata::reload_lua_code();
    CHECK(storage["points"].get<int>() == 5);
    CHECK(storage["level"].get<int>() == 1);
    storage["points"] = sol::lua_nil;
    storage["level"] = sol::lua_nil;
}
