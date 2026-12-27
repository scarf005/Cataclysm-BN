#include "active_tile_data_def.h"
#include "activity/tile_work.h"
#include "avatar.h"
#include "calendar.h"
#include "catalua/catalua_impl.h"
#include "catalua_sol.h"
#include "catch/catch.hpp"
#include "fluid_grid.h"
#include "game/power_link.h"
#include "game_client/client_memory.h"
#include "init.h"
#include "input.h"
#include "item.h"
#include "map/field_type.h"
#include "map/map.h"
#include "map/mapdata.h"
#include "map_helpers.h"
#include "mcp/client_screen_support.h"
#include "player_activity.h"
#include "player_helpers.h"
#include "state_helpers.h"
#include "type_id.h"

#include <array>
#include <string>
#include <utility>

namespace {

const auto brew = itype_id("test_brew");
const auto charcoal = itype_id("charcoal");
const auto water = itype_id("water");
const auto escape = std::string{"\x1b"};

auto east_of_avatar() -> tripoint_bub_ms { return get_avatar().bub_pos() + point_east; }
auto west_of_avatar() -> tripoint_bub_ms { return get_avatar().bub_pos() + point_west; }

/// Examines the tile east of the avatar, pressing `keys` at its prompts and then refusing.
/// Returns how many keys the prompts read.
auto examine(const std::string& keys) -> std::size_t {
    const auto screen = client_screen_test::screen_guard{};
    auto reads = std::size_t{0};
    game_client::memory::set_input_provider([&](const int /*timeout*/) {
        const auto key = reads < keys.size() ? keys[reads] : '\x1b';
        REQUIRE(++reads < keys.size() + 4);
        auto event = input_event(key, input_event_t::keyboard);
        if (key >= ' ') { event.text = std::string(1, key); }
        return event;
    });
    get_map().examine(get_avatar(), east_of_avatar());
    game_client::memory::set_input_provider({});
    return reads;
}

auto filled(const itype_id& liquid, const int charges) -> detached_ptr<item> {
    auto outside = item::spawn("test_jug_plastic");
    outside->put_in(item::spawn(liquid, calendar::turn, charges));
    return outside;
}

auto put_furn(const std::string& id) -> void { get_map().furn_set(east_of_avatar(), furn_id(id)); }

auto charges_at(const tripoint_bub_ms& pos, const itype_id& type) -> int {
    auto charges = 0;
    for (const auto* const it : get_map().i_at(pos)) {
        if (it->typeId() == type) { charges += it->charges; }
    }
    return charges;
}

auto lua_state() -> sol::state& { return DynamicDataLoader::get_instance().lua->lua; }

} // namespace

/// The keg in front of the player fills, and the equal keg behind them stays empty.
TEST_CASE("a keg takes the drink that the player carries", "[examine][lua]") {
    clear_all_state();
    auto& here = get_map();
    auto& you = get_avatar();
    put_furn("test_f_keg");
    here.furn_set(west_of_avatar(), furn_id("test_f_keg"));
    you.i_add(filled(brew, 9));

    examine("N");
    CHECK(charges_at(east_of_avatar(), brew) == 0);
    CHECK(you.charges_of(brew) == 9);

    examine("Y");
    CHECK(charges_at(east_of_avatar(), brew) == 9);
    CHECK(charges_at(west_of_avatar(), brew) == 0);
    CHECK(you.charges_of(brew) == 0);
}

/// Opening the menu moves other items out of the keg. The refill stops when the keg is full.
TEST_CASE("a keg keeps one drink and refills up to its capacity", "[examine][lua]") {
    clear_all_state();
    auto& here = get_map();
    auto& you = get_avatar();
    const auto pos = east_of_avatar();
    put_furn("test_f_keg");
    here.add_item(pos, item::spawn("test_steel_scrap"));
    here.add_item(pos, item::spawn(brew, calendar::turn, 9));

    examine(escape);
    CHECK(here.furn(pos) == furn_id("test_f_keg"));
    REQUIRE(here.i_at(pos).size() == 1);
    CHECK(here.i_at(pos).only_item().charges == 9);

    you.i_add(filled(brew, 9));
    examine("3");
    const auto stored = charges_at(pos, brew);
    CHECK(stored > 9);
    CHECK(stored + you.charges_of(brew) == 18);
}

