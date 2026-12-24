#include "advanced_inv.h"
#include "avatar.h"
#include "calendar.h"
#include "catch/catch.hpp"
#include "client_screen_support.h"
#include "engine_client/engine_client_component.h"
#include "engine_client/engine_client_world.h"
#include "game_inventory.h"
#include "inventory_ui.h"
#include "item.h"
#include "map/map.h"
#include "map_helpers.h"
#include "options_helpers.h"
#include "output.h"
#include "player_helpers.h"
#include "state_helpers.h"
#include "uistate.h"
#include "utils/string_utils.h"

#include <algorithm>
#include <cstdint>
#include <numeric>
#include <optional>
#include <ranges>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace {
namespace ec = engine_client;
using namespace client_screen_test;

constexpr auto test_pos = tripoint_bub_ms{60, 60, 0};

auto part(const ec::screen_view& screen, const std::string& id) -> const ec::component& {
    REQUIRE(screen.root);
    const auto* const found = ec::find_component(*screen.root, id);
    INFO(id);
    REQUIRE(found != nullptr);
    return *found;
}
template <typename Body>
auto body_of(const ec::screen_view& screen, const std::string& id) -> const Body& {
    const auto& component = part(screen, id);
    REQUIRE(std::holds_alternative<Body>(component.body));
    return std::get<Body>(component.body);
}
auto rows_of(const ec::screen_view& screen, const std::string& id) -> const std::vector<ec::row>& {
    return body_of<ec::list_body>(screen, id).rows;
}
auto row_ids(const ec::screen_view& screen, const std::string& id) -> std::vector<std::string> {
    return rows_of(screen, id) | std::views::transform(&ec::row::id)
         | std::ranges::to<std::vector>();
}
auto has_row(const ec::screen_view& screen, const std::string& list, const std::string& id)
    -> bool {
    return std::ranges::contains(row_ids(screen, list), id);
}
auto row_named(const ec::screen_view& screen, const std::string& list, const std::string& id)
    -> const ec::row& {
    const auto& rows = rows_of(screen, list);
    const auto found = std::ranges::find(rows, id, &ec::row::id);
    INFO(id);
    REQUIRE(found != rows.end());
    return *found;
}
auto offers(const ec::screen_view& screen, const std::string& id) -> bool {
    return std::ranges::contains(screen.affordances, id, &ec::affordance::id);
}
/// The screen reads its model only: a small and a large terminal publish the same screen.
auto check_same_at_both_sizes() -> void {
    const auto [narrow, wide] = at_both_sizes();
    CHECK(narrow == wide);
}

/// The avatar, cleared, carrying a backpack with a stone and a cube in it.
struct carried_items {
    avatar& you = get_avatar();
    item* rock = nullptr;
    item* cube = nullptr;

    carried_items() {
        clear_character(you, false);
        you.worn.push_back(item::spawn("test_backpack"));
        rock = &you.i_add(item::spawn("test_rock", calendar::turn));
        cube = &you.i_add(item::spawn("test_1kg_cube", calendar::turn));
    }
};

const auto rock_row = std::string{"item:test_rock"};
const auto cube_row = std::string{"item:test_1kg_cube"};

} // namespace

