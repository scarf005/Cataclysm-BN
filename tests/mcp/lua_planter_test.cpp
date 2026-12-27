#include "avatar.h"
#include "calendar.h"
#include "catalua/lua_use_options.h"
#include "catch/catch.hpp"
#include "item.h"
#include "item_factory.h"
#include "itype.h"
#include "iuse.h"
#include "map/map.h"
#include "map/mapdata.h"
#include "mcp/lua_use_support.h"
#include "options_helpers.h"
#include "type_id.h"

#include <algorithm>
#include <string>
#include <vector>

namespace {

const auto seed = itype_id("test_planter_seed");

auto can_use(const item& tool, const std::string& action) -> bool {
    const auto& you = get_avatar();
    const auto* const method = tool.type->get_use(action);
    REQUIRE(method);
    return method->can_call(you, tool, false, you.bub_pos()).success();
}

} // namespace

/// Sow from a larger stack and fertilize halfway through. Tick each stage using the saved
/// date so changes to the growth rate cannot silently restart the crop.
TEST_CASE(
    "a portable planter preserves growth through fertilizing and harvest", "[iuse][lua][planter]") {
    using namespace lua_use_test;
    auto& you = start_state();
    const auto scaling = override_option("GROWTH_SCALING", "100");
    auto& pot = give(you, "test_planter");
    REQUIRE(pot.type->use_methods.size() == 1);
    const auto action = pot.type->use_methods.begin()->first;
    CHECK_FALSE(can_use(pot, action));
    auto& stock = you.i_add(item::spawn(seed, calendar::turn, 5));
    REQUIRE(can_use(pot, action));
    CHECK(
        use({.who = you, .it = pot, .name = action, .answers = {pick("test planter seed")}}) == 0);
    REQUIRE(pot.typeId() == itype_id("test_sown"));
    CHECK(pot.is_active());
    CHECK(stock.charges == 3);
    CHECK(pot.get_var("flowerpot_seed_amt", 0) == 2);
    CHECK(pot.get_var("flowerpot_fert_amt", -1) == 0);
    CHECK_FALSE(can_use(pot, action));
    const auto duration = seed->seed->get_plant_epoch() * 3;
    calendar::turn += duration / 2;
    const auto tick = [&] {
        pot.set_counter(0);
        pot.type->tick(you, pot, you.bub_pos());
    };
    tick();
    CHECK(pot.typeId() == itype_id("test_sprout"));
    pot.charges = 2;
    CHECK(use({.who = you, .it = pot, .name = action}) == 1);
    CHECK_FALSE(can_use(pot, action));
    CHECK(pot.get_var("flowerpot_date", 0) == to_turn<int>(calendar::turn - duration / 4));
    auto lines = std::vector<iteminfo>{};
    pot.type->get_use(action)->dump_info(pot, lines);
    CHECK(std::ranges::any_of(lines, [](const auto& line) {
        return line.sType == "TOOL" && line.sName.contains("50%");
    }));
    calendar::turn += duration / 8;
    tick();
    CHECK(pot.typeId() == itype_id("test_growing"));
    calendar::turn += duration / 8;
    tick();
    REQUIRE(pot.typeId() == itype_id("test_ripe"));
    CHECK_FALSE(pot.is_active());
    const auto moves = you.get_moves();
    CHECK(use({.who = you, .it = pot, .name = action}) == 0);
    CHECK(you.get_moves() == moves - 1000);
    CHECK(pot.typeId() == itype_id("test_planter"));
    CHECK_FALSE(pot.has_var("flowerpot_seed"));
    CHECK_FALSE(pot.has_var("item_label"));
    const auto drops = get_map().i_at(you.bub_pos());
    const auto fruit = std::ranges::find_if(drops, [](const auto* it) {
        return it->typeId() == itype_id("test_rock");
    });
    REQUIRE(fruit != drops.end());
    CHECK((*fruit)->charges == 2);
}