/// Water of a toilet is drawn in place: cancelling keeps all of it, and its poison is 0 to 3.
TEST_CASE("a toilet offers the water that it holds", "[examine][lua]") {
    clear_all_state();
    auto& here = get_map();
    const auto pos = east_of_avatar();
    put_furn("test_f_toilet");
    here.add_item(pos, item::spawn(water, calendar::turn, 12));

    examine(escape);

    REQUIRE(charges_at(pos, water) == 12);
    const auto poison = here.i_at(pos).only_item().poison;
    CHECK(poison >= 0);
    CHECK(poison <= 3);
}

/// The map knows endless sources by the name of their examine action.
TEST_CASE("endless water sources give their water", "[examine][lua]") {
    clear_all_state();
    auto& here = get_map();
    CHECK_FALSE(here.water_from(east_of_avatar()));

    put_furn("test_f_spring");
    const auto clean = here.water_from(east_of_avatar());
    REQUIRE(clean);
    CHECK(clean->typeId() == itype_id("water_clean"));
    CHECK(clean->has_infinite_charges());

    here.ter_set(west_of_avatar(), ter_id("test_t_pond"));
    const auto dirty = here.water_from(west_of_avatar());
    REQUIRE(dirty);
    CHECK(dirty->typeId() == water);
    CHECK(examine(escape) > 0);
}

/// Grids lose what is drunk and nothing when the player cancels.
TEST_CASE("tanks and taps draw from their fluid grid", "[examine][lua][fluid_grid]") {
    clear_all_state();
    auto& here = get_map();
    fluid_grid::load(here);
    const auto tank = west_of_avatar();
    const auto tank_pos = bub_to_abs(tank);
    const auto omt = project_to<coords::omt>(tank_pos);
    here.furn_set(tank, furn_id("test_fluid_tank"));
    fluid_grid::on_structure_changed(tank_pos);
    REQUIRE(fluid_grid::assign_tank_liquid(tank_pos, water));
    REQUIRE(fluid_grid::add_liquid_charges(omt, water, 10) == 10);

    put_furn("test_f_tap");
    const auto tap_pos = bub_to_abs(east_of_avatar());
    fluid_grid::on_structure_changed(tap_pos);
    REQUIRE(project_to<coords::omt>(tap_pos) == omt);
    REQUIRE(fluid_grid::set_fixture_assigned_liquid(tap_pos, water));

    examine("1");
    CHECK(fluid_grid::liquid_charges_at(omt, water) == 10);
    CHECK(here.i_at(east_of_avatar()).empty());

    // The binding takes from the grid what its callback used, even if the item is gone.
    auto& lua = lua_state();
    lua["test_tank_pos"] = tank;
    const auto used =
        lua.safe_script(
               "return fluid_grid.use_liquid(test_tank_pos, { type = ItypeId.new('water'), "
               "use = function(liquid) liquid.charges = liquid.charges - 4 end })")
            .get<int>();
    lua["test_tank_pos"] = sol::lua_nil;
    CHECK(used == 4);
    CHECK(fluid_grid::liquid_charges_at(omt, water) == 6);
    CHECK(here.i_at(tank).empty());
}

/// Without a tool the door stays locked. A crouching player picks the lock of the nearer door.
TEST_CASE("a locked door can be picked", "[examine][lua]") {
    clear_all_state();
    auto& here = get_map();
    auto& you = get_avatar();
    const auto locked = ter_id("test_t_locked_door");
    here.ter_set(east_of_avatar(), locked);
    here.ter_set(west_of_avatar(), locked);

    examine("");
    CHECK(here.ter(east_of_avatar()) == locked);
    CHECK_FALSE(*you.activity);

    you.i_add(item::spawn("test_lockpick_set"));
    you.set_movement_mode(CMM_CROUCH);
    examine("");
    REQUIRE(*you.activity);
    CHECK(you.activity->id() == activity_id("ACT_LOCKPICK"));
    CHECK(you.activity->placement == bub_to_abs(east_of_avatar()));
}

/// A mechanic can work on the safe without a stethoscope. Refusing starts nothing.
TEST_CASE("a mechanic cracks a safe", "[examine][lua]") {
    clear_all_state();
    auto& you = get_avatar();
    put_furn("test_f_safe");
    you.set_skill_level(skill_id("mechanics"), 5);

    examine("N");
    CHECK_FALSE(*you.activity);

    examine("Y");
    REQUIRE(*you.activity);
    CHECK(you.activity->id() == activity_id("ACT_CRACKING"));
    CHECK(you.activity->placement == bub_to_abs(east_of_avatar()));
    CHECK(you.activity->moves_total >= to_moves<int>(5_minutes));
    CHECK(you.activity->moves_total <= to_moves<int>(80_minutes));
}

