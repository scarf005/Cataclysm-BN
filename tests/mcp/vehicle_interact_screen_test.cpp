#include "avatar.h"
#include "calendar.h"
#include "cata_utility.h"
#include "catch/catch.hpp"
#include "client_screen_support.h"
#include "engine_client/engine_client_component.h"
#include "engine_client/engine_client_state.h"
#include "hsv_color.h"
#include "item.h"
#include "map/map.h"
#include "map_helpers.h"
#include "player_activity.h"
#include "player_helpers.h"
#include "state_helpers.h"
#include "type_id.h"
#include "units_angle.h"
#include "vehicle/veh_interact.h"
#include "vehicle/veh_type.h"
#include "vehicle/vehicle.h"
#include "vehicle/vehicle_part.h"

#include <algorithm>
#include <cstddef>
#include <memory>
#include <ranges>
#include <string>
#include <variant>
#include <vector>

namespace {
namespace ec = engine_client;
using namespace client_screen_test;

auto part(const ec::screen_view& screen, const std::string& id) -> const ec::component& {
    REQUIRE(screen.root);
    const auto* const found = ec::find_component(*screen.root, id);
    INFO(id);
    REQUIRE(found != nullptr);
    return *found;
}
auto has_part(const ec::screen_view& screen, const std::string& id) -> bool {
    return screen.root && ec::find_component(*screen.root, id) != nullptr;
}
auto grid_of(const ec::screen_view& screen) -> const ec::grid_body& {
    const auto& component = part(screen, "veh:blueprint");
    REQUIRE(std::holds_alternative<ec::grid_body>(component.body));
    return std::get<ec::grid_body>(component.body);
}
auto list_of(const ec::screen_view& screen, const std::string& id) -> const ec::list_body& {
    const auto& component = part(screen, id);
    REQUIRE(std::holds_alternative<ec::list_body>(component.body));
    return std::get<ec::list_body>(component.body);
}
auto tabs_of(const ec::screen_view& screen) -> const ec::tabs_body& {
    const auto& component = part(screen, "veh:install:tabs");
    REQUIRE(std::holds_alternative<ec::tabs_body>(component.body));
    return std::get<ec::tabs_body>(component.body);
}
auto offers(const ec::screen_view& screen, const std::string& id) -> bool {
    return std::ranges::contains(screen.affordances, id, &ec::affordance::id);
}
auto affordance_of(const ec::screen_view& screen, const std::string& id) -> const ec::affordance& {
    const auto found = std::ranges::find(screen.affordances, id, &ec::affordance::id);
    INFO(id);
    REQUIRE(found != screen.affordances.end());
    return *found;
}
auto has_stat(const ec::screen_view& screen, const std::string& key) -> bool {
    const auto& stats = std::get<ec::panel_body>(part(screen, "veh").body).stats;
    return std::ranges::contains(stats, key, &ec::panel_stat::key);
}
/// The tab of the install list that is shown.
auto shown_tab(const ec::tabs_body& tabs) -> std::string {
    const auto found = std::ranges::find_if(tabs.tabs, &ec::tab_entry::selected);
    return found == tabs.tabs.end() ? std::string{} : found->id;
}
/// The cells that show a part of the vehicle.
auto part_cells(const ec::grid_body& grid) -> std::vector<ec::grid_cell> {
    return grid.cells
         | std::views::filter([](const ec::grid_cell& cell) { return cell.glyph != " "; })
         | std::ranges::to<std::vector>();
}
auto row_ids_of(const ec::list_body& list) -> std::vector<std::string> {
    return list.rows | std::views::transform(&ec::row::id) | std::ranges::to<std::vector>();
}
/// The row ids the parts list gives the parts at the mount `at` of `veh`.
auto part_rows_at(const vehicle& veh, const tripoint_mnt_veh& at) -> std::vector<std::string> {
    return veh.parts_at_relative(at, true)
         | std::views::transform([](const int index) { return "part:" + std::to_string(index); })
         | std::ranges::to<std::vector>();
}

/// A bicycle east of the avatar, three squares long from mount -1,0 to 1,0, in daylight so the
/// avatar can see to work on it.
auto bicycle_beside_avatar(const units::angle facing = 0_degrees) -> vehicle& {
    clear_all_state();
    clear_map();
    auto& you = get_avatar();
    clear_character(you, false);
    set_time(calendar::turn_zero + 12_hours);
    auto* const veh = get_map().add_vehicle(
        vproto_id("bicycle_test"), you.bub_pos() + tripoint_rel_ms(5, 0, 0), facing, 0, 0);
    REQUIRE(veh != nullptr);
    return *veh;
}

} // namespace

