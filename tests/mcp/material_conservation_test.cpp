#include "avatar.h"
#include "cached_options.h"
#include "calendar.h"
#include "catalua/catalua_impl.h"
#include "catalua_sol.h"
#include "catch/catch.hpp"
#include "client_screen_support.h"
#include "construction.h"
#include "construction_partial.h"
#include "craft/construction_group.h"
#include "craft/consume_requirements.h"
#include "debug.h"
#include "game.h"
#include "game_client/client_command.h"
#include "handle_liquid.h"
#include "init.h"
#include "item.h"
#include "item/stow_weapon.h"
#include "item_conservation.h"
#include "magic/magic.h"
#include "map/map.h"
#include "map_helpers.h"
#include "mcp/mcp_session.h"
#include "overmap/overmapbuffer.h"
#include "player_activity.h"
#include "player_helpers.h"
#include "requirements.h"
#include "state_helpers.h"
#include "trap.h"
#include "uistate.h"
#include "vehicle/veh_interact.h"
#include "vehicle/veh_utils.h"
#include "vehicle/vehicle.h"
#include "vehicle/vehicle_part.h"

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <ranges>
#include <string>

namespace {

using namespace client_screen_test;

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
    if (get_map().partial_con_at(site)) { get_map().partial_con_remove(site); }
    auto& you = get_avatar();
    clear_character(you, false);
    you.setpos(map_local_to_abs(get_map(), standing));
    you.worn.push_back(item::spawn("test_backpack"));
    set_time(calendar::turn_zero + 12_hours);
    return you;
}

auto on_ground(const std::string& id, const int amount) -> void {
    for (const auto _ : std::views::iota(0, amount)) {
        get_map().add_item(standing, item::spawn(id));
    }
}

/// How many components of type `id` lie in the unfinished construction.
auto built_in(const std::string& id) -> int {
    const auto* const found = get_map().partial_con_at(site);
    REQUIRE(found != nullptr);
    auto amount = 0;
    for (const auto* thing : found->components) {
        if (thing->typeId() == itype_id(id)) { ++amount; }
    }
    return amount;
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

/// Confirms every menu of `work`, checks that nothing is taken while one waits, and counts them.
auto menus_before_taking(const std::function<auto()->void>& work) -> int {
    const auto before = things();
    const auto screen = screen_guard{};
    auto menus = 0;
    open_stack(work, [&](const snapshot_t&, const screen_view&) -> input_event {
        ++menus;
        CHECK(things() == before);
        return run_action("CONFIRM");
    });
    return menus;
}

} // namespace

/// A construction with several groups of materials asks which to use for each group. This builds a
/// sign, whose board and posts can both be planks, with every choice for the board, and counts the
/// materials whenever a menu waits: a save from under it must hold them all. At the end the sign
/// holds the three pieces of wood it needs, also when both groups use the same type.
TEST_CASE("construction menus wait before materials are taken", "[construction][conservation]") {
    const auto cleanup = on_out_of_scope([] { clear_all_state(); });
    const auto ui_state = restore_on_out_of_scope<uistatedata>(uistate);
    uistate = uistatedata{};
    const auto board = GENERATE(0, 1, 2);
    CAPTURE(board);
    auto& you = reset();
    on_ground("test_plank", 2);
    on_ground("test_panel", 1);
    you.i_add(item::spawn("test_plank"));
    you.i_add(item::spawn("test_plank"));
    you.invalidate_crafting_inventory();
    get_map().build_map_cache(0, true);
    const auto before = things();

    const auto screen = screen_guard{};
    const auto group = construction_group_str_id("test_plank_sign");
    auto menus = 0;
    auto reads = 0;
    open_stack(
        [] { construction_menu(false); },
        [&](const snapshot_t&, const screen_view& top) -> input_event {
            switch (reads++) {
                case 0:
                    return invoke_event(top, "construction:filter", {.text = group->name()});
                case 1:
                    return invoke_event(
                        top, "bn:activate:construction:select", {.row = "group:" + group.str()});
                case 2:
                    return run_action("RIGHT");
                default:
                    break;
            }
            CHECK(things() == before);
            CHECK(get_map().tr_at(site).is_null());
            const auto moves_down = reads - 4;
            if (menus == 0 && moves_down < board) { return run_action("DOWN"); }
            ++menus;
            return run_action("CONFIRM");
        });
    CHECK(menus > 0);
    CHECK(things() == before);
    CHECK(built_in("test_plank") + built_in("test_panel") == 3);
    CHECK(built_in("test_plank") >= 2);
    REQUIRE(you.activity);
    CHECK(you.activity->id() == activity_id("ACT_BUILD"));
}

