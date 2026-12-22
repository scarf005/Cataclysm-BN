#include "avatar.h"
#include "calendar.h"
#include "catch/catch.hpp"
#include "debug.h"
#include "item.h"
#include "item_conservation.h"
#include "map/map.h"
#include "map_helpers.h"
#include "player_activity.h"
#include "player_helpers.h"
#include "state_helpers.h"
#include "vehicle/veh_interact.h"
#include "vehicle/veh_type.h"
#include "vehicle/vehicle.h"
#include "vehicle/vehicle_part.h"

#include <cstdint>
#include <map>
#include <string>

namespace {

/// Amounts by type, as text that a failed check can show.
auto as_text(const std::map<std::string, std::int64_t>& amounts) -> std::string {
    auto text = std::string{};
    for (const auto& [type, amount] : amounts) {
        text += type + ":" + std::to_string(amount) + " ";
    }
    return text;
}

constexpr auto standing = tripoint_bub_ms{60, 60, 0};
constexpr auto site = standing + tripoint_rel_ms::east();

auto things() -> std::string { return as_text(item_conservation::amounts_around(standing)); }

auto reset() -> avatar& {
    clear_all_state();
    auto& you = get_avatar();
    clear_character(you, false);
    you.setpos(map_local_to_abs(get_map(), standing));
    you.worn.push_back(item::spawn("test_backpack"));
    set_time(calendar::turn_zero + 12_hours);
    return you;
}

/// A vehicle of two frames in a row and the activity that ends by adding a third one.
auto start_frame_install(avatar& you) -> vehicle& {
    auto& here = get_map();
    auto* const veh = here.add_vehicle(vproto_id("none"), site, 0_degrees, 0, 0);
    REQUIRE(veh != nullptr);
    const auto frame = vpart_id("test_plank_frame");
    REQUIRE(veh->install_part(tripoint_mnt_veh(0, 0, 0), frame, true) == 0);
    REQUIRE(veh->install_part(tripoint_mnt_veh(1, 0, 0), frame, true) == 1);
    here.add_vehicle_to_cache(veh);
    you.i_add(item::spawn("test_plank"));
    you.i_add(item::spawn("test_charged_welder", calendar::turn, 200));
    you.invalidate_crafting_inventory();

    const auto at = map_local_to_abs(here, veh->bub_part_location(0));
    you.assign_activity(activity_id("ACT_VEHICLE"), 1, static_cast<int>('i'));
    you.activity->values = {at.x(), at.y(), at.z(), 2, 0, 0, 0};
    you.activity->str_values.push_back(frame.str());
    return *veh;
}

} // namespace

/// The frame next to the new one can be gone when the installation ends. The part has no place
/// then, and the character must keep the materials and the charges of the tools.
TEST_CASE("a vehicle part without a place costs nothing", "[vehicle][conservation]") {
    const auto cleanup = on_out_of_scope([] { clear_all_state(); });
    auto& you = reset();
    auto& veh = start_frame_install(you);
    const auto before = things();
    veh.remove_part(1);
    veh.part_removal_cleanup();
    REQUIRE(veh.part_count() == 1);

    const auto message = capture_debugmsg_during([&] { veh_interact::complete_vehicle(you); });
    CHECK(message.contains("install part fails"));
    CHECK(veh.part_count() == 1);
    CHECK(things() == before);
}
