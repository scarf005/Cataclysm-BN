#include "../src/map/map.h"
#include "../src/overmap/overmap.h"
#include "../src/overmap/overmapbuffer.h"
#include "avatar.h"
#include "avatar_action.h"
#include "calendar.h"
#include "cata_utility.h"
#include "catch/catch.hpp"
#include "character.h"
#include "coordinates.h"
#include "craft_command.h"
#include "debug.h"
#include "game.h"
#include "game/mission.h"
#include "item.h"
#include "json.h"
#include "map/field_type.h"
#include "map/mapbuffer.h"
#include "map/mapbuffer_registry.h"
#include "map/mapdata.h"
#include "map/submap.h"
#include "map_helpers.h"
#include "monster.h"
#include "options.h"
#include "options_helpers.h"
#include "overmap/omdata.h"
#include "overmap/overmap_special.h"
#include "player_activity.h"
#include "player_helpers.h"
#include "projectile.h"
#include "ranged.h"
#include "recipe.h"
#include "state_helpers.h"
#include "trap.h"
#include "type_id.h"
#include "vehicle/vehicle.h"
#include "vehicle/vehicle_part.h"
#include "weather/weather.h"

#include <algorithm>
#include <optional>
#include <ranges>
#include <sstream>
#include <string>
#include <vector>

namespace {

auto make_test_avatar(const tripoint_bub_ms& pos) -> avatar& {
    auto& you = get_avatar();
    clear_avatar();
    g->place_player(pos);
    return you;
}

/// Terrain at an absolute map square, read from a mapbuffer.
auto generated_ter(mapbuffer& buffer, const tripoint_abs_ms& p) -> const ter_t& {
    const auto qr = project_remain<coords::sm>(p);
    auto* const sub = buffer.lookup_submap_in_memory(qr.quotient_tripoint);
    REQUIRE(sub != nullptr);
    return sub->get_ter(qr.remainder_tripoint.xy()).obj();
}

} // namespace

/// Issue 3023: parts of the mansion and the cathedral had no roof, and the hole at the back of
/// the cathedral went down to the ground. A comment found the cause: skylights (t_glass_roof)
/// had NO_FLOOR and a tr_ledge trap, so they acted as open air.
/// The first section builds a skylight at z 1 over a floor at z 0 and walks the avatar onto it
/// from a floor next to it. The avatar must stay at z 1 on the skylight, with no ledge trap,
/// and the skylight must stay see-through.
/// The second section places the Mansion_Road and cathedral specials, generates every level
/// with the production mapgen, and checks each tile that wants a roof ("roof" set in its
/// terrain). The tile above it must have a floor, or be open air that itself wants a roof.
TEST_CASE("issue_3023_skylight_roofs_are_walkable_floors", "[verify_closable][issue_3023]") {
    clear_all_state();

    SECTION("a skylight holds the avatar and stays see-through") {
        const auto dangerous_prompt = override_option("DANGEROUS_TERRAIN_WARNING_PROMPT", "IGNORE");
        auto& here = get_map();
        const auto start = tripoint_bub_ms(59, 60, 1);
        const auto skylight = tripoint_bub_ms(60, 60, 1);
        for (const auto& p : {start, skylight}) {
            here.ter_set(p + tripoint_below, ter_id("t_floor"));
            here.ter_set(p, ter_id("t_floor"));
        }
        here.ter_set(skylight, ter_id("t_glass_roof"));
        for (const auto z : {0, 1}) { here.build_map_cache(z, true); }
        auto& you = make_test_avatar(start);

        CHECK(here.tr_at(skylight).is_null());
        CHECK(here.has_floor(skylight));
        CHECK_FALSE(here.has_floor(skylight, true));

        REQUIRE(avatar_action::move(you, here, tripoint_rel_ms::east()));
        CHECK(you.bub_pos() == skylight);
    }

    SECTION("generated mansion and cathedral have no roof holes") {
        const auto special_id = overmap_special_id(GENERATE("Mansion_Road", "cathedral"));
        CAPTURE(special_id.str());
        REQUIRE(special_id.is_valid());
        const auto restore_mapgen = restore_on_out_of_scope<bool>(disable_mapgen);
        disable_mapgen = false;

        auto& om = ACTIVE_OVERMAP_BUFFER.get(point_abs_om());
        const auto origin =
            special_id.str() == "cathedral"
                ? tripoint_om_omt(150, 30, 0)
                : tripoint_om_omt(150, 60, 0);
        const auto placed =
            om.place_special(*special_id, origin, om_direction::type::north, city{}, false, true);
        REQUIRE_FALSE(placed.empty());

        auto& buffer = MAPBUFFER_REGISTRY.get(mapbuffer_registry::primary_dimension_id());
        auto columns = std::vector<point_abs_omt>();
        auto top = 0;
        for (const auto& p : placed) {
            top = std::max(top, p.z());
            const auto column = project_combine(om.pos(), p).xy();
            if (std::ranges::find(columns, column) == columns.end()) { columns.push_back(column); }
        }
        for (const auto& column : columns) {
            for (const auto z : std::views::iota(-OVERMAP_DEPTH, OVERMAP_HEIGHT + 1)) {
                const auto result = buffer.generate_omt(tripoint_abs_omt(column, z));
                if (z == 0) { REQUIRE(result.is_generated()); }
            }
        }

        auto checked = 0;
        for (const auto& column : columns) {
            const auto corner = project_to<coords::ms>(tripoint_abs_omt(column, 0));
            for (const auto x : std::views::iota(0, SEEX * 2)) {
                for (const auto y : std::views::iota(0, SEEY * 2)) {
                    for (const auto z : std::views::iota(0, top + 1)) {
                        const auto p = corner + tripoint_rel_ms(x, y, z);
                        const auto& below = generated_ter(buffer, p);
                        if (!below.roof) { continue; }
                        ++checked;
                        const auto& above = generated_ter(buffer, p + tripoint_rel_ms::above());
                        if (above.has_flag(TFLAG_NO_FLOOR) && !above.roof) {
                            CAPTURE(p, below.id.str(), above.id.str());
                            FAIL_CHECK("a tile that wants a roof has open air above it");
                        }
                    }
                }
            }
        }
        CHECK(checked > 0);
    }
}