/// For a client that falls behind while such a menu waits, the engine closes it before it saves.
/// This checks that no save happens from under the menu, that nothing was taken by then and that no
/// construction starts.
TEST_CASE(
    "a client that falls behind loses no construction materials", "[construction][conservation]") {
    const auto cleanup = on_out_of_scope([] { clear_all_state(); });
    const auto ui_state = restore_on_out_of_scope<uistatedata>(uistate);
    uistate = uistatedata{};
    auto& you = reset();
    on_ground("test_plank", 3);
    on_ground("test_panel", 1);
    // Three on each side: whatever the board takes, the posts have a choice left.
    for (const auto _ : std::views::iota(0, 3)) { you.i_add(item::spawn("test_plank")); }
    you.invalidate_crafting_inventory();
    get_map().build_map_cache(0, true);
    const auto before = things();

    const auto screen = screen_guard{};
    const auto group = construction_group_str_id("test_plank_sign");
    struct client_gone {};
    auto saves = 0;
    auto parting = bn::mcp::parting_save{[&] { ++saves; }};
    auto reads = 0;
    const auto build = [&] {
        open_stack(
            [] { construction_menu(false); },
            [&](const snapshot_t&, const screen_view& top) -> input_event {
                switch (reads++) {
                    case 0:
                        return invoke_event(top, "construction:filter", {.text = group->name()});
                    case 1:
                        return invoke_event(
                            top, "bn:activate:construction:select",
                            {.row = "group:" + group.str()});
                    case 2:
                        return run_action("RIGHT");
                    // The board; the menu for the posts is the one that stays open.
                    case 3:
                        return run_action("CONFIRM");
                    default:
                        break;
                }
                if (!parting.cancels_prompt()) { throw client_gone{}; }
                return input_event(KEY_ESCAPE, input_event_t::keyboard);
            });
    };
    CHECK_NOTHROW(build());
    CHECK(reads == 5);
    CHECK(saves == 0);
    CHECK(things() == before);
    CHECK(get_map().partial_con_at(site) == nullptr);
}

/// Installing a part asks which welder to use when there are two. This counts what the character
/// has while that menu waits, and checks that the finished part costs one plank and the charges.
TEST_CASE("vehicle part menus wait before materials are taken", "[vehicle][conservation]") {
    const auto cleanup = on_out_of_scope([] { clear_all_state(); });
    auto& you = reset();
    get_map().add_item(standing, item::spawn("test_charged_welder", calendar::turn, 200));
    const auto& veh = start_frame_install(you);
    const auto before = things();
    auto expected = item_conservation::amounts_around(standing);
    expected.erase("test_plank#0");
    expected["test_charged_welder#0#charges"] -= 100;

    const auto screen = screen_guard{};
    auto menus = 0;
    open_stack([&] { veh_interact::complete_vehicle(you); },
               [&](const snapshot_t&, const screen_view&) -> input_event {
                   ++menus;
                   CHECK(things() == before);
                   return run_action("CONFIRM");
               });
    CHECK(menus == 1);
    CHECK(veh.part_count() == 3);
    CHECK(things() == as_text(expected));
}

