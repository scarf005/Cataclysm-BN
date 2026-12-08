#include "../src/map/map.h"
#include "../src/overmap/overmap.h"
#include "../src/overmap/overmapbuffer.h"
#include "auto_note.h"
#include "avatar.h"
#include "calendar.h"
#include "catch/catch.hpp"
#include "coordinates.h"
#include "craft/recipe_dictionary.h"
#include "filesystem.h"
#include "fstream_utils.h"
#include "game.h"
#include "item.h"
#include "itype.h"
#include "iuse.h"
#include "json.h"
#include "map/mapbuffer_registry.h"
#include "map/utils/map_utils.h"
#include "map_helpers.h"
#include "mapgen/map_extras.h"
#include "mapgen/mapgen_constructor.h"
#include "options_helpers.h"
#include "overmap/overmap_ui.h"
#include "player_activity.h"
#include "player_helpers.h"
#include "recipe.h"
#include "sounds.h"
#include "state_helpers.h"
#include "text_snippets.h"
#include "type_id.h"
#include "units_angle.h"
#include "utils/path_info.h"
#include "vehicle/vehicle.h"

#include <algorithm>
#include <map>
#include <optional>
#include <ranges>
#include <set>
#include <string>
#include <vector>

namespace {

const auto itype_battery = itype_id("battery");
const auto itype_welder = itype_id("welder");

/// A broken Aftershock item and what its JSON says about it.
struct mod_item_entry {
    std::string description;
    std::string copy_from;
};

/// An Aftershock uncraft recipe: whether it lists parts itself, and the recipe it copies.
struct mod_uncraft_entry {
    bool has_parts = false;
    std::string copy_from;
};

auto string_or_empty(const JsonObject& jo, const std::string& name) -> std::string {
    return jo.has_string(name) ? jo.get_string(name) : std::string();
}

} // namespace

/// Checks #5736: map extra autonotes name a sprite, so the tiles overmap can draw a picture in
/// place of a letter. The issue lists dead scientists, drug deal, military corpses, derelict shed,
/// grove, portal, dead vegetation, roadworks, road block, wasp nest, clay deposit, shrubbery, lost
/// campers, road mayhem and the small crater. Each of these extras must define a looks_like id
/// that names a real item, terrain, furniture, monster or overmap terrain. Then the crater and
/// dead vegetation extras run through MapExtras::apply_function on a field, and the note it writes
/// must carry "SPRITE:<looks_like>" that get_note_sprite_id reads back.
TEST_CASE("issue_5736_map_extra_autonotes_name_a_sprite", "[verify_closable][issue_5736]") {
    clear_all_state();

    SECTION("every map extra named in the issue defines a valid looks_like id") {
        const auto listed = std::vector<std::string>{
            "mx_science",   "mx_drugdeal",     "mx_military",      "mx_fallen_shed",
            "mx_grove",     "mx_portal",       "mx_portal_in",     "mx_dead_vegetation",
            "mx_roadworks", "mx_roadblock",    "mx_bandits_block", "mx_house_wasp",
            "mx_nest_wasp", "mx_clay_deposit", "mx_shrubbery",     "mx_collegekids",
            "mx_mayhem",    "mx_crater"};
        for (const auto& id : listed) {
            CAPTURE(id);
            const auto mx = string_id<map_extra>(id);
            REQUIRE(mx.is_valid());
            const auto& looks_like = mx.obj().looks_like;
            REQUIRE(looks_like.has_value());
            const auto& sprite = *looks_like;
            CAPTURE(sprite);
            CHECK_FALSE(sprite.empty());
            CHECK((
                itype_id(sprite).is_valid() || ter_str_id(sprite).is_valid()
                || furn_str_id(sprite).is_valid() || mtype_id(sprite).is_valid()
                || oter_type_str_id(sprite).is_valid() || oter_str_id(sprite).is_valid()));
        }
    }

    SECTION("an applied map extra writes a note that names its sprite") {
        const auto auto_notes = override_option("AUTO_NOTES", "true");
        const auto mx_notes = override_option("AUTO_NOTES_MAP_EXTRAS", "true");
        auto& om = ACTIVE_OVERMAP_BUFFER.get(point_abs_om());
        const auto applied = std::vector<std::string>{"mx_crater", "mx_dead_vegetation"};
        auto y = 90;
        for (const auto& id : applied) {
            CAPTURE(id);
            const auto mx = string_id<map_extra>(id);
            auto& settings = get_auto_notes_settings();
            const auto was_enabled = settings.has_auto_note_enabled(mx);
            settings.set_auto_note_status(mx, true);

            const auto local = tripoint_om_omt(90, y++, 0);
            om.ter_set(local, oter_id("field"));
            auto tm = mapgen_constructor(
                MAPBUFFER_REGISTRY.get(mapbuffer_registry::primary_dimension_id()));
            tm.load(project_combine(om.pos(), local));
            const auto abs_omt = tm.get_abs_omt();
            auto& omap = get_overmapbuffer(tm.get_bound_dimension());
            if (omap.has_note(abs_omt)) { omap.delete_note(abs_omt); }

            MapExtras::apply_function(mx, tm, abs_omt);
            settings.set_auto_note_status(mx, was_enabled);

            REQUIRE(omap.has_note(abs_omt));
            const auto& note = omap.note(abs_omt);
            CAPTURE(note);
            CHECK(overmap_ui::get_note_sprite_id(note) == mx.obj().looks_like);
        }
    }
}

