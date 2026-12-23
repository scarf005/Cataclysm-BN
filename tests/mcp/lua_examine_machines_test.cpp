#include "avatar.h"
#include "calendar.h"
#include "catalua/catalua_impl.h"
#include "catalua_sol.h"
#include "catch/catch.hpp"
#include "game_client/client_memory.h"
#include "init.h"
#include "input.h"
#include "item.h"
#include "map/map.h"
#include "map/mapdata.h"
#include "map_helpers.h"
#include "mcp/client_screen_support.h"
#include "player_helpers.h"
#include "state_helpers.h"
#include "type_id.h"

#include <algorithm>
#include <string>
#include <utility>

namespace {

auto east_of_avatar() -> tripoint_bub_ms { return get_avatar().bub_pos() + point_east; }

/// Examines the tile east of the avatar, pressing `keys` at its prompts and then refusing.
auto examine(const std::string& keys) -> void {
    const auto screen = client_screen_test::screen_guard{};
    auto reads = std::size_t{0};
    game_client::memory::set_input_provider([&](const int /*timeout*/) {
        const auto key = reads < keys.size() ? keys[reads] : 'N';
        REQUIRE(++reads < keys.size() + 3);
        auto event = input_event(key, input_event_t::keyboard);
        if (key >= ' ') { event.text = std::string(1, key); }
        return event;
    });
    get_map().examine(get_avatar(), east_of_avatar());
    game_client::memory::set_input_provider({});
}

auto filled(const std::string& container, const std::string& liquid, const int charges)
    -> detached_ptr<item> {
    auto inside = item::spawn(itype_id(liquid), calendar::turn, charges);
    auto outside = item::spawn(itype_id(container), calendar::turn);
    outside->put_in(std::move(inside));
    return outside;
}

auto put_furn(const std::string& id) -> void { get_map().furn_set(east_of_avatar(), furn_id(id)); }

auto count_near(const std::string& id) -> int {
    auto count = 0;
    for (const auto& p : get_map().points_in_radius(east_of_avatar(), 3)) {
        for (const auto* const it : get_map().i_at(p)) { count += it->typeId() == itype_id(id); }
    }
    return count;
}

} // namespace

/// Other items leave the vat, and what the user adds starts the cycle anew.
TEST_CASE("a fermenting vat takes one kind of brew", "[examine][lua]") {
    clear_all_state();
    calendar::turn = calendar::turn_zero + 10_days;
    auto& here = get_map();
    auto& you = get_avatar();
    const auto pos = east_of_avatar();
    put_furn("f_fvat_empty");
    here.add_item(pos, item::spawn(itype_id("test_brew"), calendar::turn - 3_hours, 40));
    here.add_item(pos, item::spawn("test_steel_scrap"));
    you.i_add(filled("test_jug_plastic", "test_brew", 9));

    examine("1Y");

    CHECK(here.furn(pos) == furn_id("f_fvat_full"));
    REQUIRE(here.i_at(pos).size() == 1);
    const auto& brew = here.i_at(pos).only_item();
    CHECK(brew.typeId() == itype_id("test_brew"));
    CHECK(brew.charges == 49);
    CHECK(brew.age() == 0_turns);
    CHECK(you.charges_of(itype_id("test_brew")) == 0);
    CHECK(count_near("test_steel_scrap") == 1);
}

/// The products keep the age and the charges of the brew.
TEST_CASE("a finished brew becomes its products", "[examine][lua]") {
    clear_all_state();
    calendar::turn = calendar::turn_zero + 10_days;
    auto& here = get_map();
    const auto pos = east_of_avatar();
    put_furn("f_fvat_full");
    here.add_item(pos, item::spawn(itype_id("test_brew"), calendar::turn - 9_hours + 1_turns, 33));

    examine("Y");
    REQUIRE(here.i_at(pos).size() == 1);
    CHECK(here.i_at(pos).only_item().typeId() == itype_id("test_brew"));

    here.i_at(pos).only_item().set_age(10_hours);
    examine("N");
    CHECK(here.i_at(pos).size() == 1);
    examine("Y");

    CHECK(here.furn(pos) == furn_id("f_fvat_full"));
    REQUIRE(here.i_at(pos).size() == 2);
    for (const auto* const it : here.i_at(pos)) {
        CHECK((it->typeId() == itype_id("test_brewed") || it->typeId() == itype_id("test_dregs")));
        CHECK(it->charges == 33);
        CHECK(it->age() == 10_hours);
    }
}

