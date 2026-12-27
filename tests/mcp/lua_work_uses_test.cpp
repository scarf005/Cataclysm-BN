#include "avatar.h"
#include "calendar.h"
#include "catch/catch.hpp"
#include "craft/recipe_dictionary.h"
#include "game_client/client_memory.h"
#include "input.h"
#include "item.h"
#include "itype.h"
#include "iuse.h"
#include "map/field_type.h"
#include "map/map.h"
#include "map/mapdata.h"
#include "map_helpers.h"
#include "mcp/client_screen_support.h"
#include "monster.h"
#include "player_activity.h"
#include "player_helpers.h"
#include "recipe.h"
#include "requirements.h"
#include "state_helpers.h"
#include "type_id.h"

#include <string>
#include <utility>
#include <vector>

namespace {

auto start_state() -> avatar& {
    clear_all_state();
    calendar::turn = calendar::turn_zero + 12_hours;
    return get_avatar();
}

auto give(const std::string& id) -> item& {
    return get_avatar().i_add(item::spawn(itype_id(id), calendar::turn));
}

struct use_options {
    item& tool;
    std::string name;
    std::string keys = {};
    tripoint_bub_ms pos = get_avatar().bub_pos();
};

/// Runs one use of the tool, pressing `keys` at its prompts and then cancelling.
auto use(const use_options& opts) -> int {
    const auto screen = client_screen_test::screen_guard{};
    auto reads = std::size_t{0};
    game_client::memory::set_input_provider([&](const int /*timeout*/) {
        const auto key = reads < opts.keys.size() ? static_cast<int>(opts.keys[reads]) : KEY_ESCAPE;
        REQUIRE(++reads < opts.keys.size() + 10);
        return input_event(key, input_event_t::keyboard);
    });
    const auto used = opts.tool.type->invoke(get_avatar(), opts.tool, opts.pos, opts.name);
    game_client::memory::set_input_provider({});
    return used;
}

auto only_action(const item& tool) -> std::string {
    REQUIRE(tool.type->use_methods.size() == 1);
    return tool.type->use_methods.begin()->first;
}

} // namespace

/// Work that was put aside keeps its progress, but goes on at the tile chosen now. Another axe
/// starts anew.
TEST_CASE("suspended chopping goes on at the chosen tree", "[iuse][lua][activity]") {
    auto& you = start_state();
    auto& here = get_map();
    const auto east = you.bub_pos() + point_east;
    const auto west = you.bub_pos() + point_west;
    here.ter_set(east, ter_id("t_tree"));
    here.ter_set(west, ter_id("t_tree"));
    auto& ax = give("test_fire_ax");

    use({.tool = ax, .name = "CHOP_TREE", .keys = "l"});
    REQUIRE(you.has_activity(activity_id("ACT_CHOP_TREE")));
    CHECK(you.activity->placement == bub_to_abs(east));
    you.activity->moves_left = 1234;
    you.cancel_activity();

    use({.tool = ax, .name = "CHOP_TREE", .keys = "h"});
    CHECK(you.activity->moves_left == 1234);
    CHECK(you.activity->placement == bub_to_abs(west));
    you.cancel_activity();

    you.set_primary_weapon(item::spawn(itype_id("test_fire_ax"), calendar::turn));
    use({.tool = you.primary_weapon(), .name = "CHOP_TREE", .keys = "h"});
    CHECK(you.activity->moves_left > 1234);
}

/// The level of the tool in use decides, and a use that names its tile asks for none. Furniture is
/// pried before the door under it.
TEST_CASE("prying needs a tool that is good enough", "[iuse][lua]") {
    auto& you = start_state();
    auto& here = get_map();
    const auto east = you.bub_pos() + point_east;
    you.str_max = 40;
    you.str_cur = 40;
    auto& weak = give("test_sonic_screwdriver");
    auto& strong = give("test_halligan");
    here.ter_set(east, ter_id("t_door_metal_pickable"));

    const auto moves = you.get_moves();
    CHECK(use({.tool = weak, .name = "CROWBAR", .pos = east}) == 0);
    CHECK(you.get_moves() == moves + 10);
    CHECK(here.ter(east) == ter_id("t_door_metal_pickable"));

    here.furn_set(east, furn_id("f_crate_c"));
    use({.tool = strong, .name = "CROWBAR", .pos = east});
    CHECK(here.furn(east) == furn_id("f_crate_o"));
    CHECK(here.ter(east) == ter_id("t_door_metal_pickable"));
    here.furn_set(east, f_null);
    use({.tool = strong, .name = "CROWBAR", .pos = east});
    CHECK(here.ter(east) == ter_id("t_door_metal_o"));
}