/// Checks #5918: Aftershock broken robots, such as the broken medical bot, can be disassembled.
/// Aftershock is not loaded in tests, so this reads the mod's JSON from the data dir. Every
/// GENERIC item whose id starts with "broken_" must have an "uncraft" recipe with that result, and
/// that recipe, or a recipe it copies from, must list "components" or "using" so disassembly
/// yields parts. Before PR #11103 broken_medibot and the other utility, skitter, military and
/// advanced robots had no uncraft recipe, so they did not show in the disassemble menu.
TEST_CASE("issue_5918_aftershock_broken_robots_have_disassembly", "[verify_closable][issue_5918]") {
    const auto mod_dir = PATH_INFO::moddir() + "Aftershock";
    const auto files = get_files_from_path(".json", mod_dir, true, true);
    REQUIRE_FALSE(files.empty());

    auto broken_items = std::map<std::string, mod_item_entry>{};
    auto uncrafts = std::map<std::string, mod_uncraft_entry>{};
    for (const auto& file : files) {
        CAPTURE(file);
        REQUIRE(read_from_file_json(file, [&](JsonIn& jsin) {
            if (!jsin.test_array()) {
                jsin.skip_value();
                return;
            }
            for (JsonObject jo : jsin.get_array()) {
                jo.allow_omitted_members();
                const auto type = string_or_empty(jo, "type");
                if (type == "uncraft" && jo.has_string("result")) {
                    const auto suffix = string_or_empty(jo, "id_suffix");
                    const auto id = jo.get_string("result") + (suffix.empty() ? "" : "_" + suffix);
                    uncrafts[id] = mod_uncraft_entry{
                        .has_parts = jo.has_member("components") || jo.has_member("using"),
                        .copy_from = string_or_empty(jo, "copy-from"),
                    };
                } else if (type == "GENERIC" && jo.has_string("id")
                           && jo.get_string("id").starts_with("broken_")) {
                    broken_items[jo.get_string("id")] = mod_item_entry{
                        .description = string_or_empty(jo, "description"),
                        .copy_from = string_or_empty(jo, "copy-from"),
                    };
                }
            }
        }));
    }

    // The robot the issue screenshot shows.
    REQUIRE(broken_items.contains("broken_medibot"));
    REQUIRE(broken_items.size() >= 26);

    const auto uncraft_has_parts = [&](const std::string& id) {
        auto current = std::optional<std::string>(id);
        for (auto depth = 0; current && depth < 8; depth++) {
            const auto found = uncrafts.find(*current);
            if (found == uncrafts.end()) { return false; }
            if (found->second.has_parts) { return true; }
            current =
                found->second.copy_from.empty()
                    ? std::nullopt
                    : std::optional<std::string>(found->second.copy_from);
        }
        return false;
    };
    for (const auto& [id, entry] : broken_items) {
        CAPTURE(id, entry.description);
        CHECK(uncrafts.contains(id));
        CHECK(uncraft_has_parts(id));
    }
}