/// Replacing a broken part and removing a part ask which of two welders to use, after a plank or a
/// panel that leaves no choice. This checks that the menu comes before the material is taken, and
/// that the work costs one of it and the charges.
TEST_CASE("repair and removal menus wait before materials are taken", "[vehicle][conservation]") {
    const auto cleanup = on_out_of_scope([] { clear_all_state(); });
    auto& you = reset();
    get_map().add_item(standing, item::spawn("test_charged_welder", calendar::turn, 200));
    auto& veh = start_frame_install(you);
    you.i_add(item::spawn("test_panel"));
    you.invalidate_crafting_inventory();
    auto expected = item_conservation::amounts_around(standing);
    expected["test_charged_welder#0#charges"] -= 100;

    SECTION("repair") {
        veh.set_hp(veh.part(1), 0);
        REQUIRE(veh.part(1).is_broken());
        const auto before = item_conservation::amounts_around(standing);
        CHECK(menus_before_taking([&] { veh_utils::repair_part(veh, veh.part(1), you); }) == 1);
        CHECK(veh.part_count() == 2);
        CHECK_FALSE(veh.part(1).is_broken());
        const auto after = item_conservation::amounts_around(standing);
        CHECK(after.at("test_charged_welder#0#charges")
              == before.at("test_charged_welder#0#charges") - 100);
        CHECK_FALSE(you.has_amount(itype_id("test_plank"), 1));
    }
    SECTION("removal") {
        you.activity->index = 'o';
        you.activity->values[6] = 1;
        expected.erase("test_panel#0");
        ++expected["test_plank#0"];
        CHECK(menus_before_taking([&] { veh_interact::complete_vehicle(you); }) == 1);
        CHECK(veh.part_count() == 1);
        CHECK(things() == as_text(expected));
    }
}

/// A spell takes its materials from the caster only. The first group of this one is a plank and
/// the second a plank or a panel, so the menu must come before the first plank is taken, and
/// materials on the ground must stay.
TEST_CASE("a spell asks before it takes materials", "[magic][conservation]") {
    const auto cleanup = on_out_of_scope([] { clear_all_state(); });
    auto& you = reset();
    on_ground("test_plank", 5);
    for (const auto* const id : {"test_plank", "test_plank", "test_panel"}) {
        you.i_add(item::spawn(id));
    }
    you.invalidate_crafting_inventory();
    const auto cast = spell(spell_id("test_spell_with_materials"));
    CHECK(menus_before_taking([&] { cast.use_components(you); }) == 1);
    CHECK(you.amount_of(itype_id("test_plank")) + you.amount_of(itype_id("test_panel")) == 1);
    CHECK(get_map().i_at(standing).size() == 5);
}

/// The caster of the same spell has one plank and one panel. The second group can only be the
/// panel, though more planks lie on the ground.
TEST_CASE("a spell does not count materials on the ground", "[magic][conservation]") {
    const auto cleanup = on_out_of_scope([] { clear_all_state(); });
    auto& you = reset();
    on_ground("test_plank", 5);
    you.i_add(item::spawn("test_plank"));
    you.i_add(item::spawn("test_panel"));
    you.invalidate_crafting_inventory();
    const auto cast = spell(spell_id("test_spell_with_materials"));
    CHECK(menus_before_taking([&] { cast.use_components(you); }) == 0);
    CHECK_FALSE(you.has_amount(itype_id("test_plank"), 1));
    CHECK_FALSE(you.has_amount(itype_id("test_panel"), 1));
    CHECK(get_map().i_at(standing).size() == 5);
}

/// Two tools are needed. The first can only be the welder, which then has too few charges left for
/// the second, so that must be the torch.
TEST_CASE("one tool does not pay twice with the same charges", "[crafting][conservation]") {
    const auto cleanup = on_out_of_scope([] { clear_all_state(); });
    auto& you = reset();
    const auto welder = itype_id("test_charged_welder");
    const auto torch = itype_id("test_charged_torch");
    you.i_add(item::spawn(welder, calendar::turn, 150));
    you.i_add(item::spawn(torch, calendar::turn, 150));
    you.invalidate_crafting_inventory();
    const auto needed = requirement_data({{{welder, 100}}, {{welder, 100}, {torch, 100}}}, {}, {});
    CHECK(menus_before_taking([&] { crafting::consume_requirements(you, needed); }) == 0);
    CHECK(you.charges_of(welder) == 50);
    CHECK(you.charges_of(torch) == 50);
}

