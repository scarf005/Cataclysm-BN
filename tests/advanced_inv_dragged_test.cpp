#include "../src/map/map.h"
#include "advanced_inv_area.h"
#include "advanced_inv_pane.h"
#include "avatar.h"
#include "catch/catch.hpp"
#include "item.h"
#include "state_helpers.h"
#include "uistate.h"
#include "vehicle/vehicle.h"

#include <array>
#include <utility>

namespace {

/// Puts the dragged vehicle area in every slot. This test uses only the AIM_DRAGGED slot.
auto make_dragged_squares() -> std::array<advanced_inv_area, NUM_AIM_LOCATIONS> {
    const auto dragged = advanced_inv_area(
        AIM_DRAGGED, point(22, 1), tripoint_rel_ms::zero(), "Grabbed Vehicle", "GR", "D",
        "ITEMS_DRAGGED_CONTAINER", AIM_DRAGGED);
    return [&]<size_t... I>(std::index_sequence<I...>) {
        return std::array<advanced_inv_area, NUM_AIM_LOCATIONS>{((void)I, dragged)...};
    }(std::make_index_sequence<NUM_AIM_LOCATIONS>{});
}

} // namespace

/// Checks the pane of a grabbed cart with empty cargo and a rock on the ground under it (issue
/// #7581). Loads the pane the way the advanced inventory does on open and on re-entry. Expects the
/// cart cargo in the pane. With the ground in the pane, moved items drop on the ground.
TEST_CASE("shows_grabbed_cart_cargo_when_cargo_is_empty_and_ground_has_items", "[advanced_inv]") {
    clear_all_state();
    auto& here = get_map();
    auto& u = get_avatar();
    const auto origin = tripoint_bub_ms(60, 60, 0);
    u.setpos(origin);
    const auto cart_pos = origin + tripoint_rel_ms::east();
    REQUIRE(here.add_vehicle(vproto_id("shopping_cart"), cart_pos, 0_degrees, 0, 0) != nullptr);
    u.grab(OBJECT_VEHICLE, tripoint_rel_ms::east());
    REQUIRE(u.get_grab_type() == OBJECT_VEHICLE);
    here.add_item(cart_pos, item::spawn("rock"));
    auto squares = make_dragged_squares();
    auto& dragged = squares[AIM_DRAGGED];
    dragged.init();
    REQUIRE(dragged.can_store_in_vehicle());
    dragged.veh->get_items(dragged.vstor).clear();
    REQUIRE_FALSE(here.i_at(cart_pos).empty());

    const auto is_re_enter = GENERATE(false, true);
    CAPTURE(is_re_enter);
    auto save_state = advanced_inv_pane_save_state{.area_idx = AIM_DRAGGED, .in_vehicle = false};
    auto pane = advanced_inventory_pane();
    pane.save_state = &save_state;
    pane.load_settings(AIM_DRAGGED, squares, is_re_enter);

    CHECK(pane.get_area() == AIM_DRAGGED);
    CHECK(pane.in_vehicle());
    clear_all_state();
}