/// Furniture changes at once, but asks first when items lie there.
TEST_CASE("furniture transforms when examined", "[examine][lua]") {
    clear_all_state();
    auto& here = get_map();
    const auto pos = east_of_avatar();
    put_furn("test_f_blind_open");

    examine("");
    CHECK(here.furn(pos) == furn_id("test_f_blind_closed"));

    here.add_item(pos, item::spawn("test_steel_scrap"));
    examine(escape);
    CHECK(here.furn(pos) == furn_id("test_f_blind_closed"));
    examine("t");
    CHECK(here.furn(pos) == furn_id("test_f_blind_open"));
    CHECK(here.i_at(pos).size() == 1);
}

/// The fire goes out only if the player says so.
TEST_CASE("a fireplace can be put out", "[examine][lua]") {
    clear_all_state();
    auto& here = get_map();
    const auto pos = east_of_avatar();
    put_furn("test_f_hearth");
    REQUIRE(here.add_field(pos, fd_fire, 1));

    examine(escape);
    CHECK(here.get_field(pos, fd_fire));
    examine("e");
    CHECK_FALSE(here.get_field(pos, fd_fire));
}

/// A tool to dig with is needed. The activity works on the examined tile.
TEST_CASE("rubble needs a shovel", "[examine][lua]") {
    clear_all_state();
    auto& you = get_avatar();
    put_furn("test_f_rubble");

    examine("");
    CHECK_FALSE(*you.activity);

    you.set_mutation(trait_id("BURROW"));
    examine("");
    REQUIRE(*you.activity);
    CHECK(you.activity->id() == activity_id("ACT_CLEAR_RUBBLE"));
    CHECK(you.activity->placement == bub_to_abs(east_of_avatar()));
    CHECK(you.activity->moves_total == to_moves<int>(1_minutes));
}

/// Fuel comes from the player first and then from the ground, and none is lost.
TEST_CASE("a forge takes fuel from the player and from the ground", "[examine][lua]") {
    clear_all_state();
    auto& here = get_map();
    auto& you = get_avatar();
    const auto pos = east_of_avatar();
    const auto pile = pos + point_east;
    put_furn("test_f_fuel_forge");
    you.i_add(item::spawn(charcoal, calendar::turn, 5));
    here.add_item(pile, item::spawn(charcoal, calendar::turn, 8));

    examine("1" + escape);
    CHECK(charges_at(pos, charcoal) == 0);
    CHECK(you.charges_of(charcoal) == 5);

    // The amount field starts with everything that fits.
    examine("1\n");
    CHECK(charges_at(pos, charcoal) == 13);
    CHECK(charges_at(pile, charcoal) == 0);
    CHECK(you.charges_of(charcoal) == 0);
}

/// The fuel of the tank goes to the pump that the player chose, and only to that one.
TEST_CASE("a gas station routes its fuel to one pump", "[examine][lua]") {
    clear_all_state();
    auto& here = get_map();
    const auto fuel = itype_id("test_brew");
    const auto console = east_of_avatar();
    const auto tank = console + tripoint_rel_ms(4, 0, 0);
    const auto pumps =
        std::array{console + tripoint_rel_ms(0, 4, 0), console + tripoint_rel_ms(2, 4, 0)};
    here.ter_set(console, ter_id("t_test_gas_console"));
    for (const auto& pump : pumps) { here.ter_set(pump, ter_id("t_gas_pump")); }
    here.ter_set(tank, ter_id("t_gas_tank"));
    here.add_item(tank, item::spawn(fuel, calendar::turn, 3000));

    // `p` chooses a pump, and `2` the second one.
    examine("p2");
    CHECK(here.ter(pumps[0]) == ter_id("t_gas_pump"));
    CHECK(here.ter(pumps[1]) == ter_id("t_gas_pump_a"));

    // A hacked console sends the fuel to the chosen pump. This skill makes every hack a success.
    auto& you = get_avatar();
    you.set_skill_level(skill_id("computer"), 50);
    const auto hack = [&]() {
        you.assign_activity(tile_work::make(
            {.type = activity_id("ACT_HACKING"),
             .moves = to_moves<int>(5_minutes),
             .pos = console}));
        process_activity(you);
    };
    hack();
    CHECK(charges_at(tank, fuel) == 0);
    CHECK(charges_at(pumps[0], fuel) == 0);
    CHECK(charges_at(pumps[1], fuel) == 3000);

    here.ter_set(tank, t_floor);
    hack();
    CHECK(charges_at(pumps[1], fuel) == 3000);
}