/// Connecting two places without a grid costs twice the cable of one. With the cable of one, the
/// tool must refuse, take nothing and leave them apart.
TEST_CASE("a grid connection needs all of its cable", "[iuse][conservation]") {
    const auto cleanup = on_out_of_scope([] { clear_all_state(); });
    auto& you = reset();
    const auto& cost = requirement_id("add_grid_connection").obj();
    const auto& cable = cost.get_components().front().front();
    const auto& solder = cost.get_tools().front().at(1);
    you.i_add(item::spawn(cable.type, calendar::turn, cable.count));
    you.i_add(item::spawn(solder.type, calendar::turn, 2 * solder.count));
    auto& tool = you.i_add(item::spawn("test_grid_tool"));
    you.invalidate_crafting_inventory();
    const auto connections = [&] {
        return get_overmapbuffer(you.get_dimension())
            .electric_grid_connectivity_at(project_to<coords::omt>(you.abs_pos()));
    };
    REQUIRE(connections().empty());
    const auto before = things();
    const auto screen = screen_guard{};
    auto reads = 0;
    const auto message = capture_debugmsg_during([&] {
        open_stack([&] { you.invoke_item(&tool, "MODIFY_GRID_CONNECTIONS"); },
                   [&](const snapshot_t&, const screen_view&) -> input_event {
                       // The direction, a yes if it asks to go on, and what closes the refusal.
                       switch (reads++) {
                           case 0:
                               return run_action("CONFIRM");
                           case 1:
                               return input_event('Y', input_event_t::keyboard);
                           default:
                               return input_event(KEY_ESCAPE, input_event_t::keyboard);
                       }
                   });
    });
    CHECK(message.empty());
    CHECK(reads > 1);
    CHECK(connections().empty());
    CHECK(things() == before);
}

/// A Lua script takes a plank and then a plank or a panel. The player closes the menu for the
/// second one, so the script is told no, and the first plank must stay too.
TEST_CASE("a script takes nothing when the player cancels", "[lua][conservation]") {
    const auto cleanup = on_out_of_scope([] { clear_all_state(); });
    auto& you = reset();
    for (const auto* const id : {"test_plank", "test_plank", "test_panel"}) {
        you.i_add(item::spawn(id));
    }
    you.invalidate_crafting_inventory();
    const auto before = things();
    auto& lua = DynamicDataLoader::get_instance().lua->lua;
    const auto loaded = lua.safe_script(
        R"(return function( user )
            return user:consume_requirement( requirements.get( "test_spell_materials" ), {} )
        end)",
        sol::script_pass_on_error);
    REQUIRE(loaded.valid());
    const auto take = loaded.get<sol::protected_function>();
    auto accepted = true;
    const auto screen = screen_guard{};
    open_stack(
        [&] {
            const auto result = take(static_cast<Character*>(&you));
            REQUIRE(result.valid());
            accepted = result.get<bool>();
        },
        [&](const snapshot_t&, const screen_view&) -> input_event { return run_action("QUIT"); });
    CHECK_FALSE(accepted);
    CHECK(things() == before);
}

/// A finished liquid dish needs a container. Without one the multi cooker asks whether to go on,
/// and after a no the dish must stay in the cooker.
TEST_CASE("a multi cooker keeps a dish that has no container", "[iuse][conservation]") {
    const auto cleanup = on_out_of_scope([] { clear_all_state(); });
    auto& you = reset();
    auto& cooker = you.i_add(item::spawn("multi_cooker"));
    cooker.put_in(item::spawn("test_broth", calendar::turn, 1));
    cooker.set_var("RECIPE", "test_broth");
    REQUIRE(cooker.contents.front().made_of(LIQUID));
    const auto before = things();
    CHECK(menus_before_taking([&] { you.invoke_item(&cooker, "multicooker"); }) == 2);
    CHECK(things() == before);
}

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