/// Checks #6470: the mechanical winch of urban house 5 opens its garage door. The house walls are
/// t_adobe_brick_wall, and the gate used to accept only brick and concrete walls, so the winch
/// printed "Nothing happens.". This copies the garage of urban_5_house.json: the winch "&" has an
/// adobe wall north of it, and 8 locked metal doors "=" run west from that wall to another adobe
/// wall. The avatar uses the winch through game::toggle_gate and finishes the activity. All 8
/// doors must open to t_door_metal_locked_o, and a second use must close them again.
TEST_CASE("issue_6470_winch_opens_gate_in_adobe_wall", "[verify_closable][issue_6470]") {
    clear_all_state();
    build_test_map(ter_id("t_floor"));
    auto& here = get_map();
    const auto adobe = ter_id("t_adobe_brick_wall");
    const auto door_closed = ter_id("t_door_metal_locked");
    const auto door_open = ter_id("t_door_metal_locked_o");

    const auto winch = tripoint_bub_ms(50, 50, 0);
    here.ter_set(winch, ter_id("t_gates_mech_control"));
    here.ter_set(winch + tripoint(0, -1, 0), adobe);
    here.ter_set(winch + tripoint(1, 0, 0), adobe);
    here.ter_set(winch + tripoint(-9, -1, 0), adobe);
    auto doors = std::vector<tripoint_bub_ms>{};
    for (auto dx = -8; dx <= -1; dx++) {
        doors.push_back(winch + tripoint(dx, -1, 0));
        here.ter_set(doors.back(), door_closed);
    }

    auto& you = get_avatar();
    clear_avatar();
    you.setpos(winch + tripoint(-1, 0, 0));

    g->toggle_gate(winch);
    process_activity(you);
    for (const auto& door : doors) {
        CAPTURE(door);
        CHECK(here.ter(door) == door_open);
    }

    g->toggle_gate(winch);
    process_activity(you);
    for (const auto& door : doors) {
        CAPTURE(door);
        CHECK(here.ter(door) == door_closed);
    }
}

/// Checks #6513: drawing welder charges from a vehicle with an advanced butchering station does
/// not crash. The issue vehicle has the butchering station on the left tile and a battery and
/// welding rig on the right tile. map::use_charges called forgepart->vehicle().drain() on the
/// butchering station tile, and forgepart was empty there (SIGSEGV in vehicle::drain).
/// First, map::use_charges asks the butchering station tile alone for 10 welder charges: it must
/// return nothing and leave the battery alone. Then the avatar crafts a test recipe that needs 10
/// welder charges at the vehicle, like the issue steps. The craft must finish and draw the
/// battery down.
TEST_CASE(
    "issue_6513_vehicle_welder_charges_beside_butchering_station",
    "[verify_closable][issue_6513]") {
    clear_all_state();
    set_time(calendar::turn_zero + 12_hours);
    auto& here = get_map();
    auto& you = get_avatar();
    clear_avatar();

    const auto butcher_pos = tripoint_bub_ms(60, 60, 0);
    auto* veh = here.add_vehicle(vproto_id("none"), butcher_pos, 0_degrees, 0, 0);
    REQUIRE(veh != nullptr);
    const auto left = tripoint_mnt_veh::zero();
    const auto right = tripoint_mnt_veh(1, 0, 0);
    REQUIRE(veh->install_part(left, vpart_id("frame_vertical"), true) >= 0);
    REQUIRE(veh->install_part(right, vpart_id("frame_vertical"), true) >= 0);
    REQUIRE(veh->install_part(left, vpart_id("adv_butchery"), true) >= 0);
    REQUIRE(veh->install_part(right, vpart_id("storage_battery"), true) >= 0);
    REQUIRE(veh->install_part(right, vpart_id("welding_rig"), true) >= 0);
    veh->charge_battery(5000);
    here.add_vehicle_to_cache(veh);
    here.build_map_cache(butcher_pos.z(), true);
    REQUIRE(here.veh_at(butcher_pos).part_with_feature("BUTCHER_EQ", true).has_value());
    you.setpos(butcher_pos + tripoint(0, 1, 0));
    REQUIRE_FALSE(here.veh_at(you.bub_pos()));

    const auto battery_before = veh->fuel_left(itype_battery, true);
    REQUIRE(battery_before > 0);

    SECTION("use_charges on the butchering station tile") {
        auto quantity = 10;
        const auto drawn = here.use_charges(butcher_pos, 0, itype_welder, quantity);
        CHECK(drawn.empty());
        CHECK(quantity == 10);
        CHECK(veh->fuel_left(itype_battery, true) == battery_before);
    }

    SECTION("crafting with the vehicle welding rig") {
        const auto rid = recipe_id("test_soldering_iron_verify_closable_c_welder");
        you.learn_recipe(&rid.obj());
        you.invalidate_crafting_inventory();
        REQUIRE(you.crafting_inventory().has_charges(itype_welder, 10));

        you.make_craft(rid, 1, butcher_pos);
        REQUIRE(you.activity);
        auto guard = 0;
        while (you.activity && you.activity->id() == activity_id("ACT_CRAFT")) {
            you.moves = 100;
            you.activity->do_turn(you);
            guard += 1;
            REQUIRE(guard <= 100000);
        }

        const auto crafted = [&] {
            const auto is_result = [](const item& it) {
                return it.typeId() == itype_id("test_soldering_iron");
            };
            if (!you.items_with(is_result).empty()) { return true; }
            for (const auto& p : here.points_in_radius(you.bub_pos(), 1)) {
                for (const auto* it : here.i_at(p)) {
                    if (is_result(*it)) { return true; }
                }
            }
            return false;
        };
        CHECK(crafted());
        CHECK(veh->fuel_left(itype_battery, true) < battery_before);
    }
}

