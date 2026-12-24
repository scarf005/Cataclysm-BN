#include "avatar.h"
#include "calendar.h"
#include "catch/catch.hpp"
#include "cursesdef.h"
#include "cursesport.h"
#include "effect.h"
#include "game.h"
#include "item.h"
#include "map/lightmap.h"
#include "map/map.h"
#include "map_helpers.h"
#include "monster.h"
#include "npc.h"
#include "output.h"
#include "player_helpers.h"
#include "state_helpers.h"
#include "timed_event.h"

#include <algorithm>
#include <cstdlib>
#include <format>
#include <ranges>
#include <string>
#include <vector>

/// Pins what the native look/target info panels print, so that sharing their fact gathering with
/// the engine client keeps the player's panels byte-equal: every line with its text and colour
/// runs.
namespace {

struct panel {
    catacurses::window window = catacurses::newwin(50, 70, point_zero);
};

auto trimmed(std::string text) -> std::string {
    while (!text.empty() && text.back() == ' ') { text.pop_back(); }
    return text;
}

/// Each non-blank row as `<fg>text` runs, split where the foreground colour changes.
auto rendered(const catacurses::window& window) -> std::vector<std::string> {
    const auto* const native = window.get<cata_cursesport::WINDOW>();
    auto rows = std::vector<std::string>{};
    for (const auto& row : native->line) {
        auto line = std::string{};
        auto fg = -1;
        for (const auto& cell : row.chars) {
            if (cell.ch == " ") {
                line += ' ';
                continue;
            }
            if (static_cast<int>(cell.FG) != fg) {
                fg = static_cast<int>(cell.FG);
                line += std::format("<{}>", fg);
            }
            line += cell.ch;
        }
        if (!trimmed(line).empty()) { rows.push_back(trimmed(line)); }
    }
    return rows;
}

struct fixed_square {
    tripoint_bub_ms at = {60, 60, 0};
    explicit fixed_square() {
        clear_all_state();
        build_test_map(ter_id("t_floor"));
        g->place_player(at);
        // The light word is part of what the panels print. An earlier case can have left an
        // artifact's light in the event queue, and `build_test_map` does not build the lightmap.
        g->timed_events = timed_event_manager{};
        set_time(calendar::turn_zero);
        const auto light = get_map().ambient_light_at(at + tripoint_east);
        REQUIRE(
            get_light_level(std::max(1.0f, LIGHT_AMBIENT_LIT - light + 1.0f)).first == "very dark");
    }
};

auto print_tile(const tripoint_bub_ms& at, int last_line) -> std::vector<std::string> {
    const auto surface = panel{};
    auto line = 1;
    g->print_all_tile_info(
        at, surface.window, "", 1, line, last_line, get_map().get_visibility_variables_cache());
    return rendered(surface.window);
}

} // namespace

TEST_CASE("the native look panel prints a monster as it always did", "[native_info]") {
    const auto square = fixed_square{};
    auto& zombie = spawn_test_monster("mon_zombie", square.at + tripoint_east);
    zombie.add_effect(efftype_id("poison"), 10_turns);
    get_map().update_visibility_cache(0);
    const auto surface = panel{};
    const auto end = zombie.print_info(surface.window, 1, 20, 1);
    CHECK(end > 1);
    const auto expected = std::vector<std::string>{
        " <2>█████ <10>zombie <15>Poisoned                                       <1>Hostile!",
        " <1>Can see to your current location",
        " <6>It looks slower than you.",
        " <1>It can act right now.",
        " <6>Origin: 'Bright Nights'",
        " <7>A human body, swaying as it moves, an unstoppable rage visible in",
        " <7>its oily black eyes.",
    };
    CHECK(rendered(surface.window) == expected);
}

TEST_CASE("the native look panel prints an npc as it always did", "[native_info]") {
    const auto square = fixed_square{};
    auto& talker = spawn_npc(square.at + tripoint_east, "test_talker");
    talker.name = "Test Npc";
    // The npc class rolls its traits at random; a visible one would add a line.
    talker.clear_mutations();
    talker.remove_worn_items_with([](auto&&) { return detached_ptr<item>(); });
    talker.wield(item::spawn("test_normal_sword"));
    talker.wear_item(item::spawn("test_pants_fur"), false);
    talker.wear_item(item::spawn("test_longshirt"), false);
    talker.add_effect(efftype_id("poison"), 10_turns);
    get_map().update_visibility_cache(0);
    const auto surface = panel{};
    const auto end = talker.print_info(surface.window, 1, 30, 1);
    CHECK(end > 1);
    const auto expected = std::vector<std::string>{
        " <2>█████ <13>Test Npc                                         Wants to talk",
        " <11>Aware of your presence                                       <15>Neutral",
        " <7>Wielding: <1>TEST normal sword",
        " <7>Wearing: <10>|| <7>fur pants (poor fit) and <10>|| <7>TEST long-sleeved shirt",
        " <7>(poor fit)",
    };
    CHECK(rendered(surface.window) == expected);
}

