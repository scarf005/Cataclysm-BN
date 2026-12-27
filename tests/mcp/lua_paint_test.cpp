#include "avatar.h"
#include "catch/catch.hpp"
#include "data_vars.h"
#include "game_client/client_memory.h"
#include "hsv_color.h"
#include "input.h"
#include "item.h"
#include "itype.h"
#include "iuse.h"
#include "map/map.h"
#include "map/mapdata.h"
#include "mcp/client_screen_support.h"
#include "mcp/lua_use_support.h"
#include "options_helpers.h"
#include "type_id.h"
#include "vehicle/vehicle.h"
#include "vehicle/vehicle_part.h"
#include "vehicle/vpart_position.h"

using namespace lua_use_test;

namespace {
const auto red = RGBColor(98, 38, 37, 255);
}

/// Placing a can initializes its color and layer once. Dropping it again keeps both.
TEST_CASE("spray paint keeps its settings on placement", "[paint][iuse][lua]") {
    auto& you = start_state();
    auto& can = give(you, "test_super_spray_can");
    CHECK_THAT(can.info_string(), Catch::Contains("Unknown"));
    can.on_map_placement(you.abs_pos());
    REQUIRE(can.has_var("PAINT_COLOR"));
    CHECK(can.get_var("tint_color") == can.get_var("PAINT_COLOR"));
    CHECK(can.get_var("PAINT_LAYER") == "0");
    const auto colors = RGBColor::get_all_named_colors();
    REQUIRE_FALSE(colors.empty());
    const auto selected = RGBColor::try_parse(colors.begin()->second);
    REQUIRE(selected);
    can.set_var("tint_color_fg", "#123456ff");
    CHECK(
        use({.who = you,
             .it = can,
             .name = "paint_stuff_cfg",
             .answers = {pick("Change Color"), act("CONFIRM")}})
        == 0);
    CHECK(
        use({.who = you,
             .it = can,
             .name = "paint_stuff_cfg",
             .answers = {pick("Change Layer"), pick("Background")}})
        == 0);
    can.on_map_placement(you.abs_pos());
    CHECK(can.get_var("PAINT_LAYER") == "2");
    CHECK(can.get_var<RGBColor>("PAINT_COLOR", {}) == *selected);
    CHECK(can.get_var<RGBColor>("tint_color", {}) == *selected);
    CHECK_FALSE(can.has_var("tint_color_fg"));
    CHECK_THAT(can.info_string(), Catch::Contains(selected->friendly_name()));
    CHECK_FALSE(can.get_use("paint_stuff")->can_call(you, can, false, you.bub_pos()).success());
}

/// The real area picker paints a tile or its furniture. A second coat costs nothing.
TEST_CASE("paint changes the selected surface", "[paint][iuse][lua]") {
    const auto furniture = GENERATE(false, true);
    auto& you = start_state();
    auto& can = give(you, "test_spray_can");
    can.set_var<RGBColor>("PAINT_COLOR", red);
    auto& here = get_map();
    const auto pos = you.bub_pos();
    if (furniture) { here.furn_set(pos, furn_str_id("f_chair").id()); }
    auto& vars = *(furniture ? here.furn_vars(pos) : here.ter_vars(pos));
    vars.erase_color_vars();
    const auto paint = [&](item& tool) {
        return use(
            {.who = you,
             .it = tool,
             .name = "paint_stuff",
             .answers =
                 {pick(furniture ? "Furniture" : "Terrain"), act("CONFIRM"), act("CONFIRM")}});
    };
    you.set_moves(100);
    CHECK(paint(can) == 1);
    CHECK(vars.get<RGBColor>("tint_color") == red);
    CHECK(paint(can) == 0);
    CHECK(you.get_moves() == 70);
    auto& chipper = give(you, "test_chipper");
    CHECK_THAT(chipper.info_string(), Catch::Contains("Paint Solvent"));
    CHECK(paint(chipper) == 0);
    CHECK(vars.get("tint_color", "") == "#00000000");
    CHECK(said("You strip the paint"));
    vars.erase_color_vars();
}

/// The item picker filters out other cans and charges half per item for a single layer.
TEST_CASE("paint colors only eligible items", "[paint][iuse][lua]") {
    auto& you = start_state();
    const auto select = override_option("AUTOSELECT_SINGLE_VALID_TARGET", "true");
    auto& can = give(you, "test_spray_can");
    can.set_var<RGBColor>("PAINT_COLOR", red);
    CHECK(use({.who = you, .it = can, .name = "paint_stuff_cfg", .answers = {pick("Foreground")}})
          == 0);
    const auto east = you.bub_pos() + tripoint_east;
    auto& here = get_map();
    here.add_item(east, item::spawn("test_rock"));
    here.add_item(east, item::spawn("test_rag"));
    here.add_item(east, item::spawn("test_spray_can"));
    you.set_moves(100);
    CHECK(
        use({.who = you,
             .it = can,
             .name = "paint_stuff",
             .answers = {pick("Item"), pick("Everything")}})
        == 1);
    CHECK(you.get_moves() == 40);
    for (const auto* it : here.i_at(east)) {
        CHECK(it->has_var("tint_color_fg") == !it->get_use("paint_stuff"));
        CHECK_FALSE(it->has_var("tint_color_bg"));
    }
}

