#include "avatar.h"
#include "calendar.h"
#include "catch/catch.hpp"
#include "game_client/client_memory.h"
#include "input.h"
#include "item.h"
#include "itype.h"
#include "map/map.h"
#include "map/mapdata.h"
#include "map_helpers.h"
#include "mcp/client_screen_support.h"
#include "monster.h"
#include "player_activity.h"
#include "state_helpers.h"
#include "type_id.h"

#include <string>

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