/// The compactor refuses mixed scrap untouched, and never gives more metal than it got.
TEST_CASE("the compactor presses only pure metal", "[examine][lua]") {
    clear_all_state();
    auto& here = get_map();
    const auto pos = east_of_avatar();
    put_furn("f_test_compactor");
    auto& lua = DynamicDataLoader::get_instance().lua->lua;
    const auto steel =
        lua.safe_script("for i, id in ipairs(gapi.get_compactable_materials()) do "
                        "if id:str() == 'steel' then return i end end")
            .get<int>();
    REQUIRE(steel <= 9);
    const auto key = std::to_string(steel);
    here.add_item(pos, item::spawn("test_steel_scrap"));
    here.add_item(pos, item::spawn("2x4"));

    examine(key + "1");
    CHECK(count_near("test_steel_scrap") == 1);
    CHECK(count_near("2x4") == 1);

    here.i_clear(pos);
    for (auto i = 0; i < 6; ++i) { here.add_item(pos, item::spawn("test_steel_scrap")); }
    const auto weigh = [&]() {
        auto sum = 0_gram;
        for (const auto* const it : here.i_at(pos)) { sum += it->weight(); }
        return sum;
    };
    const auto before = weigh();
    examine(key + "\x1b");
    CHECK(count_near("test_steel_scrap") == 6);
    examine(key + "3");
    CHECK(count_near("test_steel_scrap") == 0);
    CHECK_FALSE(here.i_at(pos).empty());
    CHECK(weigh() <= before * 0.9);
    CHECK(weigh() > before * 0.5);
}

/// Only a whole tent gives back its kit.
TEST_CASE("a damaged tent gives a broken one", "[examine][lua]") {
    const auto damaged = GENERATE(false, true);
    clear_all_state();
    auto& here = get_map();
    const auto pos = east_of_avatar() + point_east;
    get_avatar().setpos(pos + point_west);
    for (const auto& p : here.points_in_radius(pos, 1)) {
        here.furn_set(p, furn_id("f_canvas_wall"));
    }
    here.furn_set(pos, furn_id("f_groundsheet"));
    here.furn_set(pos + point_west, furn_id("f_canvas_door_o"));
    if (damaged) { here.furn_set(pos + point_south_east, f_null); }

    const auto kit = furn_id("f_groundsheet")->deployed_item;
    examine("N");
    CHECK(here.furn(pos) == furn_id("f_groundsheet"));
    examine("Y");

    CHECK(here.furn(pos) == f_null);
    CHECK(here.furn(pos + point_north) == f_null);
    REQUIRE(here.i_at(pos).size() == 1);
    CHECK((here.i_at(pos).only_item().typeId() == kit) == !damaged);
}

/// The last sample goes with its bottle, and a cancelled clone soils the womb.
TEST_CASE("a cloning vat uses up a womb and a sample", "[examine][lua]") {
    clear_all_state();
    auto& here = get_map();
    auto& you = get_avatar();
    const auto pos = east_of_avatar();
    put_furn("f_cloning_vat");
    you.wield(item::spawn("embryo_empty"));
    auto bottle = filled("test_jug_plastic", "dna", 1);
    bottle->contents.front().set_var("specimen_sample", "mon_dog");
    you.i_add(std::move(bottle));

    examine("1\x1b");
    CHECK(here.furn(pos) == furn_id("f_cloning_vat"));
    CHECK(you.has_amount(itype_id("embryo_empty"), 1));

    examine("11");
    CHECK(here.furn(pos) == furn_id("f_cloning_vat_active"));
    CHECK_FALSE(you.has_amount(itype_id("embryo_empty"), 1));
    CHECK_FALSE(you.has_amount(itype_id("test_jug_plastic"), 1));
    REQUIRE(here.i_at(pos).size() == 1);
    const auto& clone = here.i_at(pos).only_item();
    CHECK(clone.is_active());
    CHECK(clone.get_counter() % 43200 == 0);
    CHECK(clone.get_counter() > 0);

    examine("1Y");
    CHECK(here.furn(pos) == furn_id("f_cloning_vat"));
    REQUIRE(here.i_at(pos).size() == 2);
    const auto items = here.i_at(pos);
    const auto womb = std::ranges::find_if(items, [](const item* const it) {
        return it->typeId() == itype_id("embryo_empty");
    });
    REQUIRE(womb != items.end());
    CHECK((*womb)->has_fault(fault_id("fault_bionic_nonsterile")));
}

