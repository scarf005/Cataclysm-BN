#include "avatar.h"
#include "calendar.h"
#include "cata_utility.h"
#include "catalua.h"
#include "catalua/catalua_impl.h"
#include "catalua/lua_reload.h"
#include "catalua/lua_use_options.h"
#include "catalua_sol.h"
#include "catch/catch.hpp"
#include "client_screen_support.h"
#include "debug.h"
#include "engine_client/engine_client_contract.h"
#include "engine_client/engine_client_world.h"
#include "engine_client/item_actions.h"
#include "game_client/client_interaction.h"
#include "game_client/client_memory.h"
#include "init.h"
#include "item.h"
#include "item_factory.h"
#include "itype.h"
#include "iuse.h"
#include "iuse_actor.h"
#include "json.h"
#include "map/map.h"
#include "monster.h"
#include "npc.h"
#include "player_helpers.h"
#include "state_helpers.h"
#include "translations.h"
#include "type_id.h"
#include "units.h"

#include <algorithm>
#include <memory>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace {

const auto use_name = std::string("test_use_options");

auto lua() -> sol::state& { return DynamicDataLoader::get_instance().lua->lua; }

/// What the functions of the test use note.
auto seen() -> sol::table { return lua()["test_use_options"]; }

/// What the function of the test use that ran last noted.
auto last_run() -> std::string {
    const auto ran = seen()["ran"].get_or(std::string("nothing"));
    seen()["ran"] = sol::lua_nil;
    return ran;
}

auto actor_of(const std::string& id) -> const iuse_actor& {
    const auto* const use = itype_id(id)->get_use(use_name);
    REQUIRE(use != nullptr);
    return *use->get_actor_ptr();
}

auto run_use(const std::string& id) -> std::string {
    auto& you = get_avatar();
    auto it = item::spawn(id);
    CHECK(actor_of(id).use(you, *it, false, you.bub_pos()) == 0);
    return last_run();
}

auto info_of(const std::string& id) -> std::vector<iteminfo> {
    auto lines = std::vector<iteminfo>{};
    itype_id(id)->get_use(use_name)->dump_info(*item::spawn(id), lines);
    return lines;
}

/// Loads a use from a list, as in a file of a mod, on a copy, so that no item changes. The text of
/// an object is lost if nothing follows it in the file.
auto load_copy(const iuse_actor& from, const std::string& json) -> std::unique_ptr<iuse_actor> {
    auto stream = std::istringstream("[" + json + "]");
    auto jsin = JsonIn(stream, "data/mods/some_mod/items.json");
    auto actor = from.clone();
    jsin.start_array();
    actor->load(jsin.get_object());
    return actor;
}

auto load_use(const std::string& json) -> std::unique_ptr<iuse_actor> {
    return load_copy(actor_of("test_use_options_short"), json);
}

} // namespace

/// Keep just the elements, as the bomb, purifier and trap scripts do. Collect the source
/// lists twice before reading any of the saved values.
TEST_CASE("Lua can keep ammo, mutations and tiles after collection", "[lua][lua_gc_values]") {
    clear_all_state();
    const auto cleanup = on_out_of_scope([] { clear_all_state(); });
    auto& you = get_avatar();
    you.clear_mutations();
    you.set_mutation(trait_id("TEST_PURIFIABLE_FANGS"));
    auto drone = monster(mtype_id("mon_test_bomb_drone"));
    drone.ammo = {{itype_id("test_grenade_act"), 1}};
    const auto script = lua().load(R"(
        local drone, who = ...
        local bomb = drone:pick_bombs({ count = 1 })[1]
        local mutation = who:get_unlocked_mutations()[1]
        local tile = gapi.get_map():points_in_radius(who:get_pos_ms(), 0)[1]
        collectgarbage("collect")
        collectgarbage("collect")
        who:purify()
        return bomb:str(), mutation:str(), tile == who:get_pos_ms()
    )");
    REQUIRE(script.valid());
    const auto result = sol::protected_function(script)(&drone, &you);
    REQUIRE(result.valid());
    CHECK(result.get<std::string>(0) == "test_grenade_act");
    CHECK(result.get<std::string>(1) == "TEST_PURIFIABLE_FANGS");
    CHECK(result.get<bool>(2));
    CHECK_FALSE(you.has_trait(trait_id("TEST_PURIFIABLE_FANGS")));
}

