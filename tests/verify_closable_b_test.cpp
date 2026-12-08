#include "../src/map/map.h"
#include "../src/vehicle/vehicle_part.h"
#include "../src/vehicle/vpart_position.h"
#include "action.h"
#include "avatar.h"
#include "catch/catch.hpp"
#include "character_display.h"
#include "cursesdef.h"
#include "cursesport.h"
#include "debug.h"
#include "game.h"
#include "game/damage.h"
#include "input.h"
#include "item.h"
#include "json.h"
#include "map/field_type.h"
#include "map_helpers.h"
#include "math/shape.h"
#include "melee.h"
#include "monster.h"
#include "morale_types.h"
#include "options_helpers.h"
#include "panels.h"
#include "player_helpers.h"
#include "ranged.h"
#include "rng.h"
#include "skill.h"
#include "sounds.h"
#include "state_helpers.h"
#include "type_id.h"
#include "vehicle/vehicle.h"
#include "vehicle/vpart_range.h"

#include <algorithm>
#include <cctype>
#include <optional>
#include <ranges>
#include <sstream>
#include <string>
#include <vector>

namespace {

/// A ramp between an upper level at z=1 and a lower level at z=0. `along` runs from the upper
/// side to the lower side. The ramp is laid out like in the game: at `along` 60 the upper tile
/// is the ramp-down high end and the lower tile the ramp-up high end (RAMP_UP); at 61 the upper
/// tile is the ramp-down low end (RAMP_DOWN) and the lower tile the ramp-up low end.
struct ramp_layout {
    bool north_south = false;

    auto at(const int along, const int across, const int z) const -> tripoint_bub_ms {
        return north_south ? tripoint_bub_ms(across, along, z) : tripoint_bub_ms(along, across, z);
    }

    auto build() const -> void {
        auto& here = get_map();
        const auto size = SEEX * MAPSIZE;
        for (auto across = 0; across < size; across++) {
            for (auto along = 0; along < size; along++) {
                auto upper = ter_id("t_pavement");
                auto lower = ter_id("t_rock");
                if (along == 60) {
                    upper = ter_id("t_ramp_down_high");
                    lower = ter_id("t_ramp_up_high");
                } else if (along == 61) {
                    upper = ter_id("t_ramp_down_low");
                    lower = ter_id("t_ramp_up_low");
                } else if (along > 61) {
                    upper = ter_id("t_open_air");
                    lower = ter_id("t_pavement");
                }
                here.ter_set(at(along, across, 1), upper);
                here.ter_set(at(along, across, 0), lower);
            }
        }
        for (const auto z : {-1, 0, 1}) {
            here.invalidate_map_cache(z);
            here.build_map_cache(z, true);
        }
    }
};

struct chase_result {
    bool reached_player_level = false;
    bool reached_player = false;
};

/// Runs monster::move() turns with the player as the destination, like the chase in
/// tests/monster_test.cpp. Stops once the monster is next to the player.
auto chase_player(monster& zombie, const avatar& you) -> chase_result {
    auto result = chase_result{};
    zombie.set_moves(0);
    for (auto turn = 0; turn < 200; turn++) {
        zombie.mod_moves(zombie.get_speed());
        while (zombie.moves >= 0) {
            zombie.anger = 100;
            zombie.set_dest(you.bub_pos());
            const auto moves_before = zombie.moves;
            zombie.move();
            if (zombie.bub_pos().z() == you.bub_pos().z()) { result.reached_player_level = true; }
            if (rl_dist(zombie.bub_pos(), you.bub_pos()) <= 1) {
                result.reached_player = true;
                return result;
            }
            if (zombie.moves == moves_before) { break; }
        }
    }
    return result;
}

} // namespace