/// The monster wants a tamer of its kind with the skill. A refusal keeps the food, and so does
/// leaving a fed pet alone.
TEST_CASE("only a trusted and skilled person tames with food", "[iuse][lua][pet]") {
    auto& you = start_state();
    you.clear_mutations();
    auto& beast = spawn_test_monster("mon_test_tameable", you.bub_pos() + point_east);
    auto& food = you.i_add(
        item::spawn(itype_id("test_petfood"), calendar::turn, item::default_charges_tag{}));
    const auto feed = [&](const std::string& keys) {
        use({.tool = food, .name = "PETFOOD", .keys = keys});
    };
    const auto speech = skill_id("speech");
    you.set_skill_level(skill_id("survival"), 10);

    you.set_skill_level(speech, 3);
    feed("l");
    CHECK_FALSE(beast.is_pet());

    you.set_mutation(trait_id("TEST_PURIFIABLE_FANGS"));
    you.set_skill_level(speech, 2);
    feed("l");
    CHECK_FALSE(beast.is_pet());
    CHECK(food.charges == 2);

    you.set_skill_level(speech, 3);
    feed("l");
    CHECK(beast.is_pet());
    CHECK(beast.has_effect(efftype_id("well_fed")));
    CHECK(food.charges == 1);
    feed("lN");
    CHECK(food.charges == 1);
}

/// Use the real target prompt to verify the selected tile, duration and tool. A body-part
/// tool must stay on the activity even though ordinary activities omit pseudo tools.
TEST_CASE("cutting keeps the tool that started the work", "[iuse][lua][tile_work]") {
    auto& you = start_state();
    const auto east = you.bub_pos() + point_east;
    auto& here = get_map();
    SECTION("body-part saw") {
        auto& saw = give("test_body_saw");
        here.ter_set(east, ter_id("test_t_hacksaw1"));
        CHECK(use({.tool = saw, .name = only_action(saw), .keys = "l"}) == 0);
        REQUIRE(you.has_activity(activity_id("ACT_HACKSAW")));
        REQUIRE(you.activity->get_tools().size() == 1);
        CHECK(&*you.activity->get_tools().front() == &saw);
        CHECK(you.activity->moves_total == 60000);
        CHECK(you.activity->placement == bub_to_abs(east));
    }
    SECTION("cutters choose furniture before terrain") {
        auto& cutters = give("test_cutters");
        here.ter_set(east, ter_id("test_t_boltcut1"));
        here.furn_set(east, furn_id("test_f_boltcut2"));
        CHECK(use({.tool = cutters, .name = only_action(cutters), .keys = "l"}) == 0);
        REQUIRE(you.activity->placement == bub_to_abs(east));
        CHECK(you.activity->moves_total == 500);
        process_activity(you);
        CHECK(here.furn(east) == furn_id("test_f_boltcut1"));
    }
    SECTION("torch checks both protection and fuel") {
        auto& torch = give("test_oxytorch");
        here.ter_set(east, ter_id("test_t_oxytorch1"));
        const auto cut = [&] {
            return use({.tool = torch, .name = only_action(torch), .keys = "l"});
        };
        torch.ammo_set(torch.ammo_default(), 40);
        CHECK(cut() == 0);
        CHECK(you.activity->is_null());
        give("test_cutters");
        torch.ammo_set(torch.ammo_default(), 39);
        CHECK(cut() == 0);
        CHECK(you.activity->is_null());
        torch.ammo_set(torch.ammo_default(), 40);
        CHECK(cut() == 0);
        REQUIRE(you.activity->placement == bub_to_abs(east));
        CHECK(you.activity->moves_total == 1000);
        CHECK(torch.ammo_remaining() == 40);
        process_activity(you);
        CHECK(here.ter(east) != ter_id("test_t_oxytorch1"));
    }
}

/// A lockpick can target a tile directly or ask for it. Only a perfect pick bypasses skill.
TEST_CASE("picking a lock uses the actual pick", "[iuse][lua][tile_work]") {
    auto& you = start_state();
    auto& pick = give("test_lockpick_set");
    const auto east = you.bub_pos() + point_east;
    const auto perfect = GENERATE(false, true);
    if (perfect) { pick.set_flag(flag_id("PERFECT_LOCKPICK")); }
    get_map().ter_set(east, ter_id("test_t_locked_door"));
    you.dex_cur = 8;
    you.set_skill_level(skill_id("mechanics"), 1);
    use({.tool = pick,
         .name = only_action(pick),
         .keys = "l",
         .pos = perfect ? east : you.bub_pos()});
    REQUIRE(you.has_activity(activity_id("ACT_LOCKPICK")));
    CHECK(you.activity->moves_total == (perfect ? 500 : 21300));
    CHECK(you.activity->placement == bub_to_abs(east));
    REQUIRE(you.activity->get_tools().size() == 1);
    CHECK(&*you.activity->get_tools().front() == &pick);
    CHECK(you.activity->str_values.empty());
}