/// The vehicle screen used to publish only its drawn terminal. This opens it on a bicycle and
/// checks that the vehicle is a grid of its mounts, front up, with the cursor on the mount it was
/// opened at; that a client's pick of a square moves the cursor there and lists the parts under
/// it; that the tasks that cannot start say why; and that in the remove task a client moves the
/// cursor to a part and picks it, which ends the screen with the removal as the native confirm
/// does.
TEST_CASE(
    "the vehicle screen publishes the vehicle and removes the part a client picks",
    "[vehicle_interact_screen][engine_client_component]") {
    const auto turn = restore_on_out_of_scope<time_point>{calendar::turn};
    auto& veh = bicycle_beside_avatar();
    auto& you = get_avatar();
    // The remove task needs tools and skill this checks nothing about.
    you.toggle_trait(trait_id("DEBUG_HS"));
    const auto untoggle = on_out_of_scope([&] { you.toggle_trait(trait_id("DEBUG_HS")); });
    const auto guard = screen_guard{};
    const auto front = tripoint_mnt_veh(1, 0, 0);
    auto picked = std::string{};
    auto act = std::unique_ptr<player_activity>{};
    auto stage = 0;
    open_stack(
        [&] { act = veh_interact::run(veh, tripoint_mnt_veh::zero()); },
        [&](const snapshot_t&, const ec::screen_view& screen) {
            switch (stage++) {
                case 0: {
                    CHECK(screen.kind == "vehicle_interact");
                    CHECK(screen.role == "screen");
                    const auto& grid = grid_of(screen);
                    // Mounts -1..1 along x with a square around them, x running up.
                    CHECK(grid.cols == 3);
                    CHECK(grid.rows == 5);
                    CHECK(grid.cells.size() == 15U);
                    CHECK(part_cells(grid).size() == 3U);
                    CHECK(grid.cursor == ec::grid_point{.x = 1, .y = 2});
                    CHECK(screen.focus_row == "mount:0,0");
                    CHECK(std::ranges::all_of(grid.cells, [](const ec::grid_cell& cell) {
                        return cell.affordance == "veh:cursor";
                    }));
                    CHECK(offers(screen, "veh:cursor"));
                    const auto& parts = list_of(screen, "veh:parts");
                    CHECK(row_ids_of(parts) == part_rows_at(veh, tripoint_mnt_veh::zero()));
                    CHECK(parts.selection == "none");
                    CHECK(has_stat(screen, "mass"));
                    CHECK(has_stat(screen, "cargo"));
                    // They only scrolled the drawn panes.
                    CHECK_FALSE(std::ranges::contains(
                        screen.affordances, std::string{"PARTS_LIST_DOWN"}, &ec::affordance::id));
                    {
                        // The headings and columns the drawn overview had.
                        const auto& overview = list_of(screen, "veh:overview").rows;
                        const auto engines =
                            std::ranges::find(overview, "section:ENGINE", &ec::row::id);
                        REQUIRE(engines != overview.end());
                        CHECK(engines->label.starts_with("Engines: Safe"));
                        REQUIRE(std::next(engines) != overview.end());
                        CHECK(std::ranges::contains(
                            std::next(engines)->columns, std::string{"use"},
                            &game_client::interaction_column::key));
                    }
                    // A bicycle has no liquid to siphon and no solid fuel to unload.
                    CHECK_FALSE(affordance_of(screen, "SIPHON").enabled);
                    CHECK_FALSE(affordance_of(screen, "SIPHON").denial.empty());
                    CHECK_FALSE(affordance_of(screen, "UNLOAD").enabled);
                    CHECK(affordance_of(screen, "REMOVE").enabled);
                    CHECK(affordance_of(screen, "QUIT").enabled);
                    return invoke_event(screen, "veh:cursor", {.row = "mount:1,0"});
                }
                case 1: {
                    CHECK(grid_of(screen).cursor == ec::grid_point{.x = 1, .y = 1});
                    CHECK(screen.focus_row == "mount:1,0");
                    CHECK(row_ids_of(list_of(screen, "veh:parts")) == part_rows_at(veh, front));
                    return run_action("REMOVE");
                }
                case 2: {
                    CHECK(screen.focus_component == "veh:parts");
                    CHECK(offers(screen, "veh:parts:select"));
                    CHECK(offers(screen, "bn:activate:veh:parts:select"));
                    // The cursor stays on the square while a part of it is picked.
                    CHECK_FALSE(offers(screen, "veh:cursor"));
                    CHECK(std::ranges::all_of(grid_of(screen).cells, [](const ec::grid_cell& cell) {
                        return cell.affordance.empty();
                    }));
                    const auto& parts = list_of(screen, "veh:parts");
                    REQUIRE(parts.rows.size() >= 2U);
                    CHECK(std::ranges::all_of(parts.rows, &ec::row::selectable));
                    CHECK(std::ranges::count_if(parts.rows, &ec::row::selected) == 1);
                    picked = parts.rows[1].id;
                    CHECK(screen.focus_row != picked);
                    return invoke_event(screen, "veh:parts:select", {.row = picked});
                }
                case 3: {
                    // Selecting only moves the cursor.
                    CHECK(screen.focus_row == picked);
                    const auto& parts = list_of(screen, "veh:parts");
                    const auto found = std::ranges::find(parts.rows, picked, &ec::row::id);
                    REQUIRE(found != parts.rows.end());
                    CHECK(found->selected);
                    return invoke_event(screen, "bn:activate:veh:parts:select", {.row = picked});
                }
                default:
                    FAIL("the screen read input after the removal was picked");
                    return run_action("QUIT");
            }
        });
    CHECK(stage == 4);
    REQUIRE(act != nullptr);
    CHECK(act->id() == activity_id("ACT_VEHICLE"));
    CHECK(act->index == static_cast<int>('o'));
    const auto picked_index = std::stoi(picked.substr(std::string{"part:"}.size()));
    REQUIRE_FALSE(act->str_values.empty());
    CHECK(act->str_values.front() == veh.part(picked_index).info().get_id().str());
    REQUIRE(act->targets.size() == 2);
    CHECK(act->targets[1] == veh.part(picked_index).get_base());
    clear_vehicles();
}