/// Issue #2023: zombies walked up ramps but did not follow the player down a ramp.
/// Builds a ramp from z=1 down to z=0, along the x axis and along the y axis (the issue used a
/// north/south ramp). The player stands on the lower level 5 tiles past the ramp and a zombie
/// starts on the upper level 6 tiles before it. The zombie runs monster::move() turns and must
/// reach z=0 and then the player. The reverse direction (zombie below, player above) is checked
/// too, because the fix rewrote both the up and the down branch of monster::can_reach_to().
TEST_CASE("issue_2023_zombie_follows_player_down_and_up_a_ramp", "[verify_closable][issue_2023]") {
    const auto north_south = GENERATE(false, true);
    CAPTURE(north_south);
    clear_all_state();
    rng_set_engine_seed(2023);
    const auto layout = ramp_layout{.north_south = north_south};
    layout.build();
    auto& you = get_avatar();

    SECTION("zombie above follows the player down the ramp") {
        you.setpos(layout.at(66, 60, 0));
        auto& zombie = spawn_test_monster("mon_zombie", layout.at(54, 60, 1));
        REQUIRE(zombie.bub_pos().z() == 1);
        const auto result = chase_player(zombie, you);
        CHECK(result.reached_player_level);
        CHECK(result.reached_player);
    }

    SECTION("zombie below follows the player up the ramp") {
        you.setpos(layout.at(54, 60, 1));
        auto& zombie = spawn_test_monster("mon_zombie", layout.at(66, 60, 0));
        REQUIRE(zombie.bub_pos().z() == 0);
        const auto result = chase_player(zombie, you);
        CHECK(result.reached_player_level);
        CHECK(result.reached_player);
    }
}

namespace {

struct heard_sound {
    int volume = 0;
    std::optional<std::string> panel_text;
};

/// Draws the "Sound" panel of the default "labels" sidebar layout and reads the text printed
/// after "Sound:" (column 8). Returns nothing in builds without the curses emulation.
auto sound_panel_text(avatar& you) -> std::optional<std::string> {
#if defined(TILES) || defined(_WIN32)
    auto manager = panel_manager();
    auto& layout = manager.get_current_layout();
    const auto panel = std::ranges::find_if(layout, [](const window_panel& p) {
        return p.get_name() == "Sound";
    });
    REQUIRE(panel != layout.end());
    const auto w = catacurses::newwin(1, panel->get_width(), point_zero);
    panel->draw(you, w);
    const auto& cells = w.get<cata_cursesport::WINDOW>()->line[0].chars;
    auto text = std::string{};
    for (auto x = 8; x < static_cast<int>(cells.size()) && cells[x].ch != " "; x++) {
        text += cells[x].ch;
    }
    return text;
#else
    (void)you;
    return std::nullopt;
#endif
}

/// Makes a sound on the player's own tile, as walking does, and runs the player's hearing pass.
/// Returns the volume the sidebar reads and the sidebar text.
auto hear_own_sound(avatar& you, const short volume) -> heard_sound {
    auto& here = get_map();
    sounds::reset_sounds();
    sounds::clear_floodfill_que(true);
    you.volume = 0;
    sounds::sound(
        {.volume = volume,
         .origin = you.bub_pos(),
         .category = sounds::sound_t::movement,
         .description = "footsteps"});
    here.batch_flood_fill_sounds();
    sounds::process_sound_markers(&you);
    const auto result = heard_sound{.volume = you.volume, .panel_text = sound_panel_text(you)};
    sounds::reset_sounds();
    sounds::clear_floodfill_que(true);
    return result;
}

enum class hearing_setup { normal, good_hearing, bad_hearing, ear_plugs };

auto hear_with(const hearing_setup setup, const short volume) -> heard_sound {
    clear_all_state();
    auto& you = get_avatar();
    you.setpos(tripoint_bub_ms(60, 60, 0));
    get_map().build_map_cache(0);
    switch (setup) {
        case hearing_setup::normal:
            break;
        case hearing_setup::good_hearing:
            you.set_mutation(trait_id("GOODHEARING"));
            break;
        case hearing_setup::bad_hearing:
            you.set_mutation(trait_id("BADHEARING"));
            break;
        case hearing_setup::ear_plugs:
            you.wear_item(item::spawn("ear_plugs"), false);
            break;
    }
    REQUIRE_FALSE(you.is_deaf());
    return hear_own_sound(you, volume);
}

const auto hearing_setups = std::array{
    hearing_setup::normal, hearing_setup::good_hearing, hearing_setup::bad_hearing,
    hearing_setup::ear_plugs};

} // namespace