/// A card buys fuel at the price of its liter, and a refund gives the money back.
TEST_CASE("a gas station sells and refunds fuel", "[examine][lua]") {
    clear_all_state();
    auto& here = get_map();
    auto& you = get_avatar();
    const auto fuel = itype_id("test_brew");
    const auto console = east_of_avatar();
    const auto pump = console + tripoint_rel_ms(0, 4, 0);
    const auto tank = console + tripoint_rel_ms(4, 0, 0);
    here.ter_set(console, ter_id("t_test_gas_console"));
    here.ter_set(pump, ter_id("t_gas_pump"));
    here.ter_set(tank, ter_id("t_gas_tank"));
    here.add_item(tank, item::spawn(fuel, calendar::turn, 3000));
    auto& card = you.i_add(item::spawn("cash_card"));
    card.charges = 3000;

    examine("b" + escape);
    CHECK(card.charges == 3000);
    CHECK(charges_at(pump, fuel) == 0);

    // The amount field starts with the two liters that the card can pay.
    examine("b\n");
    CHECK(card.charges == 200);
    CHECK(charges_at(pump, fuel) == 2000);
    CHECK(charges_at(tank, fuel) == 1000);

    examine("r");
    CHECK(card.charges == 3000);
    CHECK(charges_at(pump, fuel) == 0);
    CHECK(charges_at(tank, fuel) == 3000);
}

/// Both ends of a power link pause and part together.
TEST_CASE("a power link changes at both ends", "[examine][grids]") {
    clear_all_state();
    auto& here = get_map();
    here.furn_set(east_of_avatar(), furn_id("test_f_gate_node"));
    here.furn_set(west_of_avatar(), furn_id("test_f_gate_node"));
    const auto dim = here.get_bound_dimension();
    const auto near_end = power_link::link_end{.dim = dim, .pos = bub_to_abs(east_of_avatar())};
    const auto far_end = power_link::link_end{.dim = dim, .pos = bub_to_abs(west_of_avatar())};
    REQUIRE(power_link::find(near_end));
    REQUIRE(power_link::find(far_end));

    examine("l");
    CHECK_FALSE(power_link::find(near_end)->linked);

    power_link::connect(near_end, far_end);
    CHECK(power_link::find(near_end)->target_pos == far_end.pos);
    CHECK(power_link::find(far_end)->target_pos == near_end.pos);

    examine("p");
    CHECK(power_link::find(near_end)->paused);
    CHECK(power_link::find(far_end)->paused);
    examine("r");
    CHECK_FALSE(power_link::find(near_end)->paused);
    CHECK_FALSE(power_link::find(far_end)->paused);

    examine("u");
    CHECK_FALSE(power_link::find(near_end)->linked);
    CHECK_FALSE(power_link::find(far_end)->linked);
    // The other end is gone, so there is nothing to cut.
    here.furn_set(west_of_avatar(), f_null);
    power_link::cut(far_end);
    CHECK_FALSE(power_link::find(far_end));
}

/// Only tearing the cluster open costs moves and releases the nearby resin cage.
TEST_CASE("a nerve cluster opens cages after confirmation", "[examine][lua][tile_work]") {
    clear_all_state();
    auto& you = get_avatar();
    const auto accept = GENERATE(false, true);
    put_furn("test_f_nerve");
    const auto cage = east_of_avatar() + point_east;
    get_map().ter_set(cage, ter_id("t_wall_resin_cage"));
    const auto before = you.get_moves();
    examine(accept ? "Y" : "N");
    CHECK(you.get_moves() == before - (accept ? 200 : 0));
    CHECK((get_map().furn(east_of_avatar()) == furn_id("test_f_nerve")) == !accept);
    CHECK(get_map().ter(cage) == ter_id(accept ? "t_floor_resin" : "t_wall_resin_cage"));
}