/// The native screen draws the vehicle with the tileset, front up. The published grid named no
/// looks, so a client with a tileset drew letters. This opens the screen on a painted bicycle that
/// faces another way each time: every square with a part names the look of the part shown there,
/// turned with the front up whichever way the bicycle faces, and a square without one names none.
TEST_CASE(
    "the vehicle screen names the look of the part on each square",
    "[vehicle_interact_screen][engine_client_component]") {
    const auto turn = restore_on_out_of_scope<time_point>{calendar::turn};
    const auto facing = GENERATE(0_degrees, 90_degrees, 180_degrees, 270_degrees);
    CAPTURE(to_degrees(facing));
    auto& veh = bicycle_beside_avatar(facing);
    const auto front = veh.part_displayed_at(tripoint_mnt_veh(1, 0, 0));
    REQUIRE(front >= 0);
    veh.part(front).set_color(RGBColor{0x11, 0x22, 0x33, 0xff}, RGBColor{0x44, 0x55, 0x66, 0xff});
    // A part can be mounted sideways: a quarter turn right of the front, which is up, is east.
    const auto rear = veh.part_displayed_at(tripoint_mnt_veh(-1, 0, 0));
    REQUIRE(rear >= 0);
    veh.part(rear).direction = 90_degrees;
    const auto guard = screen_guard{};
    auto opened = false;
    open_stack(
        [&] { veh_interact::run(veh, tripoint_mnt_veh::zero()); },
        [&](const snapshot_t&, const ec::screen_view& screen) {
            opened = true;
            const auto& grid = grid_of(screen);
            CHECK(part_cells(grid).size() == 3U);
            for (const auto& cell : grid.cells) {
                CAPTURE(cell.id);
                if (cell.glyph == " ") {
                    CHECK(cell.looks.empty());
                    continue;
                }
                REQUIRE(cell.looks.size() == 1U);
                REQUIRE(static_cast<std::size_t>(cell.looks.front()) < grid.looks.size());
                const auto& look = grid.looks[cell.looks.front()];
                // The front is the top row, and the squares go back from it.
                const auto shown = veh.part_displayed_at(tripoint_mnt_veh(2 - cell.at.y, 0, 0));
                REQUIRE(shown >= 0);
                const auto id = veh.part(shown).info().get_id().str();
                CHECK(look.kind == "vehicle_part");
                CHECK(look.id == id);
                CHECK(look.tile == "vp_" + id);
                CHECK(look.rotation == (shown == rear ? 3 : 0));
                if (shown == front) {
                    REQUIRE(look.tint);
                    CHECK(look.tint->bg == "#112233");
                    CHECK(look.tint->fg == "#445566");
                }
            }
            for (const auto& look : grid.looks) {
                CHECK(std::ranges::count(grid.looks, look) == 1);
            }
            return run_action("QUIT");
        });
    CHECK(opened);
    clear_vehicles();
}