/// Issue #2217: the sidebar sound value changed with the player's hearing (headphones, good or
/// bad hearing), so it did not show the sound that monsters hear. It should show the real sound
/// and how far it carries in tiles. A 70 dB sound is made on the player's tile with normal
/// hearing, the GOODHEARING and BADHEARING traits, and worn ear plugs. The value the sidebar
/// reads (Character::volume after sounds::process_sound_markers) must be the same in all four
/// cases. With TILES, the "Sound" panel is drawn: in "decibels" mode it prints that value, and in
/// "tiles" mode it prints a distance that is the same for every hearing setup and larger for a
/// 90 dB sound than for a 70 dB sound.
TEST_CASE("issue_2217_sidebar_sound_ignores_player_hearing", "[verify_closable][issue_2217]") {
    SECTION("decibels") {
        auto option = override_option("SOUND_DISPLAY_TYPE", "decibels");
        const auto normal = hear_with(hearing_setup::normal, 70);
        CHECK(normal.volume > AMBIENT_VOLUME_ABOVEGROUND / 100);
        for (const auto setup : hearing_setups) {
            CAPTURE(static_cast<int>(setup));
            const auto heard = hear_with(setup, 70);
            CHECK(heard.volume == normal.volume);
            if (heard.panel_text) { CHECK(*heard.panel_text == std::to_string(heard.volume)); }
        }
    }

    SECTION("tiles") {
        auto option = override_option("SOUND_DISPLAY_TYPE", "tiles");
        const auto normal = hear_with(hearing_setup::normal, 70);
        const auto loud = hear_with(hearing_setup::normal, 90);
        if (normal.panel_text && loud.panel_text) {
            CAPTURE(*normal.panel_text, *loud.panel_text);
            const auto is_number = [](const std::string& s) {
                return !s.empty() && std::ranges::all_of(s, [](const char c) {
                    return std::isdigit(c) != 0;
                });
            };
            REQUIRE(is_number(*normal.panel_text));
            REQUIRE(is_number(*loud.panel_text));
            CHECK(std::stoi(*normal.panel_text) > 0);
            CHECK(std::stoi(*loud.panel_text) > std::stoi(*normal.panel_text));
        }
        for (const auto setup : hearing_setups) {
            CAPTURE(static_cast<int>(setup));
            const auto heard = hear_with(setup, 70);
            CHECK(heard.volume == normal.volume);
            CHECK(heard.panel_text == normal.panel_text);
        }
    }
}

/// Issue #2756: dragon's breath shells (cone-shaped AoE ammo with the STREAM effect) left no fire
/// on the ground. The player wields an M1014 loaded with shot_dragon and fires it 3 times with
/// ranged::fire_gun at a debug monster 4 tiles east. Before firing no tile has fire; afterwards
/// at least one tile other than the player's has an fd_fire field. STREAM leaves fire on a
/// covered tile with a 66% chance, so 3 cones without fire mean the trail is not applied.
TEST_CASE("issue_2756_dragons_breath_cone_leaves_fire", "[verify_closable][issue_2756]") {
    clear_all_state();
    rng_set_engine_seed(2756);
    auto& here = get_map();
    auto& you = get_avatar();
    const auto origin = tripoint_bub_ms(60, 60, 0);
    const auto target = origin + tripoint_rel_ms(4, 0, 0);
    you.setpos(origin);
    spawn_test_monster("debug_mon", target);

    auto gun = item::spawn(itype_id("m1014"));
    gun->ammo_set(itype_id("shot_dragon"));
    you.wield(std::move(gun));
    REQUIRE(you.primary_weapon().ammo_current() == itype_id("shot_dragon"));
    REQUIRE(ranged::get_shape_factory(you.primary_weapon()).has_value());

    const auto area = here.points_in_radius(origin, 8);
    const auto fire_tiles = [&]() {
        return std::ranges::count_if(area, [&](const tripoint_bub_ms& p) {
            return p != origin && here.get_field(p, fd_fire) != nullptr;
        });
    };
    REQUIRE(fire_tiles() == 0);

    auto shots_fired = 0;
    for (auto i = 0; i < 3; i++) {
        you.set_moves(1000);
        shots_fired += ranged::fire_gun(you, target, 1);
    }
    REQUIRE(shots_fired == 3);
    CHECK(fire_tiles() > 0);
}