/// A client selects a row before invoking a drag action. Check the item after the common
/// inventory closes and ensure a selection-only inventory cannot invoke either action.
TEST_CASE("inventory clients can take off and drop the focused item", "[inventory_screens][mcp]") {
    clear_all_state();
    const auto carried = carried_items{};
    auto& you = carried.you;
    const auto guard = screen_guard{};
    SECTION("pick only") {
        auto selector = inventory_pick_selector(you);
        selector.add_character_items(you);
        open_stack([&] { CHECK(selector.execute() == nullptr); },
                   [&](const snapshot_t&, const ec::screen_view& screen) {
                       CHECK_FALSE(offers(screen, "TAKE_OFF"));
                       CHECK_FALSE(offers(screen, "DROP"));
                       return run_action("QUIT");
                   });
    }

    const auto act = [&](const std::string& row, const std::string& action) {
        auto reads = 0;
        open_stack([&] { game_menus::inv::common(you); },
                   [&](const snapshot_t&, const ec::screen_view& screen) {
                       REQUIRE(screen.kind == "inventory");
                       if (++reads == 1) {
                           const auto check_key = [&](const auto& id, const auto& key) {
                               const auto it =
                                   std::ranges::find(screen.affordances, id, &ec::affordance::id);
                               REQUIRE(it != screen.affordances.end());
                               CHECK(std::ranges::contains(it->keys, key));
                           };
                           check_key("TAKE_OFF", "T");
                           check_key("DROP", "d");
                           return invoke_event(screen, "inventory:select", {.row = row});
                       }
                       REQUIRE(reads == 2);
                       REQUIRE(screen.focus_row == row);
                       return invoke_event(screen, action);
                   });
        CHECK(reads == 2);
    };

    SECTION("worn") {
        you.worn.push_back(item::spawn("test_longshirt"));
        auto* const shirt = you.worn.back();
        act("item:test_longshirt", "TAKE_OFF");
        CHECK_FALSE(you.is_wearing(*shirt));
        CHECK(you.has_item(*shirt));
    }
    SECTION("carried or wielded") {
        SECTION("carried") { REQUIRE_FALSE(you.is_wielding(*carried.rock)); }
        SECTION("wielded") { REQUIRE(you.wield(*carried.rock)); }
        act(rock_row, "DROP");
        process_activity(you);
        CHECK(std::ranges::contains(get_map().i_at(you.bub_pos()), carried.rock));
        CHECK(you.has_item(*carried.cube));
    }
}

TEST_CASE(
    "inventory clients refresh gear sections after wield and wear", "[inventory_screens][mcp]") {
    clear_all_state();
    const auto carried = carried_items{};
    auto& you = carried.you;
    you.i_add(item::spawn("test_longshirt"));
    const auto guard = screen_guard{};

    const auto equip_and_verify =
        [&](const std::string& row, const std::string& action, const std::string& expected_group) {
            auto reads = 0;
            auto found_in_group = false;
            open_stack([&] { game_menus::inv::common(you); },
                       [&](const snapshot_t&, const ec::screen_view& screen) {
                           REQUIRE(screen.kind == "inventory");
                           if (++reads == 1) {
                               return invoke_event(screen, "inventory:select", {.row = row});
                           }
                           if (reads == 2) {
                               REQUIRE(screen.focus_row == row);
                               return invoke_event(screen, action);
                           }
                           REQUIRE(reads == 3);
                           auto current_group = std::string{};
                           for (const auto& entry : rows_of(screen, "inventory:items")) {
                               if (!entry.selectable) {
                                   current_group = entry.id;
                               } else if (entry.id == row) {
                                   found_in_group = (current_group == expected_group);
                               }
                           }
                           return run_action("QUIT");
                       });
            CHECK(reads == 3);
            CHECK(found_in_group);
        };

    SECTION("wield") {
        equip_and_verify(rock_row, "WIELD", "category:WEAPON_HELD");
        CHECK(you.is_wielding(*carried.rock));
    }
    SECTION("wear") {
        equip_and_verify("item:test_longshirt", "WEAR", "category:ITEMS_WORN");
        CHECK(you.is_wearing(itype_id("test_longshirt")));
    }
}