namespace {

/// Runs `work` and then the map. Its questions get `keys`, or cancels from a client that is gone.
/// Returns the things in the save that the map makes; empty if a question stayed open.
auto saved_after(const std::function<auto()->void>& work, const std::optional<std::string>& keys)
    -> std::string {
    struct stuck {};
    auto saved = std::string{};
    auto parting = bn::mcp::parting_save{[&] { saved = things(); }};
    auto given = std::size_t{0};
    const auto screen = screen_guard{};
    const auto input = on_out_of_scope([] { game_client::memory::set_input_provider({}); });
    game_client::memory::set_input_provider([&](const int /*timeout*/) {
        if (engine_client::map_reads_input()) {
            parting.cancels_prompt();
        } else if (keys) {
            if (given == keys->size()) { throw stuck{}; }
            return input_event((*keys)[given++], input_event_t::keyboard);
        } else if (!parting.cancels_prompt()) {
            throw stuck{};
        }
        return input_event(KEY_ESCAPE, input_event_t::keyboard);
    });
    try {
        work();
        auto context = get_default_mode_input_context();
        context.handle_input(0);
    } catch (const stuck&) { return {}; }
    return saved;
}

constexpr auto escape = "\x1b";

} // namespace

/// Taking a plank asks where to pour the water of each carried bucket. This leaves the question in
/// each way and checks that the water is in its bucket or was poured, and that the game can be
/// saved. Before, the question came back after every cancel, with the buckets nowhere.
TEST_CASE("the water of a carried bucket is never lost", "[crafting][conservation]") {
    const auto cleanup = on_out_of_scope([] { clear_all_state(); });
    auto& you = reset();
    you.i_add(item::spawn("test_plank"));
    for (const auto _ : std::views::iota(0, 2)) {
        // Filled while carried: picking up a full bucket spills it.
        auto& bucket = you.i_add(item::spawn("test_bucket"), false);
        bucket.put_in(item::spawn("water_clean", calendar::turn, 4));
    }
    auto expected = item_conservation::amounts_around(standing);
    expected.erase("test_plank#0");
    REQUIRE(expected["water_clean#0"] == 8);

    auto keys = std::optional<std::string>{};
    SECTION("the client is gone") {}
    SECTION("cancel") { keys = escape; }
    SECTION("back out of the square to pour on") { keys = std::string{"g"} + escape; }
    SECTION("pour out one, then cancel") {
        keys = std::string{"g."} + escape;
        expected["water_clean#0"] -= 4;
    }
    SECTION("pour out both") {
        keys = "g.g.";
        expected.erase("water_clean#0");
    }
    const auto take_plank = [&] {
        const auto plank = std::vector{item_comp(itype_id("test_plank"), 1)};
        CHECK(you.consume_items(plank, 1).size() == 1);
    };
    CHECK(saved_after(take_plank, keys) == as_text(expected));
}

/// Stowing a full bucket asks the same. Whoever leaves the question keeps it in hand, full.
TEST_CASE("the water of a wielded bucket is never lost", "[conservation]") {
    const auto cleanup = on_out_of_scope([] { clear_all_state(); });
    auto& you = reset();
    auto bucket = item::spawn("test_bucket");
    bucket->put_in(item::spawn("water_clean", calendar::turn, 4));
    REQUIRE_FALSE(you.wield(std::move(bucket)));
    auto expected = item_conservation::amounts_around(standing);
    REQUIRE(expected["water_clean#0"] == 4);

    auto keys = std::optional<std::string>{};
    auto stowed = false;
    SECTION("the client is gone") {}
    SECTION("cancel") { keys = escape; }
    SECTION("pour it out") {
        keys = "g.";
        stowed = true;
        expected.erase("water_clean#0");
    }
    CHECK(saved_after([&] { CHECK(stow_weapon(you) == stowed); }, keys) == as_text(expected));
    CHECK(you.is_armed() != stowed);
}