/// Issue #3529: armor that copies another armor and changes its encumbrance (relative,
/// proportional, or a plain value) kept the parent's encumbrance. Checks the encumbrance an item
/// reports for the avatar (item::get_avg_encumber) for the item pairs named in the issue and for
/// the core items that use "relative" and "proportional" encumbrance:
/// - fingerless light/fur/wool gloves set 0/20/7 against 2/30/15 of the full gloves;
/// - plated leather gauntlets use proportional 1.25 on leather armor gauntlets (4 -> 5);
/// - the large ballistic shield adds relative 10, the welded composite shield relative 5;
/// - the TEST_DATA armor with proportional 0.5 halves its parent's 10.
TEST_CASE("issue_3529_copied_armor_applies_encumbrance_changes", "[verify_closable][issue_3529]") {
    clear_all_state();
    const auto& you = get_avatar();
    const auto enc = [&](const char* id) {
        return item::spawn_temporary(itype_id(id))->get_avg_encumber(you);
    };

    CHECK(enc("gloves_light") == 2);
    CHECK(enc("gloves_light_fingerless") == 0);
    CHECK(enc("gloves_fur") == 30);
    CHECK(enc("gloves_fur_fingerless") == 20);
    CHECK(enc("gloves_wool") == 15);
    CHECK(enc("gloves_wool_fingerless") == 7);

    CHECK(enc("gauntlets_larmor") == 4);
    CHECK(enc("gauntlets_plarmor") == 5);

    CHECK(enc("shield_ballistic_large") == enc("shield_ballistic") + 10);
    CHECK(enc("shield_welded_composite") == enc("shield_welded_hard") + 5);

    CHECK(enc("test_override_armor_copyfrom_encumbrance") == 10);
    CHECK(enc("test_override_armor_copyfrom_proportional_encumbrance") == 5);
}

namespace {

/// Average bash damage of the wielded weapon (or empty hands) before damage multipliers.
auto bash_at_unarmed_level(avatar& you, const int level) -> float {
    you.set_skill_level(skill_id("unarmed"), level);
    auto di = damage_instance{};
    const auto& weapon = you.primary_weapon();
    melee::roll_bash_damage(you, false, di, true, weapon, melee::default_attack(weapon));
    auto total = 0.0f;
    for (const auto& du : di.damage_units) {
        if (du.type == DT_BASH) { total += du.amount; }
    }
    return total;
}

} // namespace

/// Issue #4582: unarmed skill added 2 bash damage per level to empty hands only, so a fist weapon
/// with less than about 20 damage lowered damage at high skill. The request is 1 or 1.5 per level
/// that also applies to fist weapons. Strength is 20 so the average roll keeps the full weapon
/// damage. With empty hands and with brass knuckles (UNARMED_WEAPON), going from unarmed 0 to 10
/// must add exactly 10 bash damage before multipliers (melee::roll_bash_damage), brass knuckles
/// must beat empty hands at level 10, and the skill screen's empty-hand number
/// (character_display::display_empty_handed_base_damage) must show 10.
TEST_CASE(
    "issue_4582_unarmed_skill_bonus_is_one_per_level_and_stacks_with_fist_weapons",
    "[verify_closable][issue_4582]") {
    clear_all_state();
    auto& you = get_avatar();
    clear_character(you);
    you.str_max = 20;
    you.str_cur = 20;
    REQUIRE(you.get_str() == 20);

    REQUIRE(you.primary_weapon().is_null());
    const auto empty_0 = bash_at_unarmed_level(you, 0);
    const auto empty_10 = bash_at_unarmed_level(you, 10);
    CHECK(empty_10 - empty_0 == Approx(10.0f));
    CHECK(character_display::display_empty_handed_base_damage(you) == 10);

    you.wield(item::spawn(itype_id("knuckle_brass")));
    REQUIRE(you.primary_weapon().typeId() == itype_id("knuckle_brass"));
    REQUIRE(you.primary_weapon().is_unarmed_weapon());
    const auto knuckles_0 = bash_at_unarmed_level(you, 0);
    const auto knuckles_10 = bash_at_unarmed_level(you, 10);
    CHECK(knuckles_10 - knuckles_0 == Approx(10.0f));
    CHECK(knuckles_10 > empty_10);
}

namespace {

/// Reads the morale points from the avatar save data, since player_morale keeps them private.
/// Returns the morale type of every point that has no item or effect subtype.
auto morale_types_without_subtype(const avatar& you) -> std::vector<std::string> {
    auto os = std::ostringstream{};
    auto jsout = JsonOut(os);
    you.serialize(jsout);
    auto is = std::istringstream(os.str());
    auto jsin = JsonIn(is);
    auto jo = jsin.get_object();
    jo.allow_omitted_members();
    auto result = std::vector<std::string>{};
    for (JsonObject point : jo.get_array("morale")) {
        point.allow_omitted_members();
        auto subtype = point.get_object("subtype");
        subtype.allow_omitted_members();
        if (!subtype.has_member("item_type") && !subtype.has_member("eff_type")) {
            result.push_back(point.get_string("type"));
        }
    }
    return result;
}

} // namespace