/// Issue 3723: a throwable fire extinguisher thrown into a fire did not activate, so the fire
/// kept burning. The avatar throws one with ranged::throw_item at a fire 3 tiles away. Every
/// tile within 2 tiles of the target burns at intensity 3, so a slightly off throw still lands
/// in fire. Landing must activate the item (ACT_IN_FIRE), and one pass of map item processing
/// must run its use action, which lowers the fire on the landing tile by 2.
/// The issue also says "fire extinguishers doesn't seem to leave smoke". No extinguisher code
/// makes a smoke field, and this test does not check smoke.
TEST_CASE("issue_3723_thrown_extinguisher_puts_out_fire", "[verify_closable][issue_3723]") {
    clear_all_state();
    auto& here = get_map();
    auto& you = make_test_avatar(tripoint_bub_ms(60, 60, 0));
    you.set_skill_level(skill_id("throw"), 10);
    you.str_max = 12;
    you.dex_max = 20;
    you.per_max = 20;
    you.reset_stats();
    const auto target = tripoint_bub_ms(63, 60, 0);
    for (const auto& p : here.points_in_radius(target, 2)) { here.add_field(p, fd_fire, 3); }
    REQUIRE(here.get_field_intensity(you.bub_pos(), fd_fire) == 0);

    ranged::throw_item(you, target, item::spawn(itype_id("throw_extinguisher")), std::nullopt);

    auto landed = std::optional<tripoint_bub_ms>();
    for (const auto& p : here.points_in_radius(target, 4)) {
        for (const auto* it : here.i_at(p)) {
            if (it->typeId() == itype_id("throw_extinguisher")) { landed = p; }
        }
    }
    REQUIRE(landed.has_value());
    CAPTURE(*landed);
    REQUIRE(here.get_field_intensity(*landed, fd_fire) == 3);
    auto stack = here.i_at(*landed);
    CHECK(std::ranges::any_of(stack, [](const item* it) {
        return it->typeId() == itype_id("throw_extinguisher") && it->is_active();
    }));

    here.process_items();
    CHECK(here.get_field_intensity(*landed, fd_fire) <= 1);
}

/// Issue 4411 asks for animal reproduction and growth times that fit the game's seasons, and
/// for a world option to scale them. Only the option exists: ANIMAL_LIFE_CYCLE_SCALING. This
/// test covers that part. The cow keeps "baby_timer": 343 days in JSON, so with default options
/// (30-day seasons, scaling 0 = auto) a cow breeds every ceil(343 * 30 / 14) = 735 days, not
/// "about two times a year" as the issue asks.
/// A cow and a calf spawn at turn zero with 30-day seasons. try_reproduce sets the cow's next
/// breeding time (read from its saved JSON) and try_upgrade sets the calf's growth day.
/// Auto scaling multiplies the JSON days (343 and 180) by 30 / 14, and 50 halves them.
TEST_CASE("issue_4411_animal_life_cycle_option_scales_timers", "[verify_closable][issue_4411]") {
    clear_all_state();
    const auto restore_season = on_out_of_scope([]() {
        calendar::set_season_length(get_option<int>("SEASON_LENGTH"));
    });
    calendar::set_season_length(30);
    const auto [scaling, breed_days, grow_days] = GENERATE(
        table<std::string, int, int>({{"0", 735, 386}, {"50", 172, 90}, {"100", 343, 180}}));
    CAPTURE(scaling);
    const auto option = override_option("ANIMAL_LIFE_CYCLE_SCALING", scaling);

    auto& cow = spawn_test_monster("mon_cow", tripoint_bub_ms(65, 60, 0));
    cow.try_reproduce();
    auto out = std::ostringstream();
    auto json = JsonOut(out);
    cow.serialize(json);
    auto in = std::istringstream(out.str());
    auto jsin = JsonIn(in);
    const auto saved = jsin.get_object();
    REQUIRE(saved.has_int("baby_timer"));
    CHECK(saved.get_int("baby_timer")
          == to_turn<int>(calendar::turn + time_duration::from_days(breed_days)));

    auto& calf = spawn_test_monster("mon_cow_calf", tripoint_bub_ms(67, 60, 0));
    calf.try_upgrade(false);
    CHECK(calf.get_upgrade_time() == grow_days);
}