/// Checks #8127: a yule wreath is used up when it is deployed as a pine wreath. Deploying calls
/// deploy_furn_actor::use, which places f_winter_wreath and returns 1 charge used, and
/// Character::invoke_item passes that to consume_charges for a tool. The wreath has no ammo, so
/// only DESTROY_ON_DECHARGE removes it. deploy_furn_actor::use asks for a direction through
/// choose_adjacent, which a test cannot answer, so this calls consume_charges with that 1 charge
/// on a carried wreath. The wreath must be gone. Taking the pine wreath down must give one yule
/// wreath back, so the item is not lost.
TEST_CASE("issue_8127_deployed_yule_wreath_is_used_up", "[verify_closable][issue_8127]") {
    clear_all_state();
    auto& you = get_avatar();
    clear_avatar();
    const auto wreath = itype_id("decorative_wreath");
    const auto is_wreath = [&](const item& it) { return it.typeId() == wreath; };

    auto& held = you.i_add(item::spawn(wreath));
    REQUIRE(held.is_tool());
    REQUIRE(held.type->can_use("deploy_furn"));
    REQUIRE(you.has_enough_charges(held, false));
    REQUIRE(you.items_with(is_wreath).size() == 1);

    CHECK(you.consume_charges(held, 1));
    CHECK(you.items_with(is_wreath).empty());

    auto& here = get_map();
    const auto pos = you.bub_pos() + tripoint(1, 0, 0);
    here.ter_set(pos, ter_id("t_floor"));
    here.furn_set(pos, furn_id("f_winter_wreath"));
    here.i_clear(pos);
    map_funcs::take_down_deployed_furniture(pos, pos);
    CHECK(here.furn(pos) == f_null);
    auto dropped = here.i_at(pos);
    REQUIRE(dropped.size() == 1);
    CHECK(dropped.only_item().typeId() == wreath);
}

/// Checks #8153: mp3 player music descriptions come from JSON snippets with many genres. The mp3
/// player calls iuse::play_music at volume 40, which once an hour picks a description from the
/// "<music_description>" snippet category and sends it as the music sound. Before PR #10804, 5
/// hard-coded lines and a rare polka line took most picks. This calls play_music on 200 hour
/// marks and reads the description of each sound from the map sound cache. Expect more than 50
/// different descriptions. The genre snippets must include jazz, country, blues, hip-hop and
/// metal, which the issue names.
TEST_CASE("issue_8153_music_descriptions_come_from_json", "[verify_closable][issue_8153]") {
    clear_all_state();
    auto& you = get_avatar();
    clear_avatar();
    auto& here = get_map();

    auto descriptions = std::set<std::string>{};
    for (auto hour = 1; hour <= 200; hour++) {
        calendar::turn = calendar::turn_zero + time_duration::from_hours(hour);
        sounds::reset_sounds();
        iuse::play_music(you, you.bub_pos(), 40, 20);
        const auto& instances = here.m_sound_cache.sound_instances;
        REQUIRE_FALSE(instances.empty());
        const auto& description = instances.back().sound.description;
        CAPTURE(description);
        REQUIRE(description != "music");
        descriptions.insert(description);
    }
    CHECK(descriptions.size() > 50);

    auto genres = std::set<std::string>{};
    for (auto seed = 0; seed < 4000; seed++) {
        const auto genre = SNIPPET.random_from_category("<musicgenre_noun>", seed);
        REQUIRE(genre.has_value());
        genres.insert(genre->translated());
    }
    for (const auto* wanted : {"jazz", "country", "blues", "hip-hop", "metal"}) {
        CAPTURE(wanted);
        CHECK(genres.contains(wanted));
    }
}