/// Activating a partly finished craft resumes that exact item and leaves its batch intact.
TEST_CASE("CRAFT resumes the selected batch without consuming it", "[iuse][lua][lua_craft]") {
    auto& you = start_state();
    const auto& rec = recipe_id("sandwich_pb").obj();
    you.learn_recipe(&rec);
    you.set_mutation(trait_id("DEBUG_HS"));
    auto& craft = you.i_add(
        item::spawn(&rec, 2, std::vector<detached_ptr<item>>{}, std::vector<item_comp>{}));
    craft.set_counter(1250000);
    craft.set_var("craft_tools_fully_prepaid", 1);
    REQUIRE_FALSE(you.invoke_item(&craft, "CRAFT"));
    REQUIRE(you.has_activity(activity_id("ACT_CRAFT")));
    REQUIRE(you.activity->targets.size() == 1);
    CHECK(&*you.activity->targets.front() == &craft);
    CHECK(craft.charges == 2);
    CHECK(craft.get_counter() == 1250000);
    CHECK(you.activity->get_progress_message(you).has_value());
}

/// Drawing a single weapon skips the menu. The same holster must still recognize it as a fit.
TEST_CASE("drawing a holstered pistol transfers the original gun", "[iuse][lua][lua_holster]") {
    auto& you = start_state();
    auto& holster = give("holster");
    auto gun = item::spawn("glock_19");
    auto* original = &*gun;
    REQUIRE(holster.can_holster(*original));
    holster.put_in(std::move(gun));
    auto lines = std::vector<iteminfo>{};
    holster.get_use("holster")->dump_info(holster, lines);
    REQUIRE(lines.size() == 4);
    CHECK(lines[1].dValue == 1);
    CHECK(lines[2].bLowerIsBetter);
    CHECK_FALSE(lines[2].bNewLine);
    CHECK_FALSE(you.invoke_item(&holster, "holster"));
    REQUIRE(&you.primary_weapon() == original);
    CHECK(holster.contents.empty());
    CHECK(holster.can_holster(*original));
}

/// The bandolier menu must preserve ammo on cancel and transfer every charge on unload.
TEST_CASE("a bandolier unloads its stack once", "[iuse][lua][lua_bandolier]") {
    auto& you = start_state();
    auto& belt = give("bandolier_pistol");
    const auto ammo = itype_id("9mm");
    belt.put_in(item::spawn(ammo, calendar::turn, 7));
    auto lines = std::vector<iteminfo>{};
    belt.get_use("bandolier")->dump_info(belt, lines);
    REQUIRE(lines.size() == 1);
    CHECK_FALSE(lines[0].sFmt.empty());
    CHECK(use({.tool = belt, .name = "bandolier"}) == 0);
    REQUIRE_FALSE(belt.contents.empty());
    CHECK(belt.contents.front().charges == 7);
    you.set_mutation(trait_id("DEBUG_STORAGE"));
    const auto screen = client_screen_test::screen_guard{};
    auto reads = 0;
    game_client::memory::set_input_provider([&](int) {
        REQUIRE(++reads < 5);
        return input_event(reads == 1 ? 'u' : KEY_ESCAPE, input_event_t::keyboard);
    });
    CHECK_FALSE(you.invoke_item(&belt, "bandolier"));
    game_client::memory::set_input_provider({});
    CHECK(belt.contents.empty());
    CHECK(you.charges_of(ammo) == 7);
}

/// A lit gas grenade cannot be disarmed by using it. Its last tick fills only reachable tiles.
TEST_CASE("a gas bomb waits for its fuse and stops at walls", "[iuse][lua][lua_explosion]") {
    auto& you = start_state();
    auto& bomb = give("gasbomb_makeshift_act");
    auto& here = get_map();
    const auto pos = you.bub_pos() + tripoint_rel_ms(10, 0, 0);
    const auto wall = pos + point_east;
    here.ter_set(wall, ter_id("t_wall"));
    const auto gas = field_type_id("fd_toxic_gas");
    bomb.charges = 1;
    CHECK_FALSE(you.invoke_item(&bomb, "explosion"));
    REQUIRE(bomb.charges == 1);
    bomb.type->tick(you, bomb, pos);
    CHECK(here.get_field_intensity(pos, gas) == 0);
    bomb.charges = 0;
    bomb.type->tick(you, bomb, pos);
    CHECK(here.get_field_intensity(pos, gas) > 0);
    CHECK(here.get_field_intensity(pos + point_west, gas) > 0);
    CHECK(here.get_field_intensity(wall, gas) == 0);
    CHECK(here.get_field_intensity(wall + point_east, gas) == 0);
}

/// The inventory still compares the damage and range of both blast and fragments numerically.
TEST_CASE("grenade information keeps its fragment values", "[iuse][lua][lua_explosion]") {
    auto& you = start_state();
    auto& grenade = give("grenade_act");
    auto lines = std::vector<iteminfo>{};
    grenade.get_use("explosion")->dump_info(grenade, lines);
    REQUIRE(lines.size() == 4);
    CHECK(lines[0].dValue == 70);
    CHECK(lines[1].dValue == 2);
    CHECK(lines[2].dValue == 60);
    CHECK(lines[3].dValue == 7);
    CHECK(you.has_item(grenade));
}