/// A mod can replace just the use function. Register it in a separate factory and load an item
/// from JSON so the inventory and NPC queries exercise the same casts as in the game.
TEST_CASE(
    "function overrides keep the native item queries",
    "[lua][lua_use_options][lua_iuse_override]") {
    clear_all_state();
    const auto cleanup = on_out_of_scope([] { clear_all_state(); });
    auto factory = Item_factory();
    {
        const auto game = lua()["game"].get<sol::table>();
        const auto restore = on_out_of_scope([&] { lua()["game"] = game; });
        auto isolated = lua().create_table_with("cata_internal", game["cata_internal"]);
        for (const auto& table : cata::callback_tables) {
            isolated[table.name] = lua().create_table();
        }
        lua()["game"] = isolated;
        lua().script(R"(
            game.iuse_functions.holster = function(p) return p.options.multi end
            game.iuse_functions.bandolier = function(p) return p.options.draw_cost end
            game.iuse_functions.explosion = function(p) return p.options.fields_radius end
        )");
        cata::reg_lua_icallback_actors(*DynamicDataLoader::get_instance().lua, factory);
    }
    auto& you = get_avatar();
    const auto load_item = [&](const std::string& action) {
        auto stream = std::istringstream(
            R"([{"type":"GENERIC","id":"test_override","name":"test item","symbol":"*","color":"white",
                "description":"","use_action":)"
            + action + "}]");
        auto jsin = JsonIn(stream, "data/mods/some_mod/items.json");
        jsin.start_array();
        factory.load_generic(jsin.get_object(), "some_mod");
        factory.finalize();
        const auto items = factory.find([](const itype& type) {
            return type.get_id() == itype_id("test_override");
        });
        REQUIRE(items.size() == 1);
        REQUIRE(items.front()->use_methods.size() == 1);
        return item::spawn(items.front());
    };
    SECTION("holster") {
        const auto holder = load_item(
            R"({"type":"holster","max_volume":"1 L","min_volume":"250 ml","skills":["pistol"]})");
        const auto* actor = dynamic_cast<const holster_actor*>(
            holder->type->use_methods.at("holster").get_actor_ptr());
        REQUIRE(actor);
        CHECK(actor->use(you, *holder, false, you.bub_pos()) == 1);
        CHECK(holder->get_total_capacity() == 1000_ml);
        auto gun = item::spawn("glock_19");
        REQUIRE(holder->can_holster(*gun));
        CHECK_FALSE(actor->store(you, *holder, std::move(gun)));
        REQUIRE_FALSE(holder->contents.empty());
        CHECK(holder->contents.front().typeId() == itype_id("glock_19"));
    }
    SECTION("bandolier") {
        const auto belt = load_item(R"({"type":"bandolier","capacity":17,"ammo":"223"})");
        const auto* actor = dynamic_cast<const bandolier_actor*>(
            belt->type->use_methods.at("bandolier").get_actor_ptr());
        REQUIRE(actor);
        CHECK(actor->use(you, *belt, false, you.bub_pos()) == 100);
        CHECK(belt->ammo_capacity() == 17);
        CHECK(belt->get_total_capacity() > 0_ml);
        auto& person = spawn_npc(you.bub_pos() + point_east, "test_talker");
        clear_character(person);
        auto rounds = item::spawn("test_kit_round", calendar::turn, 20);
        REQUIRE(belt->can_put_in_bandolier(*rounds));
        person.i_add(std::move(rounds));
        REQUIRE(actor->reload(person, *belt));
        CHECK(belt->ammo_remaining() == 17);
    }
    SECTION("explosion") {
        const auto bomb = load_item(R"({"type":"explosion","explosion":{"damage":70,"radius":4}})");
        const auto* actor = dynamic_cast<const explosion_iuse*>(
            bomb->type->use_methods.at("explosion").get_actor_ptr());
        REQUIRE(actor);
        CHECK(actor->use(you, *bomb, false, you.bub_pos()) == -1);
        CHECK(actor->explosion.safe_range() == 5);
    }
}

/// Two items share the function and differ in JSON. An item made with copy-from has the options of
/// its base, and one that only names the use has the defaults.
TEST_CASE("each item gives its options to a Lua use", "[lua][lua_use_options]") {
    clear_all_state();
    const auto reads = seen()["reads"].get<int>();

    CHECK(run_use("test_use_options_short") == "use:short:90 s:150 kg:2");
    CHECK(run_use("test_use_options_long") == "use:long:7200 s:2 kg:1");
    CHECK(run_use("test_use_options_short") == "use:short:90 s:150 kg:2");
    CHECK(run_use("test_use_options_copied") == "use:short:90 s:150 kg:2");
    CHECK(run_use("test_use_options_named") == "use:default:60 s:2 kg:0");
    CHECK(actor_of("test_use_options_long").get_name() == "Use for long");

    // `read` ran while the JSON loaded, and not again.
    CHECK(seen()["reads"].get<int>() == reads);
}