/// Liquid that was just made is in no container, so its question comes back until it is poured. A
/// client that is gone cannot do that: all of it is put on the ground and the game can be saved.
TEST_CASE("new liquid stays on the ground when the client is gone", "[conservation]") {
    const auto cleanup = on_out_of_scope([] { clear_all_state(); });
    reset();
    auto square = standing;
    auto keys = std::optional<std::string>{};
    SECTION("the client is gone") {}
    SECTION("the client is gone, and the character swims") {
        get_map().ter_set(standing, ter_id("t_water_dp"));
        square = site;
        for (const auto& p : get_map().points_in_radius(standing, 1)) {
            if (p != square) { get_map().ter_set(p, ter_id("t_water_dp")); }
        }
    }
    SECTION("a client that is there is asked again") {
        keys = std::string{escape} + escape + "g.";
        // A save that it asks for cancels the question too, which does not mean that it is gone.
        auto asked = bn::mcp::parting_save{[] {}, false};
        CHECK(asked.cancels_prompt());
        CHECK_FALSE(game_client::client_gone());
    }
    // More questions than are cancelled before the game is given up.
    const auto times = keys ? 1 : 40;
    const auto make = [&] {
        for (const auto _ : std::views::iota(0, times)) {
            liquid_handler::handle_all_liquid(
                item::spawn("water_clean", calendar::turn, 160 / times), PICKUP_RANGE);
        }
    };
    CHECK_FALSE(saved_after(make, keys).empty());
    auto on_the_ground = 0;
    for (const auto* const it : get_map().i_at(square)) {
        if (it->typeId() == itype_id("water_clean")) { on_the_ground += it->charges; }
    }
    // Water that somebody pours is only a puddle.
    CHECK(on_the_ground == (keys ? 0 : 160));
}

/// The index of a vehicle part changes when an earlier part is removed, so the end of the work took
/// the part that had moved into the place of the chosen one. The work is on the second of three
/// frames here while another one goes: the first, or the chosen one itself.
TEST_CASE("vehicle work keeps to the part it began with", "[vehicle]") {
    const auto cleanup = on_out_of_scope([] { clear_all_state(); });
    auto& you = reset();
    auto& veh = start_frame_install(you);
    REQUIRE(veh.install_part(tripoint_mnt_veh(2, 0, 0), vpart_id("test_plank_frame"), true) == 2);
    get_map().add_vehicle_to_cache(&veh);
    you.i_add(item::spawn("test_panel"));
    you.invalidate_crafting_inventory();
    const auto* const third = &veh.part(2).get_base();
    const auto at = map_local_to_abs(get_map(), veh.bub_part_location(1));
    you.activity->index = 'o';
    you.activity->values = {at.x(), at.y(), at.z(), 1, 0, 0, 1};
    you.activity->targets.emplace_back();
    you.activity->targets.emplace_back(veh.part(1).get_base());
    for (const auto& point : veh.get_points(true)) { you.activity->coord_set.insert(point); }

    SECTION("an earlier part goes") {
        veh.remove_part(0);
        veh.part_removal_cleanup();
        REQUIRE(you.activity->id() == activity_id("ACT_VEHICLE"));
        veh_interact::complete_vehicle(you);
        REQUIRE(veh.part_count() == 1);
        CHECK(&veh.part(0).get_base() == third);
    }
    SECTION("the chosen part goes and ends the work") {
        veh.remove_part(1);
        CHECK_FALSE(you.activity);
    }
    SECTION("the chosen part went without ending the work, as for an NPC") {
        you.activity->moves_left = 0;
        veh.remove_part(1);
        veh.part_removal_cleanup();
        REQUIRE(you.activity->id() == activity_id("ACT_VEHICLE"));
        const auto before = things();
        const auto left = veh.part_count();
        veh_interact::complete_vehicle(you);
        CHECK(veh.part_count() == left);
        CHECK(things() == before);
    }
}