/// An empty text leaves the sign and the pen alone.
TEST_CASE("a sign changes only when something is written", "[examine][lua]") {
    clear_all_state();
    auto& here = get_map();
    auto& you = get_avatar();
    const auto pos = east_of_avatar();
    put_furn("f_sign");
    here.set_signage(pos, "");
    you.i_add(item::spawn(itype_id("test_marker"), calendar::turn, 50));

    examine("Y\n");
    CHECK(here.get_signage(pos).empty());
    CHECK(you.charges_of(itype_id("test_marker")) == 50);

    const auto moves = you.get_moves();
    examine("Yhello\n");
    CHECK(here.get_signage(pos) == "hello");
    CHECK(you.charges_of(itype_id("test_marker")) == 49);
    CHECK(you.get_moves() == moves - 100);
}

/// Who stands outside a closed window finds it locked and cannot reach the curtains.
TEST_CASE("only open windows give up their curtains outside", "[examine][lua]") {
    clear_all_state();
    auto& here = get_map();
    const auto pos = east_of_avatar();
    REQUIRE(here.is_outside(get_avatar().bub_pos()));

    here.ter_set(pos, ter_id("t_test_curtains_shut"));
    examine("t");
    CHECK(here.ter(pos) == ter_id("t_test_curtains_shut"));

    here.ter_set(pos, ter_id("t_test_curtains_open"));
    examine("N\x1b");
    CHECK(here.ter(pos) == ter_id("t_test_curtains_open"));
    examine("t");
    CHECK(here.ter(pos) == ter_id("t_test_curtain_grate"));
    CHECK(here.i_at(get_avatar().bub_pos()).size() == 5);
}

/// Tiles whose actions are all written in Lua still tell them apart.
TEST_CASE("lua knows which examine action a tile has", "[examine][lua]") {
    auto& lua = DynamicDataLoader::get_instance().lua->lua;
    const auto has = [&](const std::string& tile, const std::string& name) {
        return lua
            .safe_script(
                "return FurnId.new('" + tile + "'):obj():has_examine_action('" + name + "')")
            .get<bool>();
    };

    CHECK(has("f_sign", "sign"));
    CHECK_FALSE(has("f_sign", "fvat_empty"));
    CHECK(has("f_toilet", "toilet"));
    CHECK_FALSE(has("f_toilet", "sign"));
}

/// A misspelled option is an error, not a default.
TEST_CASE("lua item functions refuse unknown options", "[lua]") {
    clear_all_state();
    auto& lua = DynamicDataLoader::get_instance().lua->lua;
    const auto runs = [&](const std::string& code) {
        return lua.safe_script(code, sol::script_pass_on_error).valid();
    };
    const auto rock = std::string("ItypeId.new('test_steel_scrap')");
    const auto here = std::string("gapi.get_avatar():get_pos_ms()");
    const auto age = std::string("TimeDuration.from_hours(1)");

    CHECK(runs("gapi.create_old_item({ type = " + rock + ", age = " + age + " })"));
    CHECK_FALSE(
        runs("gapi.create_old_item({ type = " + rock + ", age = " + age + ", count = 1 })"));
    CHECK(
        runs("gapi.get_map():spawn_items({ pos = " + here + ", item = " + rock + ", count = 2 })"));
    CHECK_FALSE(runs(
        "gapi.get_map():spawn_items({ pos = " + here + ", item = " + rock
        + ", count = 2, age = 1 })"));
    CHECK_FALSE(runs("gapi.handle_liquid_in_place({ item = nil, distance = 1 })"));
}