/// The inventory selector used to publish only its drawn terminal. This opens the real pick
/// selector over the avatar's items and checks that the entries are rows under the headings of
/// their categories, keyed by the letters that pick them natively; that a client's select moves
/// the cursor; that a client's filter hides the rows it does not match; and that Enter on a row a
/// client runs picks that item, as the native CONFIRM does.
TEST_CASE(
    "the inventory selector publishes its entries and picks the one a client runs",
    "[inventory_screens][engine_client_component]") {
    clear_all_state();
    const auto carried = carried_items{};
    const auto guard = screen_guard{};
    auto selector = inventory_pick_selector(carried.you);
    selector.add_character_items(carried.you);
    auto* picked = static_cast<item*>(nullptr);
    auto filter = std::string{};
    auto stage = 0;
    open_stack(
        [&] { picked = selector.execute(); },
        [&](const snapshot_t&, const ec::screen_view& screen) {
            switch (stage++) {
                case 0: {
                    CHECK(screen.kind == "inventory");
                    CHECK(screen.role == "screen");
                    CHECK(body_of<ec::list_body>(screen, "inventory:items").selection == "single");
                    const auto& rows = rows_of(screen, "inventory:items");
                    REQUIRE_FALSE(rows.empty());
                    // A category heads the rows after it, and is no row a client picks.
                    CHECK(rows.front().header);
                    CHECK_FALSE(rows.front().selectable);
                    // The worn backpack is listed with the carried items, whatever the width.
                    CHECK(has_row(screen, "inventory:items", "item:test_backpack"));
                    const auto& rock = row_named(screen, "inventory:items", rock_row);
                    CHECK(rock.enabled);
                    CHECK(rock.label == remove_color_tags(carried.rock->display_name()));
                    CHECK(
                        rock.hotkey
                        == (carried.rock->invlet != 0
                                ? std::string(1, carried.rock->invlet)
                                : std::string{}));
                    CHECK(offers(screen, "inventory:filter"));
                    // The registered actions of the selector are offered beside its own.
                    CHECK(offers(screen, "TOGGLE_FAVORITE"));
                    CHECK(offers(screen, "EXAMINE"));
                    return invoke_event(screen, "inventory:select", {.row = cube_row});
                }
                case 1:
                    CHECK(screen.focus_row == cube_row);
                    CHECK(row_named(screen, "inventory:items", cube_row).selected);
                    check_same_at_both_sizes();
                    filter = carried.cube->tname();
                    return invoke_event(screen, "inventory:filter", {.text = filter});
                case 2:
                    CHECK(body_of<ec::list_body>(screen, "inventory:items").filter == filter);
                    CHECK(has_row(screen, "inventory:items", cube_row));
                    CHECK_FALSE(has_row(screen, "inventory:items", rock_row));
                    REQUIRE(offers(screen, "bn:activate:inventory:select"));
                    return invoke_event(screen, "bn:activate:inventory:select", {.row = cube_row});
                default:
                    FAIL_CHECK("the selector reads input after it closed");
                    return run_action("QUIT");
            }
        });
    CHECK(stage == 3);
    CHECK(picked == carried.cube);
}