/// The install task used to be a drawn list. This opens the vehicle screen on a bicycle, moves the
/// cursor off the vehicle to the square in front of it, where only a frame may go, and opens the
/// install task there: it checks that the parts to install are a list under the install tabs,
/// that a client's filter text shows the filter tab with only the parts it matches, and that a
/// client's pick of a tab shows that tab with its parts again, as the native tab keys do.
TEST_CASE(
    "the vehicle screen filters and switches the parts a client may install",
    "[vehicle_interact_screen][engine_client_component]") {
    const auto turn = restore_on_out_of_scope<time_point>{calendar::turn};
    auto& veh = bicycle_beside_avatar();
    const auto guard = screen_guard{};
    auto all_parts = std::vector<std::string>{};
    auto act = std::unique_ptr<player_activity>{};
    const auto unmatched = std::string{"zz no part zz"};
    auto stage = 0;
    open_stack([&] { act = veh_interact::run(veh, tripoint_mnt_veh::zero()); },
               [&](const snapshot_t&, const ec::screen_view& screen) {
                   switch (stage++) {
                       case 0:
                           return invoke_event(screen, "veh:cursor", {.row = "mount:2,0"});
                       case 1: {
                           const auto& grid = grid_of(screen);
                           // The grid grows by the square around the cursor.
                           CHECK(grid.rows == 6);
                           CHECK(grid.cursor == ec::grid_point{.x = 1, .y = 1});
                           CHECK(part_cells(grid).size() == 3U);
                           CHECK(list_of(screen, "veh:parts").rows.empty());
                           CHECK(affordance_of(screen, "INSTALL").enabled);
                           CHECK_FALSE(affordance_of(screen, "REMOVE").enabled);
                           return run_action("INSTALL");
                       }
                       case 2: {
                           CHECK(screen.kind == "vehicle_interact");
                           const auto& tabs = tabs_of(screen);
                           CHECK(tabs.tabs.size() == 8U);
                           CHECK(shown_tab(tabs) == "all");
                           CHECK(tabs.select == "veh:install:tab");
                           const auto& list = list_of(screen, "veh:install:list");
                           REQUIRE_FALSE(list.rows.empty());
                           CHECK(list.rows.front().columns.size() == 1U);
                           CHECK(list.filterable);
                           CHECK(screen.focus_component == "veh:install:list");
                           CHECK(screen.focus_row == list.rows.front().id);
                           CHECK(has_part(screen, "veh:install:details"));
                           CHECK(offers(screen, "veh:install:filter"));
                           CHECK(offers(screen, "bn:activate:veh:install:select"));
                           CHECK_FALSE(offers(screen, "veh:cursor"));
                           all_parts = row_ids_of(list);
                           return invoke_event(screen, "veh:install:filter", {.text = unmatched});
                       }
                       case 3: {
                           CHECK(shown_tab(tabs_of(screen)) == "filter");
                           const auto& list = list_of(screen, "veh:install:list");
                           CHECK(list.rows.empty());
                           CHECK(list.filter == unmatched);
                           CHECK_FALSE(has_part(screen, "veh:install:details"));
                           return invoke_event(screen, "veh:install:tab", {.row = "all"});
                       }
                       case 4: {
                           CHECK(shown_tab(tabs_of(screen)) == "all");
                           CHECK(row_ids_of(list_of(screen, "veh:install:list")) == all_parts);
                           return run_action("QUIT");
                       }
                       case 5:
                           // Back on the vehicle, where the cursor moves again.
                           CHECK(offers(screen, "veh:cursor"));
                           CHECK_FALSE(has_part(screen, "veh:install:tabs"));
                           return run_action("QUIT");
                       default:
                           FAIL("the screen read input after QUIT");
                           return run_action("QUIT");
                   }
               });
    CHECK(stage == 6);
    REQUIRE(act != nullptr);
    CHECK(act->is_null());
    clear_vehicles();
}

/// The drawn overview gave the batteries' net power and each battery's capacity and charge.
TEST_CASE(
    "the vehicle screen publishes the charge of each battery",
    "[vehicle_interact_screen][engine_client_component]") {
    const auto turn = restore_on_out_of_scope<time_point>{calendar::turn};
    bicycle_beside_avatar();
    clear_vehicles();
    auto& you = get_avatar();
    auto* const veh = get_map().add_vehicle(
        vproto_id("bicycle_electric_test"), you.bub_pos() + tripoint_rel_ms(5, 0, 0), 0_degrees,
        100, 0);
    REQUIRE(veh != nullptr);
    const auto guard = screen_guard{};
    auto stage = 0;
    open_stack(
        [&] { veh_interact::run(*veh, tripoint_mnt_veh::zero()); },
        [&](const snapshot_t&, const ec::screen_view& screen) {
            ++stage;
            const auto& overview = list_of(screen, "veh:overview").rows;
            const auto heading = std::ranges::find(overview, "section:BATTERY", &ec::row::id);
            REQUIRE(heading != overview.end());
            CHECK(heading->label.starts_with("Batteries: "));
            REQUIRE(std::next(heading) != overview.end());
            const auto& columns = std::next(heading)->columns;
            CHECK(std::ranges::contains(
                columns, std::string{"capacity"}, &game_client::interaction_column::key));
            CHECK(std::ranges::contains(
                columns, std::string{"status"}, &game_client::interaction_column::key));
            return run_action("QUIT");
        });
    CHECK(stage == 1);
    clear_vehicles();
}