/// Issue #4671: eating a hallucinogenic mushroom added a "food good" morale without the food
/// name, so the morale screen showed a format error ("Requested argument 1 but input has only
/// 0 ..."). The issue reports it for raw and cooked hallucinogenic mushrooms. The avatar eats a
/// mushroom, cooked mushrooms, or dried mushrooms (the stash item spawned with HIDDEN_HALLU)
/// through Character::eat. Every morale point without an item subtype must describe itself
/// without a format error, and the hallucinogen morale must be present as "Good feeling".
TEST_CASE(
    "issue_4671_hallucinogenic_food_morale_text_is_well_formed", "[verify_closable][issue_4671]") {
    const auto food_id = GENERATE(as<std::string>{}, "mushroom", "mushroom_cooked", "dry_mushroom");
    CAPTURE(food_id);
    clear_all_state();
    auto& you = get_avatar();
    clear_character(you);

    auto& food = *item::spawn_temporary(itype_id(food_id));
    food.set_flag(flag_id("HIDDEN_HALLU"));
    REQUIRE(food.has_flag(flag_id("HIDDEN_HALLU")));
    REQUIRE(you.eat(food, true));

    CHECK(you.has_morale(MORALE_FEELING_GOOD));
    CHECK(MORALE_FEELING_GOOD.obj().describe() == "Good feeling");
    const auto types = morale_types_without_subtype(you);
    CHECK_FALSE(types.empty());
    for (const auto& type : types) {
        const auto text = morale_type(type).obj().describe();
        CAPTURE(type, text);
        CHECK(text.find("Requested argument") == std::string::npos);
        CHECK(text.find('%') == std::string::npos);
    }
}

/// Issue #5413: pressing '^' while remote controlling a vehicle crashed, whether or not the
/// player stood in the vehicle or on its controls. Standing away from the vehicle is covered by
/// tests/vehicle_test.cpp "control_vehicle_while_remote_controlling_opens_vehicle_controls". This
/// test stands on the controls tile of the remote-controlled Bubble Car (it has drive-by-wire
/// controls, which the issue comments name). game::control_vehicle() must open the vehicle
/// controls menu (a "Tried to open UI in test mode" debug message in tests) and keep the remote
/// link.
TEST_CASE(
    "issue_5413_control_vehicle_while_remote_controlling_from_its_controls_tile",
    "[verify_closable][issue_5413]") {
    clear_all_state();
    auto& here = get_map();
    auto& you = get_avatar();
    auto* veh =
        here.add_vehicle(vproto_id("bubble_car"), tripoint_bub_ms(60, 60, 0), 0_degrees, 0, 0);
    REQUIRE(veh != nullptr);
    // Spawned vehicles can be locked; a locked vehicle never shows the controls menu.
    veh->is_locked = false;

    const auto controls = veh->get_avail_parts("CONTROLS");
    REQUIRE(controls.begin() != controls.end());
    you.setpos((*controls.begin()).pos());
    REQUIRE(here.veh_at(you.bub_pos()));

    auto remote = item::spawn(itype_id("remotevehcontrol"));
    remote->activate();
    you.i_add(std::move(remote));
    g->setremoteveh(veh);
    REQUIRE(veh->player_in_control(you));

    const auto debug_msg = capture_debugmsg_during([&]() { g->control_vehicle(); });
    CHECK_THAT(debug_msg, Catch::Contains("Tried to open UI in test mode"));
    CHECK(g->remoteveh() == veh);

    g->setremoteveh(nullptr);
    here.destroy_vehicle(veh);
}

/// Issue #5438: port DDA's "pick up from all squares" keybinding. The item gathering for the
/// action (pickup::nearby_items_for_pickup over the player tile and the 8 adjacent tiles, ground
/// and vehicle cargo) is covered by tests/pickup_test.cpp. This test checks the action the
/// player presses: "pickup_all" is a game action (ACTION_PICKUP_ALL) and the default keybindings
/// bind it to ',' in DEFAULTMODE.
TEST_CASE("issue_5438_pickup_all_action_is_bound", "[verify_closable][issue_5438]") {
    CHECK(look_up_action("pickup_all") == ACTION_PICKUP_ALL);
    CHECK(action_ident(ACTION_PICKUP_ALL) == "pickup_all");
    CHECK(inp_mngr.get_first_char_for_action("pickup_all", "DEFAULTMODE") == ',');
}