/// Read a damaged shirt from the serialized inventory. Its condition marker keeps its own
/// color, and its sprite uses the same appearance as the map inventory.
TEST_CASE(
    "inventory rows publish the native item markup and appearance on the wire",
    "[inventory_screens][engine_client_component]") {
    clear_all_state();
    const auto carried = carried_items{};
    auto bar = override_option("ITEM_HEALTH_BAR", "true");
    auto& shirt = carried.you.i_add(item::spawn("test_longshirt"));
    shirt.set_damage(shirt.max_damage() / 2);
    const auto guard = screen_guard{};
    auto selector = inventory_pick_selector(carried.you);
    selector.add_character_items(carried.you);
    open_stack([&] { selector.execute(); },
               [&](const snapshot_t&, const ec::screen_view& screen) {
                   const auto& row = row_named(screen, "inventory:items", "item:test_longshirt");
                   REQUIRE(row.look);
                   CHECK(*row.look == ec::world::item_appearance(shirt));
                   const auto wire = top_json();
                   const auto& rows = wire.at("root").at("child").at("children").at(0).at("rows");
                   const auto found = std::ranges::find_if(rows, [&](const auto& entry) {
                       return entry.at("id").template get<std::string>() == row.id;
                   });
                   REQUIRE(found != rows.end());
                   const auto markup = found->at("markup").get<std::string>();
                   CHECK(markup == replace_colors(shirt.display_name()));
                   CHECK(markup.contains("<color_"));
                   CHECK(found->at("color").get<std::string>()
                         == string_from_color(shirt.color_in_inventory()));
                   CHECK(found->at("look").at("kind").get<std::string>() == "item");
                   CHECK(found->at("look").at("id").get<std::string>() == shirt.typeId().str());
                   CHECK(found->at("look").at("glyph").get<std::string>() == shirt.symbol());
                   const auto& facts = found->at("item");
                   CHECK(facts.at("slot").get<std::string>() == "carried");
                   CHECK(facts.at("count").get<int>() == 1);
                   CHECK(facts.at("volume_ml").get<int>() == units::to_milliliter(shirt.volume()));
                   CHECK(facts.at("damage").at("current").get<int>() == shirt.damage());
                   CHECK(facts.at("covers").get<std::vector<std::string>>().front() == "arm_l");
                   CHECK_FALSE(facts.contains("storage_ml"));
                   CHECK_FALSE(facts.contains("contents"));
                   // A heading stands for no item.
                   CHECK_FALSE(rows.at(0).contains("item"));
                   return run_action("QUIT");
               });
}

/// The drop selector marks amounts of its entries. This opens the real selector over a stack of
/// stones and a cube and checks that a client's count marks that many stones, which the
/// list of marked entries then shows; that a client's mark toggles the whole cube on and off, as
/// the native letter does; and that the native CONFIRM drops the marked stones only.
TEST_CASE(
    "the drop selector publishes the amounts a client marks and drops them",
    "[inventory_screens][engine_client_component]") {
    clear_all_state();
    const auto carried = carried_items{};
    // The stones are counted by charges: one entry of several.
    for (auto i = 0; i < 2; ++i) { carried.you.i_add(item::spawn("test_rock", calendar::turn)); }
    const auto stones = static_cast<std::uint64_t>(carried.rock->count());
    REQUIRE(stones > 2);
    const auto guard = screen_guard{};
    auto selector = inventory_drop_selector(carried.you);
    selector.add_character_items(carried.you);
    auto dropped = drop_locations{};
    auto stage = 0;
    open_stack(
        [&] { dropped = selector.execute(); },
        [&](const snapshot_t&, const ec::screen_view& screen) {
            switch (stage++) {
                case 0: {
                    CHECK(screen.kind == "inventory_drop");
                    CHECK(body_of<ec::list_body>(screen, "inventory:items").selection == "count");
                    const auto& rocks = row_named(screen, "inventory:items", rock_row);
                    CHECK(rocks.selected_count == std::optional<std::uint64_t>{0});
                    CHECK(rocks.max == std::optional<std::uint64_t>{stones});
                    CHECK(offers(screen, "inventory:mark"));
                    // Enter does not run a row here: it drops what is marked.
                    CHECK_FALSE(offers(screen, "bn:activate:inventory:select"));
                    CHECK(offers(screen, "CONFIRM"));
                    REQUIRE(offers(screen, "inventory:count"));
                    return invoke_event(screen, "inventory:count", {.row = rock_row, .count = 2});
                }
                case 1: {
                    CHECK(row_named(screen, "inventory:items", rock_row).selected_count
                          == std::optional<std::uint64_t>{2});
                    CHECK(screen.focus_row == rock_row);
                    const auto& marked =
                        row_named(screen, "inventory:marked", "marked:" + rock_row);
                    CHECK(marked.look == ec::world::item_appearance(*carried.rock));
                    CHECK_FALSE(marked.markup.empty());
                    return invoke_event(screen, "inventory:mark", {.row = cube_row});
                }
                case 2:
                    CHECK(row_named(screen, "inventory:items", cube_row).selected_count
                          == std::optional<std::uint64_t>{1});
                    CHECK(has_row(screen, "inventory:marked", "marked:" + cube_row));
                    check_same_at_both_sizes();
                    return invoke_event(screen, "inventory:mark", {.row = cube_row});
                case 3:
                    CHECK(row_named(screen, "inventory:items", cube_row).selected_count
                          == std::optional<std::uint64_t>{0});
                    CHECK_FALSE(has_row(screen, "inventory:marked", "marked:" + cube_row));
                    return run_action("CONFIRM");
                default:
                    FAIL_CHECK("the selector reads input after it closed");
                    return run_action("QUIT");
            }
        });
    CHECK(stage == 4);
    const auto total = std::accumulate(
        dropped.begin(), dropped.end(), 0,
        [](const int sum, const drop_location& entry) { return sum + entry.count; });
    CHECK(total == 2);
    CHECK(std::ranges::all_of(dropped, [](const drop_location& entry) {
        return entry.loc && entry.loc->typeId() == itype_id("test_rock");
    }));
}