/// Issue 4488 asks for vehicle funnels that catch more rain than the plain funnel, like the
/// metal funnel and the tarp raincatcher traps. A comment asks whether vehicle funnels and
/// funnel traps fill at different rates.
/// For each vehicle funnel part (funnel, metal funnel, tarp raincatcher) the test builds a
/// one-tile vehicle with a tank under the funnel and lets it stand in "rain" for 1 day. The
/// water in the tank must match the rate of the trap with the same catch radius (within one
/// charge), and the metal funnel and the tarp raincatcher must catch more than the funnel.
TEST_CASE("issue_4488_vehicle_raincatchers_fill_like_traps", "[verify_closable][issue_4488]") {
    clear_all_state();
    auto& here = get_map();
    auto& weather = get_weather();
    const auto restore_weather = restore_on_out_of_scope(weather.weather_override);
    const auto start = calendar::turn_zero + 1_days;
    // "rain" has medium precipitation: 6 mm per hour in proc_weather_sum.
    const auto rain_mm_per_hour = 6.0;
    const auto collected = [&](const std::string& part, const tripoint_bub_ms& pos) {
        auto* const veh = here.add_vehicle(vproto_id("none"), pos, 0_degrees, 0, 0);
        REQUIRE(veh != nullptr);
        REQUIRE(veh->install_part(tripoint_mnt_veh::zero(), vpart_id("frame_vertical"), true) >= 0);
        const auto tank = veh->install_part(tripoint_mnt_veh::zero(), vpart_id("tank"), true);
        REQUIRE(tank >= 0);
        REQUIRE(veh->install_part(tripoint_mnt_veh::zero(), vpart_id(part), true) >= 0);
        REQUIRE(veh->part(tank).is_tank());
        weather.weather_override = weather_type_id("clear");
        veh->update_time(start, false);
        REQUIRE(veh->part(tank).ammo_remaining() == 0);
        weather.weather_override = weather_type_id("rain");
        veh->update_time(start + 1_days, false);
        return veh->part(tank).ammo_remaining();
    };
    const auto expected = [&](const std::string& trap) {
        return to_turns<int>(1_days) / trap_str_id(trap)->funnel_turns_per_charge(rain_mm_per_hour);
    };

    const auto funnel = collected("funnel", tripoint_bub_ms(50, 50, 0));
    const auto metal = collected("metal_funnel", tripoint_bub_ms(50, 55, 0));
    const auto tarp = collected("tarp_raincatcher_part", tripoint_bub_ms(50, 65, 0));
    CHECK(funnel == Approx(expected("tr_funnel")).margin(1));
    CHECK(metal == Approx(expected("tr_metal_funnel")).margin(1));
    CHECK(tarp == Approx(expected("tr_raincatcher")).margin(1));
    CHECK(metal > funnel);
    CHECK(tarp > funnel);
}