TEST_CASE("every function of a Lua use gets its options", "[lua][lua_use_options]") {
    clear_all_state();
    auto& you = get_avatar();
    const auto& actor = actor_of("test_use_options_short");
    auto it = item::spawn("test_use_options_short");

    CHECK(actor.use(you, *it, true, you.bub_pos()) == 0);
    CHECK(last_run() == "tick:short:90 s:150 kg:2");
    CHECK(actor.can_use(you, *it, false, you.bub_pos()).success());
    CHECK(last_run() == "can_use:short:90 s:150 kg:2");

    const auto refused = item::spawn("test_use_options_refused");
    const auto answer =
        actor_of("test_use_options_refused").can_use(you, *refused, false, you.bub_pos());
    CHECK_FALSE(answer.success());
    CHECK(answer.str() == "not with this note");

    const auto lines = info_of("test_use_options_long");
    REQUIRE(lines.size() == 2);
    CHECK(lines[0].sType == "DESCRIPTION");
    CHECK(lines[0].sName == "Note: long");
    CHECK(lines[0].sValue == "-999");
    CHECK(lines[1].sType == "TOOL");
    CHECK(lines[1].sName == "Seconds: ");
    CHECK(lines[1].dValue == 7200);
    CHECK(lines[1].bLowerIsBetter);
    CHECK(lines[1].bNewLine);
}

/// A misspelt option must not pass in silence. The report names the file, the use and the option,
/// and the rest of the item still loads.
TEST_CASE("an unknown option of a Lua use is reported", "[lua][lua_use_options]") {
    clear_all_state();
    auto actor = std::unique_ptr<iuse_actor>{};
    const auto text = capture_debugmsg_during([&] {
        actor = load_use(R"({"type": "test_use_options", "note": "kept", "durration": "1 h"})");
    });
    CHECK_THAT(text, Catch::Contains("use action 'test_use_options' has no option 'durration'"));
    CHECK_THAT(text, Catch::Contains("data/mods/some_mod/items.json"));
    CHECK_FALSE(text.contains("'note'"));

    auto& you = get_avatar();
    auto it = item::spawn("test_use_options_short");
    actor->use(you, *it, false, you.bub_pos());
    CHECK(last_run() == "use:kept:60 s:2 kg:0");
}

/// A value that `read` refuses stops the load, as a wrong value does for a use in C++.
TEST_CASE("a wrong option of a Lua use names its use and its file", "[lua][lua_use_options]") {
    const auto value = GENERATE(as<std::string>{}, "5 parsecs", "soon", "");
    CAPTURE(value);
    CHECK_THROWS_WITH(
        load_use(R"({"type": "test_use_options", "duration": ")" + value + R"("})"),
        Catch::Contains("use action 'test_use_options'")
            && Catch::Contains("\"" + value + "\" is not a quantity")
            && Catch::Contains("data/mods/some_mod/items.json"));
}

/// The name from an option comes before the text of the menu, which stays without one.
TEST_CASE("a Lua use names itself from an option", "[lua][lua_use_options]") {
    const auto plain = load_use(R"({"type": "test_use_options"})");
    plain->set_name(no_translation("Use it"));
    CHECK(plain->get_name() == "Use it");
    const auto labeled = load_use(R"({"type": "test_use_options", "label": "Arm it"})");
    labeled->set_name(no_translation("Use it"));
    CHECK(labeled->get_name() == "Arm it");
}