/// The compare selector marks two entries and returns them. This opens the real selector and
/// checks that a client's mark switches an entry on, as the native letter does, and that marking a
/// second entry returns both, as natively; it offers no amounts.
TEST_CASE(
    "the compare selector returns the two entries a client marks",
    "[inventory_screens][engine_client_component]") {
    clear_all_state();
    const auto carried = carried_items{};
    const auto guard = screen_guard{};
    auto selector = inventory_compare_selector(carried.you);
    selector.add_character_items(carried.you);
    auto compared = std::pair<const item*, const item*>{};
    auto stage = 0;
    open_stack(
        [&] { compared = selector.execute(); },
        [&](const snapshot_t&, const ec::screen_view& screen) {
            switch (stage++) {
                case 0:
                    CHECK(screen.kind == "inventory_compare");
                    CHECK(body_of<ec::list_body>(screen, "inventory:items").selection == "multi");
                    CHECK(row_named(screen, "inventory:items", rock_row).toggled == false);
                    CHECK_FALSE(offers(screen, "inventory:count"));
                    REQUIRE(offers(screen, "inventory:mark"));
                    return invoke_event(screen, "inventory:mark", {.row = rock_row});
                case 1:
                    CHECK(row_named(screen, "inventory:items", rock_row).toggled == true);
                    return invoke_event(screen, "inventory:mark", {.row = cube_row});
                default:
                    FAIL_CHECK("the selector reads input after it closed");
                    return run_action("QUIT");
            }
        });
    CHECK(stage == 2);
    CHECK(compared.first == carried.rock);
    CHECK(compared.second == carried.cube);
}

/// The item comparison used to publish only its drawn terminal. This opens the real comparison of
/// two items and checks that each is a pane titled with its name over its facts, the same at any
/// terminal size, and that the native QUIT closes it.
TEST_CASE(
    "the item comparison publishes the facts of both items",
    "[inventory_screens][engine_client_component]") {
    clear_all_state();
    const auto carried = carried_items{};
    const auto guard = screen_guard{};
    auto stage = 0;
    open_stack(
        [&] { game_menus::inv::compare(*carried.rock, *carried.cube); },
        [&](const snapshot_t&, const ec::screen_view& screen) {
            switch (stage++) {
                case 0:
                    CHECK(screen.kind == "item_compare");
                    CHECK(screen.role == "screen");
                    CHECK(body_of<ec::panel_body>(screen, "compare:left").title
                          == carried.rock->tname());
                    CHECK(body_of<ec::panel_body>(screen, "compare:right").title
                          == carried.cube->tname());
                    CHECK_FALSE(body_of<ec::text_body>(screen, "compare:left:info").markup.empty());
                    CHECK_FALSE(
                        body_of<ec::text_body>(screen, "compare:right:info").markup.empty());
                    check_same_at_both_sizes();
                    return run_action("QUIT");
                default:
                    FAIL_CHECK("the comparison reads input after it closed");
                    return run_action("QUIT");
            }
        });
    CHECK(stage == 1);
}