/// Transplant a whole or partial stack with a digging tool. The last seed takes the
/// fertilizer and restores the base tile. A partial stack keeps the original furniture.
TEST_CASE("digging transfers a growing plant into a carried pot", "[iuse][lua][planter]") {
    using namespace lua_use_test;
    auto& you = start_state();
    const auto scaling = override_option("GROWTH_SCALING", "100");
    const auto ask = override_option("AUTOSELECT_SINGLE_VALID_TARGET", "false");
    auto& here = get_map();
    const auto east = you.bub_pos() + point_east;
    const auto count = GENERATE(2, 3);
    const auto at_start = GENERATE(false, true);
    calendar::turn = calendar::turn_zero + (at_start ? 0_hours : 3_hours);
    const auto age = at_start ? 0_minutes : 90_minutes;
    auto& tool = give(you, "test_digger");
    // The digging quality must supply the same action as a dedicated tool.
    const auto& methods = itype_id("test_transplanter")->use_methods;
    REQUIRE(methods.size() == 1);
    const auto action = methods.begin()->first;
    here.add_item(east, item::spawn(seed, calendar::turn - 3_hours, count));
    here.add_item(east, item::spawn(itype_id("fertilizer"), calendar::turn, 1));
    here.furn_set(east, furn_id("f_test_crop"));
    CHECK_FALSE(can_use(tool, action));
    auto& pot = give(you, "test_planter");
    REQUIRE(can_use(tool, action));
    const auto moves = you.get_moves();
    CHECK(use({.who = you, .it = tool, .name = action, .answers = {act("RIGHT")}}) == 0);
    CHECK(you.get_moves() == moves - 30);
    CHECK(pot.get_var("flowerpot_seed") == seed.str());
    CHECK(pot.get_var("flowerpot_fert_amt", 0) == 1);
    CHECK(pot.get_var("flowerpot_seed_amt", 0) == 2);
    CHECK(pot.get_var("flowerpot_date", 0) == to_turn<int>(calendar::turn - age));
    CHECK_FALSE(can_use(tool, action));
    CHECK(here.i_at(east).size() == (count == 2 ? 0 : 2));
    CHECK(here.furn(east) == (count == 2 ? f_null : furn_id("f_test_crop")));
    if (count == 3) {
        const auto stack = here.i_at(east);
        const auto rest = std::ranges::find_if(stack, [](const auto* it) { return it->is_seed(); });
        REQUIRE(rest != stack.end());
        CHECK((*rest)->charges == 1);
        CHECK((*rest)->age() == age);
    }
}

/// Follow the stage ids from each loaded planter. This also covers all three sizes when
/// the flowerpots mod is enabled and catches a stage that loses its inherited use action.
TEST_CASE("every portable planter grows through its configured stages", "[iuse][lua][planter]") {
    using namespace lua_use_test;
    auto& you = start_state();
    const auto scaling = override_option("GROWTH_SCALING", "100");
    const auto base = itype_id("test_planter");
    REQUIRE(base->use_methods.size() == 1);
    const auto action = base->use_methods.begin()->first;
    auto tested = 0;
    for (const auto* type : item_controller->all()) {
        if (!type->can_use(action)) { continue; }
        const auto stages = cata::use_option_texts(
            {.type = *type, .action = action, .option = "stages"});
        REQUIRE(stages.size() == 5);
        if (type->get_id().str() != stages.front()) { continue; }
        CAPTURE(stages.front());
        auto& pot = give(you, stages.front());
        you.i_add(item::spawn(seed, calendar::turn, 10));
        const auto before = you.charges_of(seed);
        CHECK(use({.who = you, .it = pot, .name = action, .answers = {pick("test planter seed")}})
              == 0);
        REQUIRE(pot.typeId().str() == stages[1]);
        CHECK(you.charges_of(seed) < before);
        CHECK(pot.get_var("flowerpot_seed_amt", 0) == before - you.charges_of(seed));
        auto stage = std::size_t{1};
        for (auto hour = 0; hour < 24 && pot.is_active(); ++hour) {
            calendar::turn += 1_hours;
            pot.set_counter(0);
            pot.type->tick(you, pot, you.bub_pos());
            if (pot.typeId().str() == stages[stage]) { continue; }
            ++stage;
            REQUIRE(stage < stages.size());
            REQUIRE(pot.typeId().str() == stages[stage]);
        }
        CHECK(stage == 4);
        CHECK_FALSE(pot.is_active());
        ++tested;
    }
    CHECK(tested > 0);
}