/// A use without `read` knows no options.
TEST_CASE("a Lua use without `read` takes no options", "[lua][lua_use_options]") {
    const auto* const use = itype_id("test_reload_item")->get_use("test_reload");
    REQUIRE(use != nullptr);
    const auto load = [&](const std::string& json) {
        return capture_debugmsg_during([&] { load_copy(*use->get_actor_ptr(), json); });
    };
    CHECK(load(R"({"type": "test_reload", "menu_text": "Try", "//": "note"})").empty());
    CHECK_THAT(load(R"({"type": "test_reload", "duration": "1 h"})"),
               Catch::Contains("use action 'test_reload' has no option 'duration'"));
}

/// A reload brings a new function and does not read JSON, so the options must stay.
TEST_CASE("a Lua reload keeps the options of a use", "[lua][lua_use_options][lua_reload]") {
    clear_all_state();
    const auto undo = on_out_of_scope([] {
        lua()["reload_test_code"] = sol::lua_nil;
        cata::reload_lua_code();
        clear_all_state();
    });
    lua()["reload_test_run"] = [](const std::string& text) { lua().script(text); };
    lua()["reload_test_code"] = R"(
        game.iuse_functions["test_use_options"].use = function(params)
            _G.test_use_options.ran = "new:" .. params.options.note
            return 0
        end)";
    CHECK(capture_debugmsg_during([] { cata::reload_lua_code(); }).empty());
    CHECK(run_use("test_use_options_short") == "new:short");
    CHECK(run_use("test_use_options_long") == "new:long");
    CHECK(run_use("test_use_options_named") == "new:default");
}

/// Rules in C++ that need an option of a use read it here once the use is Lua.
TEST_CASE("C++ and other Lua code read the options of a use", "[lua][lua_use_options]") {
    const auto texts =
        [](const std::string& id, const std::string& action, const std::string& option) {
            return cata::use_option_texts(
                {.type = *itype_id(id), .action = action, .option = option});
        };
    using list = std::vector<std::string>;
    CHECK(texts("test_use_options_short", use_name, "note") == list{"short"});
    CHECK(texts("test_use_options_short", use_name, "targets")
          == list{"mon_zombie", "mon_test_reload"});
    CHECK(texts("test_use_options_named", use_name, "note") == list{"default"});
    CHECK(texts("test_use_options_countdown", use_name, "note") == list{"countdown"});
    CHECK(texts("test_use_options_short", use_name, "nonsense").empty());
    CHECK(texts("test_use_options_short", "transform", "target").empty());
    CHECK(texts("test_rock", use_name, "note").empty());

    lua().script(R"(
        local options = ItypeId.new("test_use_options_long"):obj():get_use_options("test_use_options")
        _G.test_use_options.ran = options.note .. ":" .. options.duration:to_minutes()
        _G.test_use_options.none = ItypeId.new("test_rock"):obj():get_use_options("test_use_options") == nil)");
    CHECK(last_run() == "long:120");
    CHECK(seen()["none"].get<bool>());
}

/// The use of a countdown shows what happens at its end, with the same values and colors.
TEST_CASE("Lua reads the lines of a use and can show them again", "[lua][lua_use_options]") {
    clear_all_state();
    auto it = item::spawn("test_use_options_countdown");
    auto get_info =
        lua()
            .script("return function(it, action) return it:get_use_info(action) end")
            .get<sol::protected_function>();
    const sol::table lines = get_info(&*it, use_name);
    REQUIRE(lines.size() == 2);

    auto shown = std::vector<iteminfo>{};
    cata::add_info_lines(lines, shown);
    auto wanted = std::vector<iteminfo>{};
    it->type->countdown_action.dump_info(*it, wanted);
    REQUIRE(shown.size() == wanted.size());
    for (auto i = std::size_t{0}; i < shown.size(); ++i) {
        CAPTURE(i);
        CHECK(shown[i].sType == wanted[i].sType);
        CHECK(shown[i].sName == wanted[i].sName);
        CHECK(shown[i].sValue == wanted[i].sValue);
        CHECK(shown[i].bNewLine == wanted[i].bNewLine);
        CHECK(shown[i].bLowerIsBetter == wanted[i].bLowerIsBetter);
    }

    const sol::table none = get_info(&*it, "nonsense");
    CHECK(none.empty());
}

/// A client activates an item that has several uses, and gets a menu of those that it can choose.
TEST_CASE("the menu of an item lists the uses to choose from", "[lua][lua_use_options][client]") {
    clear_all_state();
    auto& you = get_avatar();
    // Clearing the state asks questions while a screen is up.
    const auto cleanup = on_out_of_scope([] {
        game_client::memory::set_input_provider({});
        clear_all_state();
    });
    auto& carried = you.i_add(item::spawn("test_use_options_menu"));
    const auto stacks = engine_client::world::item_stacks(get_map(), you);
    const auto stack =
        std::ranges::find(stacks.inventory, "test_use_options_menu", [](const auto& each) {
            return each.row.appearance.id.value_or("");
        });
    REQUIRE(stack != stacks.inventory.end());

    const auto screen = client_screen_test::screen_guard{};
    auto labels = std::vector<std::string>{};
    const auto activate_and_choose = [&](const std::string& label) {
        client_screen_test::open_screen(
            [&] {
                CHECK(engine_client::run_item_operation(
                    {.verb = engine_client::item_verb::act,
                     .item_id = stack->row.id,
                     .action_id = "ACTIVATE"}));
            },
            [&](const client_screen_test::snapshot_t& menu) {
                labels.clear();
                for (const auto& choice : menu.choices) { labels.push_back(choice.label); }
                const auto chosen =
                    std::ranges::find(menu.choices, label, &game_client::interaction_choice::label);
                return chosen == menu.choices.end()
                         ? client_screen_test::cancel(menu)
                         : client_screen_test::choose(menu, chosen->id);
            });
    };

    activate_and_choose("");
    CHECK(labels == std::vector<std::string>{"Arm the test item", "Try the test item"});
    CHECK_FALSE(carried.is_active());

    // The entry after the hidden one runs its own use.
    seen()["ran"] = sol::lua_nil;
    activate_and_choose("Try the test item");
    CHECK(last_run().starts_with("use:chosen:"));
    CHECK_FALSE(carried.is_active());

    activate_and_choose("Arm the test item");
    CHECK(carried.is_active());
}