/// The advanced inventory used to publish only its drawn terminal. This opens the real screen with
/// a cube carried and a platinum bit on the ground, and checks that each pane lists the items of
/// its square; that a client's select on the other pane moves its cursor and makes it the source
/// of a move, as the native keys do; that a client's filter of a pane hides the items it does not
/// match; and that the native QUIT closes it.
TEST_CASE(
    "the advanced inventory publishes both panes and follows a client's select",
    "[inventory_screens][engine_client_component]") {
    clear_all_state();
    clear_map();
    const auto saved = restore_on_out_of_scope<advanced_inv_save_state>(uistate.transfer_save);
    uistate.transfer_save = advanced_inv_save_state{};
    uistate.transfer_save.active_left = true;
    uistate.transfer_save.saved_area = AIM_INVENTORY;
    uistate.transfer_save.saved_area_right = AIM_CENTER;
    uistate.transfer_save.pane.area_idx = AIM_INVENTORY;
    uistate.transfer_save.pane_right.area_idx = AIM_CENTER;
    const auto keep_filter = override_option("AIM_AUTORESET_FILTER", "false");
    auto& you = get_avatar();
    clear_character(you, false);
    you.setpos(map_local_to_abs(get_map(), test_pos));
    // The screen closes at once while the avatar owes moves.
    you.set_moves(100);
    you.worn.push_back(item::spawn("test_backpack"));
    you.i_add(item::spawn("test_1kg_cube", calendar::turn));
    get_map().add_item(test_pos, item::spawn("test_platinum_bit", calendar::turn));
    const auto bit_row = std::string{"item:test_platinum_bit"};
    const auto guard = screen_guard{};
    auto stage = 0;
    open_stack(
        [&] { create_advanced_inv(); },
        [&](const snapshot_t&, const ec::screen_view& screen) {
            switch (stage++) {
                case 0:
                    CHECK(screen.kind == "advanced_inventory");
                    CHECK(screen.role == "screen");
                    CHECK(screen.focus_component == "aim:left:items");
                    CHECK(has_row(screen, "aim:left:items", cube_row));
                    CHECK(has_row(screen, "aim:right:items", bit_row));
                    CHECK(row_named(screen, "aim:left:items", cube_row).item);
                    CHECK(row_named(screen, "aim:right:items", bit_row).item);
                    CHECK(offers(screen, "MOVE_ITEM_STACK"));
                    REQUIRE(offers(screen, "aim:right:select"));
                    {
                        const auto& stats = body_of<ec::panel_body>(screen, "aim:left").stats;
                        CHECK(std::ranges::contains(
                            stats, std::string{"filter_autoreset"}, &ec::panel_stat::key));
                        // Nothing carried can be put away into a vehicle.
                        CHECK(std::ranges::contains(
                            screen.denials, std::string{"TOGGLE_VEH"}, &ec::denial::id));
                    }
                    return invoke_event(screen, "aim:right:select", {.row = bit_row});
                case 1:
                    CHECK(screen.focus_component == "aim:right:items");
                    CHECK(screen.focus_row == bit_row);
                    CHECK(row_named(screen, "aim:right:items", bit_row).selected);
                    check_same_at_both_sizes();
                    return invoke_event(screen, "aim:left:filter", {.text = "zzz"});
                case 2:
                    CHECK(body_of<ec::list_body>(screen, "aim:left:items").filter == "zzz");
                    CHECK_FALSE(has_row(screen, "aim:left:items", cube_row));
                    CHECK(has_row(screen, "aim:right:items", bit_row));
                    return run_action("QUIT");
                default:
                    FAIL_CHECK("the screen reads input after it closed");
                    return run_action("QUIT");
            }
        });
    CHECK(stage == 3);
}