/// An active item calls both uses in order. Cancel painting, then change the layer.
TEST_CASE("active spray cans keep both prompts", "[paint][iuse][lua]") {
    auto& you = start_state();
    auto& can = give(you, "test_spray_can");
    const auto screen = client_screen_test::screen_guard{};
    auto prompts = 0;
    game_client::memory::set_input_provider([&](const int /*timeout*/) {
        REQUIRE(prompts < 2);
        const auto shown = game_client::current_interaction();
        if (++prompts == 1) {
            CHECK(shown.title == "Paint What?");
            return act("QUIT")(shown);
        }
        return pick("Background")(shown);
    });
    can.type->tick(you, can, you.bub_pos());
    game_client::memory::set_input_provider({});
    CHECK(prompts == 2);
    CHECK(can.get_var("PAINT_LAYER") == "2");
}

/// The displayed vehicle part and its base item share the applied tint.
TEST_CASE("paint colors a vehicle part", "[paint][iuse][lua]") {
    auto& you = start_state();
    const auto select = override_option("AUTOSELECT_SINGLE_VALID_TARGET", "false");
    auto& can = give(you, "test_spray_can");
    can.set_var<RGBColor>("PAINT_COLOR", red);
    const auto east = you.bub_pos() + tripoint_east;
    auto& here = get_map();
    REQUIRE(here.add_vehicle(vproto_id("bicycle_test"), east, 0_degrees, 0, 0));
    auto pos = east;
    for (const auto& tile : here.points_in_radius(you.bub_pos(), 1)) {
        if (here.veh_at(tile)) {
            pos = tile;
            break;
        }
    }
    const auto vp = here.veh_at(pos).part_displayed();
    REQUIRE(vp);
    CHECK(
        use({.who = you,
             .it = can,
             .name = "paint_stuff",
             .answers = {pick("Vehicle"), pick("Bicycle"), act("CONFIRM"), act("CONFIRM")}})
        == 1);
    CHECK(vp->part().get_color().fg == red);
    CHECK(vp->part().get_base().get_var<RGBColor>("tint_color", {}) == red);
}

/// A cancelled spray leaves the tile alone. The use action sets the cost of writing.
TEST_CASE("spraying graffiti uses the paint cost", "[paint][iuse][lua]") {
    auto& you = start_state();
    auto& can = give(you, "test_spray_can");
    const auto east = you.bub_pos() + tripoint_east;
    CHECK(
        use({.who = you,
             .it = can,
             .name = "paint_stuff",
             .answers = {pick("Graffiti"), act("RIGHT")}})
        == 0);
    CHECK(said("Never mind."));
    CHECK(
        use({.who = you,
             .it = can,
             .name = "paint_stuff",
             .answers = {pick("Graffiti"), act("RIGHT"), type_in("hi")}})
        == 1);
    CHECK(get_map().graffiti_at(east) == "hi");
    get_map().delete_graffiti(east);
}

/// The roof picker starts at the first adjacent part. Move one tile to the seat below the roof.
TEST_CASE("painting a roof skips the seat", "[paint][iuse][lua]") {
    auto& you = start_state();
    const auto select = override_option("AUTOSELECT_SINGLE_VALID_TARGET", "true");
    auto& can = give(you, "test_spray_can");
    can.set_var<RGBColor>("PAINT_COLOR", red);
    const auto seat = you.bub_pos() + tripoint(1, 1, 0);
    auto& here = get_map();
    auto* car = here.add_vehicle(vproto_id("golf_cart_test"), seat, 0_degrees, 0, 0);
    REQUIRE(car);
    const auto vp = here.veh_at(seat);
    REQUIRE(vp);
    const auto top = car->roof_at_part(vp->part_index());
    REQUIRE(top >= 0);
    CHECK(
        use({.who = you,
             .it = can,
             .name = "paint_stuff",
             .answers = {pick("Vehicle Roof"), act("RIGHT"), act("CONFIRM"), act("CONFIRM")}})
        == 1);
    CHECK(car->part(top).get_color().fg == red);
    REQUIRE(vp.part_displayed());
    CHECK_FALSE(vp.part_displayed()->part().get_color().fg == red);
}

/// Paint in tile order and stop before the next tile would exceed the remaining charges.
TEST_CASE("paint runs out part way through a row", "[paint][iuse][lua]") {
    auto& you = start_state();
    auto& can = give(you, "test_spray_can");
    can.set_var<RGBColor>("PAINT_COLOR", red);
    can.ammo_set(can.ammo_default(), 1);
    REQUIRE(can.ammo_remaining() == 1);
    auto& here = get_map();
    auto& first = *here.ter_vars(you.bub_pos());
    auto& last = *here.ter_vars(you.bub_pos() + tripoint_east);
    first.erase_color_vars();
    last.erase_color_vars();
    CHECK(
        use({.who = you,
             .it = can,
             .name = "paint_stuff",
             .answers = {pick("Terrain"), act("CONFIRM"), act("RIGHT"), act("CONFIRM")}})
        == 1);
    CHECK(first.get<RGBColor>("tint_color") == red);
    CHECK_FALSE(last.contains("tint_color"));
    CHECK(said("has 0 charges but needs 2."));
    first.erase_color_vars();
    last.erase_color_vars();
}