TEST_CASE("the native look panel prints a crowded tile as it always did", "[native_info]") {
    const auto square = fixed_square{};
    const auto at = square.at + tripoint_east;
    auto& here = get_map();
    here.furn_set(at, furn_id("f_table"));
    here.add_field(at, field_type_id("fd_blood"), 1);
    for (const auto* type :
         {"test_1kg_cube", "stick", "2x4", "test_rock", "rag", "nail", "hammer", "lighter",
          "bottle_plastic", "test_rag", "test_normal_sword", "test_socks", "test_pants_fur",
          "test_longshirt"}) {
        REQUIRE(itype_id(type).is_valid());
        here.add_item_or_charges(at, item::spawn(type));
    }
    here.update_visibility_cache(0);
    const auto tall = std::vector<std::string>{
        "                                                      <7>Move cost: 200",
        " <6>wooden floor                                              <0>very dark",
        " <7>Interlocking wooden tiles that are more than likely treated against",
        " <7>fire, with wooden posts and beams supporting a roof.",
        " <1>table",
        " <7>Sit down when you eat!  Examine to flip it on its side if you're",
        " <7>feeling angry, or want a barricade in a hurry.",
        " <8>Concealment: 40%",
        " <8>Cover: 25%",
        " <8>Smashable. Flat. Mountable. Supports a roof. Prone to collapse.",
        " <8>Short.",
        " <1>blood splatter",
        " <10>|| <7>TEST long-sleeved shirt (poor fit)",
        " <10>|| <7>TEST pair of socks (poor fit)",
        " <10>|| <7>fur pants (poor fit)",
        " <7>TEST 1kg cube",
        " <7>TEST normal sword",
        " <7>TEST rag",
        " <7>TEST rock",
        " <7>hammer",
        " <7>heavy stick",
        " <7>lighter",
        " <7>nail",
        " <7>plank",
        " <7>plastic bottle",
        " <7>rag",
    };
    CHECK(print_tile(at, 48) == tall);
    const auto short_window = std::vector<std::string>{
        "                                                      <7>Move cost: 200",
        " <6>wooden floor                                              <0>very dark",
        " <7>Interlocking wooden tiles that are more than likely treated against",
        " <7>fire, with wooden posts and beams supporting a roof.",
        " <1>table",
        " <7>Sit down when you eat!  Examine to flip it on its side if you're",
        " <7>feeling angry, or want a barricade in a hurry.",
        " <8>Concealment: 40%",
        " <8>Cover: 25%",
        " <8>Smashable. Flat. Mountable. Supports a roof. Prone to collapse.",
        " <8>Short.",
        " <1>blood splatter",
        " <11>More items here…",
    };
    CHECK(print_tile(at, 14) == short_window);
}

/// Open air tells what lies below only when the avatar sees or remembers it. The avatar stands on a
/// platform whose edge hides the ground beside it.
TEST_CASE("the native look panel does not tell of ground out of sight below", "[native_info]") {
    const auto square = fixed_square{};
    auto& here = get_map();
    auto& you = get_avatar();
    const auto platform = square.at + tripoint_above;
    const auto air = platform + tripoint(3, 0, 0);
    for (const auto x : std::views::iota(-6, 7)) {
        for (const auto y : std::views::iota(-6, 7)) {
            const auto solid = std::abs(x) <= 1 && std::abs(y) <= 1;
            here.ter_set(platform + tripoint(x, y, 0), ter_id(solid ? "t_floor" : "t_open_air"));
        }
    }
    here.ter_set(square.at + tripoint(2, 0, 0), ter_id("t_wall"));
    calendar::turn = calendar::turn_zero + 12_hours;
    g->reset_light_level();
    you.setpos(platform);
    you.clear_map_memory();
    const auto tells = [&](const tripoint_bub_ms& at) {
        here.invalidate_map_cache(0);
        here.build_map_cache(at.z());
        here.update_visibility_cache(at.z());
        return std::ranges::any_of(print_tile(at, 48), [](const auto& line) {
            return line.contains("Below:");
        });
    };
    CHECK_FALSE(tells(air));
    here.ter_set(square.at + tripoint(2, 0, 0), ter_id("t_floor"));
    CHECK(tells(air));
}