/// Issue 4555: cooking over a hobo stove made crafting progress go negative. While crafting,
/// the avatar refuels nearby fires from a firewood source. Moving fuel costs at least 200
/// moves, which left the avatar with negative moves, and the craft turned negative moves into
/// negative progress.
/// The first section cooks meat over a burning hobo stove next to the avatar, with splinters
/// on a firewood source tile on the other side. Each game turn adds the avatar's speed to its
/// moves and runs the activity while moves are positive, as game::do_turn does. The fire is
/// older than 10 minutes with no fuel in it, so the avatar must refuel it. The craft progress
/// must never drop or go below zero, and the craft must finish.
/// The second section covers a comment that very long crafts showed negative progress. It
/// starts the nodachi craft, moves the clock 1000 days ahead, and lets the activity catch up.
/// The progress counter must reach 10'000'000 (done), not wrap below zero.
TEST_CASE("issue_4555_hobo_stove_craft_progress_never_negative", "[verify_closable][issue_4555]") {
    clear_all_state();
    set_time(calendar::turn_zero + 12_hours);
    auto& here = get_map();
    const auto crafting = [](const avatar& you) {
        return you.activity && you.activity->id() == activity_id("ACT_CRAFT");
    };

    SECTION("cooking over a hobo stove that needs refueling") {
        auto& you = make_test_avatar(tripoint_bub_ms(60, 60, 0));
        const auto stove = tripoint_bub_ms(61, 60, 0);
        const auto firewood = tripoint_bub_ms(59, 60, 0);
        here.furn_set(stove, furn_id("f_hobo_stove"));
        REQUIRE(here.add_field(stove, fd_fire, 1, 30_minutes));
        here.trap_set(firewood, trap_str_id("tr_firewood_source").id());
        for (const auto i : std::views::iota(0, 20)) {
            (void)i;
            here.add_item(firewood, item::spawn(itype_id("splinter")));
        }
        const auto firewood_before = here.i_at(firewood).size();
        you.wear_item(item::spawn(itype_id("backpack")), false);
        you.i_add(item::spawn(itype_id("pan")));
        you.i_add(item::spawn(itype_id("meat")));
        const auto& rec = recipe_id("meat_cooked").obj();
        you.learn_recipe(&rec);
        you.set_skill_level(rec.skill_used, std::max(rec.difficulty, 1));

        you.make_craft(rec.ident(), 1);
        REQUIRE(crafting(you));
        const auto crafts = you.items_with([](const item& it) { return it.is_craft(); });
        REQUIRE(crafts.size() == 1);
        const auto* const craft = crafts.front();

        auto last_counter = craft->get_counter();
        auto turns = 0;
        while (crafting(you) && turns < 5000) {
            ++turns;
            calendar::turn += 1_turns;
            you.moves += you.get_speed();
            while (you.moves > 0 && crafting(you)) {
                you.activity->do_turn(you);
                if (!crafting(you)) { break; }
                const auto counter = craft->get_counter();
                CAPTURE(turns, you.moves);
                REQUIRE(counter >= 0);
                REQUIRE(counter >= last_counter);
                last_counter = counter;
            }
        }
        CHECK(here.i_at(firewood).size() < firewood_before);
        CHECK_FALSE(crafting(you));
        CHECK(you.has_amount(itype_id("meat_cooked"), 1));
    }

    SECTION("a long craft caught up after a long absence") {
        auto& you = make_test_avatar(tripoint_bub_ms(60, 60, 0));
        you.set_mutation(trait_id("DEBUG_HS"));
        you.set_mutation(trait_id("DEBUG_STORAGE"));
        you.i_add(item::spawn(itype_id("atomic_lamp")));
        const auto& rec = recipe_id("nodachi").obj();
        auto command = craft_command(&rec, 1, false, &you);
        auto* const craft = you.start_craft(command, you.bub_pos());
        REQUIRE(craft != nullptr);
        REQUIRE(crafting(you));
        REQUIRE(craft->get_counter() == 0);

        calendar::turn += 1000_days;
        you.activity->init_all_moves(you);
        CHECK(craft->get_counter() == 10'000'000);
    }
}

/// Issue 5016: the Last Flight scenario mission (MISSION_HELICOPTER_REFUEL) failed with
/// "Unable to find and assign mission target s_air_hangars". The mission looked for an
/// airport only within 100 overmap tiles.
/// The test turns every existing s_air_hangars tile in reach of the mission search into a
/// field, so the mission must place a new airport, then assigns the mission to the avatar.
/// No debug message may appear, and the mission target must be an s_air_hangars tile.
TEST_CASE("issue_5016_last_flight_mission_finds_airport", "[verify_closable][issue_5016]") {
    clear_all_state();
    auto& you = get_avatar();
    auto find_params = omt_find_params{};
    find_params.types.emplace_back("s_air_hangars", ot_match_type::type);
    find_params.search_range = {0, mission_target_params{}.search_range};
    find_params.search_layers = std::make_pair(0, 0);
    find_params.existing_only = true;
    for (const auto& p : ACTIVE_OVERMAP_BUFFER.find_all(you.abs_omt_pos(), find_params)) {
        ACTIVE_OVERMAP_BUFFER.ter_set(p, oter_id("field"));
    }

    auto* const miss =
        mission::reserve_new(mission_type_id("MISSION_HELICOPTER_REFUEL"), character_id());
    REQUIRE(miss != nullptr);
    const auto messages = capture_debugmsg_during([&]() { miss->assign(you); });
    CHECK(messages.empty());

    const auto target = miss->get_target();
    REQUIRE(target != overmap::invalid_tripoint);
    CHECK(ACTIVE_OVERMAP_BUFFER.ter(target)->get_type_id() == oter_type_str_id("s_air_hangars"));
}
