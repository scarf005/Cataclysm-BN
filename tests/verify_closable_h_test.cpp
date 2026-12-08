#include "../src/map/map.h"
#include "activity_skip_wait_helpers.h"
#include "avatar.h"
#include "bionics.h"
#include "calendar.h"
#include "cata_utility.h"
#include "catch/catch.hpp"
#include "compute/compute_backend.h"
#include "filesystem.h"
#include "flag.h"
#include "game.h"
#include "item.h"
#include "item/book_scanning.h"
#include "item/digital_media.h"
#include "item_contents.h"
#include "itype.h"
#include "map/mapbuffer.h"
#include "map/mapbuffer_registry.h"
#include "map/submap.h"
#include "map_helpers.h"
#include "melee.h"
#include "monster.h"
#include "player_activity.h"
#include "player_helpers.h"
#include "recipe.h"
#include "rng.h"
#include "skill.h"
#include "sounds.h"
#include "state_helpers.h"
#include "type_id.h"
#include "weather/weather.h"
#include "weather/weather_gen.h"
#include "weather/weather_type.h"
#include "world.h"

#include <algorithm>
#include <cstdlib>
#include <memory>
#include <string>
#include <vector>

extern bool parallel_enabled;

namespace {

const auto issue_8277_omt = tripoint_abs_omt(35000, 36000, 0);

auto check_issue_8277_base_submap(const submap* sm, const bool with_table) -> void {
    REQUIRE(sm != nullptr);
    CHECK(sm->get_ter(point_sm_ms::zero()) == ter_id("t_rock"));
    CHECK(sm->get_furn(point_sm_ms(1, 1)) == furn_id("f_chair"));
    CHECK(sm->get_ter(point_sm_ms(5, 5)) == ter_id("t_floor"));
    if (with_table) { CHECK(sm->get_furn(point_sm_ms(2, 2)) == furn_id("f_table")); }
}

/// Average damage per second of 250 single attacks by @p attacker on @p defender with @p weapon,
/// repeated in groups until 30 crits occur, as in effective_dps_test.cpp.
auto smoker_dps_trials(avatar& attacker, monster& defender, const item& weapon) -> double {
    constexpr auto trials = 250;
    auto total_damage = 0;
    auto total_moves = 0;
    clear_character(attacker);
    melee::clear_stats();
    auto stats = melee::get_stats();
    for (auto i = 0; i < 6 && stats.actual_crit_count < 30; ++i, stats = melee::get_stats()) {
        for (auto j = 0; j < trials; ++j) {
            clear_character(attacker);
            attacker.wield(item::spawn(weapon));
            REQUIRE(attacker.primary_weapon().type == weapon.type);
            const auto before_moves = attacker.get_moves();
            const auto starting_hp = defender.get_hp_max();
            defender.set_hp(starting_hp);
            attacker.melee_attack(defender, false);
            total_damage += std::max(0, starting_hp - defender.get_hp());
            total_moves += std::abs(attacker.get_moves() - before_moves);
            sounds::reset_sounds();
        }
    }
    return 100.0 * total_damage / total_moves;
}

struct dps_pair {
    double expected = 0.0;
    double actual = 0.0;
};

/// Seeds the RNG with @p seed before the estimate and before the trials, as check_actual_dps does.
auto smoker_dps_with_seed(const unsigned seed) -> dps_pair {
    auto& dummy = get_avatar();
    auto smoker = monster(mtype_id("mon_zombie_smoker"));
    const auto& clumsy_sword = *item::spawn_temporary("test_clumsy_sword");
    rng_set_engine_seed(seed);
    clear_character(dummy);
    const auto expected = clumsy_sword.effective_dps(dummy, smoker);
    rng_set_engine_seed(seed);
    const auto actual = smoker_dps_trials(dummy, smoker, clumsy_sword);
    return {.expected = expected, .actual = actual};
}

auto spawn_with_charges(const char* id, const int charges) -> detached_ptr<item> {
    auto it = item::spawn(id);
    if (it->count_by_charges()) { it->charges = charges; }
    return it;
}

auto give_integrated_toolset(avatar& you) -> void {
    you.set_max_power_level(2000_kJ);
    you.set_power_level(2000_kJ);
    you.add_bionic(bionic_id("bio_tools"));
    REQUIRE(you.has_active_bionic(bionic_id("bio_tools")));
}

/// Starts @p rid with make_craft and runs the ACT_CRAFT activity turn by turn until it ends.
/// Returns false when the activity did not start.
auto craft_to_completion(avatar& you, const recipe_id& rid) -> bool {
    you.make_craft(rid, 1);
    if (!you.activity || you.activity->id() != activity_id("ACT_CRAFT")) { return false; }
    for (auto turns = 0;
         turns < 20000 && you.activity && you.activity->id() == activity_id("ACT_CRAFT"); ++turns) {
        calendar::turn += 1_turns;
        you.moves = 100;
        you.activity->do_turn(you);
    }
    return true;
}

auto prepare_crafter(const recipe_id& rid) -> avatar& {
    clear_all_state();
    auto& you = get_avatar();
    clear_character(you);
    set_time(calendar::turn_zero + 12_hours);
    you.wear_item(item::spawn("backpack"), false);
    const auto& rec = rid.obj();
    for (const auto& [skill, level] : rec.required_skills) { you.set_skill_level(skill, 10); }
    you.set_skill_level(rec.skill_used, 10);
    you.learn_recipe(&rec);
    return you;
}

} // namespace

/// Issue #8277: a submap reset to its mapgen state on every load after the player changed it.
/// PR #8443 found the cause: when a submap left the reality bubble, its data went to the
/// mapbuffer write-back cache, and loading it again read the old data from disk and dropped the
/// cached writes. The test puts four submaps of one overmap tile in a test dimension. The base
/// submap has rock at (0,0) and a chair at (1,1) on a floor. It unloads the tile (as leaving the
/// bubble does), loads it again before any save, and checks the rock and chair. It then places a
/// table at (2,2), unloads the tile again, saves, drops the whole buffer and loads the tile from
/// the database, as reloading the game does. Rock, chair and table must all be there. The save
/// cannot be loaded in a test, so this checks the evict, reload and save mechanism only.
TEST_CASE(
    "issue_8277_evicted_submap_changes_survive_reload_and_save", "[verify_closable][issue_8277]") {
    auto* const w = g->get_active_world();
    REQUIRE(w != nullptr);
    const auto dim = dimension_id("issue_8277_" + get_pid_string());
    const auto cleanup = on_out_of_scope([&]() {
        if (w->is_save_tx_active()) { w->rollback_save_tx(); }
        MAPBUFFER_REGISTRY.unload_dimension(dim);
        static_cast<void>(w->delete_dimension_data(dim.str()));
    });
    const auto restore_mapgen = restore_on_out_of_scope<bool>(disable_mapgen);
    disable_mapgen = false;
    auto& buffer = MAPBUFFER_REGISTRY.get(dim);
    const auto base = project_to<coords::sm>(issue_8277_omt);
    for (const auto offset : {point_zero, point_east, point_south, point_south_east}) {
        const auto pos = base + offset;
        auto sm = std::make_unique<submap>(pos, dim);
        sm->set_all_ter(ter_id("t_floor"));
        if (offset == point_zero) {
            sm->set_ter(point_sm_ms::zero(), ter_id("t_rock"));
            sm->set_furn(point_sm_ms(1, 1), furn_id("f_chair"));
        }
        REQUIRE(buffer.add_submap(pos, sm));
    }
    const auto load = mapbuffer_lookup_options{.mode = mapbuffer_lookup_mode::load_from_disk};

    buffer.unload_omt(issue_8277_omt);
    REQUIRE(buffer.lookup_submap_in_memory(base) == nullptr);
    auto* reloaded = buffer.get_submap(base, load);
    check_issue_8277_base_submap(reloaded, false);
    reloaded->set_furn(point_sm_ms(2, 2), furn_id("f_table"));

    buffer.unload_omt(issue_8277_omt);
    REQUIRE(buffer.lookup_submap_in_memory(base) == nullptr);
    w->start_save_tx();
    buffer.save(false, false, false);
    w->commit_save_tx();
    buffer.clear();
    REQUIRE(buffer.lookup_submap_in_memory(base) == nullptr);
    check_issue_8277_base_submap(buffer.get_submap(base, load), true);
}

/// Issue #9375: outdoor ambient sound was 65-72 dB in fine weather, so the player's sounds were
/// lost in it. PR #10204 lowered the base ambient by 10 dB and says walking (60 dB) is now a bit
/// above average ambient. The test samples the default weather generator every 6 hours for a
/// year with three seeds. For each sample without precipitation it sets that weather type and
/// wind speed, runs the player's hearing pass (sounds::process_sound_markers) on an outdoor tile
/// with no other sounds, and reads the ambient volume the sidebar shows (Character::volume). The
/// median must be below the 60 dB walking volume (game::walk_move) and below the reported 65 dB.
TEST_CASE(
    "issue_9375_fine_weather_outdoor_ambient_is_below_walking", "[verify_closable][issue_9375]") {
    clear_all_state();
    auto& you = get_avatar();
    auto& here = get_map();
    here.build_map_cache(you.bub_pos().z());
    REQUIRE(here.is_outside(you.bub_pos()));
    REQUIRE_FALSE(you.is_deaf());
    auto& weather = get_weather();
    const auto restore_weather = restore_on_out_of_scope<weather_type_id>(weather.weather_id);
    const auto restore_wind = restore_on_out_of_scope<units::speed>(weather.windspeed);
    const auto& wgen = weather.get_cur_weather_gen();
    const auto begin = calendar::turn_zero;
    const auto end = begin + calendar::year_length();
    auto volumes = std::vector<int>{};
    for (const auto seed : {317'024'741U, 870'078'684U, 1'192'447'748U}) {
        for (auto t = begin; t < end; t += 6_hours) {
            const auto w = wgen.get_weather(tripoint_abs_ms::zero(), t, seed);
            const auto& type = wgen.get_weather_conditions(w);
            if (type->precip != precip_class::none) { continue; }
            weather.weather_id = type;
            weather.windspeed = units::from_kmh(static_cast<int>(w.windpower));
            sounds::reset_sounds();
            you.volume = 0;
            sounds::process_sound_markers(&you);
            volumes.push_back(you.volume);
        }
    }
    sounds::reset_sounds();
    REQUIRE(volumes.size() > 100);
    std::ranges::sort(volumes);
    const auto median = volumes[volumes.size() / 2];
    const auto p90 = volumes[volumes.size() * 9 / 10];
    CAPTURE(volumes.size(), volumes.front(), median, p90, volumes.back());
    CHECK(median < 60);
    CHECK(median < 65);
}

/// Issue #10015: a book loaded from an e-ink tablet showed as "[e-copy] ... (-1 turns)" and
/// disappeared at once. That copy came from the Tablet e-book mod (LUA_EBOOK), which PR #10882
/// made obsolete; the tablet now keeps books as files and reads them in place. The test scans
/// a book with a wrist computer (the scan activity), copies the file to an SD card, and loads
/// it onto an e-ink tablet with the tablet's "Load from SD card" function. The tablet must not
/// use LUA_EBOOK. The loaded file must not be ethereal or show "turns" in its name, must take
/// time to read, and must still be on the tablet after the read activity ends and trains the
/// skill, as the tablet's "Read book" entry (avatar::read) does.
TEST_CASE("issue_10015_eink_tablet_book_stays_after_reading", "[verify_closable][issue_10015]") {
    clear_all_state();
    const auto cleanup = on_out_of_scope([]() { clear_all_state(); });
    set_time(calendar::turn_zero + 12_hours);
    auto& who = get_avatar();
    clear_character(who);
    const auto run_activity = [&who](const int limit) {
        for (auto turn = 0; turn < limit && !who.activity->is_null(); ++turn) {
            calendar::turn += 1_turns;
            who.moves = 100;
            who.activity->do_turn(who);
        }
    };

    auto& scanner = who.i_add(item::spawn("wrist_comp_budget"));
    scanner.ammo_set(itype_id("battery"), 10);
    auto& book = who.i_add(item::spawn("test_scannable_book"));
    REQUIRE(start_book_scan(who, scanner, book));
    run_activity(300);
    REQUIRE(who.activity->is_null());
    REQUIRE(scanner.contents.num_item_stacks() == 1);
    auto& card = who.i_add(item::spawn("sd_memory_card"));
    REQUIRE(upload_digital_files(who, {.source = scanner, .destination = card}) == 1);

    auto& tablet = who.i_add(item::spawn("eink_tablet_pc"));
    tablet.ammo_set(itype_id("battery"), 160);
    CHECK_FALSE(tablet.type->can_use("LUA_EBOOK"));
    REQUIRE(download_digital_reading_material(tablet, card, who) == 1);
    REQUIRE(tablet.contents.num_item_stacks() == 1);
    auto& file = tablet.contents.front();
    CHECK(is_digital_reading_material(file));
    CHECK(file.typeId() == book.typeId());
    CHECK_FALSE(file.has_flag(flag_ETHEREAL_ITEM));
    CHECK(file.tname().find("turns") == std::string::npos);
    CHECK(who.time_to_read(file, who) > 0);
    REQUIRE(digital_reader_for(who, file));

    REQUIRE(who.read(&file, true));
    REQUIRE_FALSE(who.activity->is_null());
    run_activity(3000);
    CHECK(who.activity->is_null());
    CHECK(who.get_skill_level_object(skill_id("electronics")).exercise() > 0);
    REQUIRE(tablet.contents.num_item_stacks() == 1);
    CHECK(tablet.contents.front().typeId() == book.typeId());
    CHECK(tablet.ammo_remaining() < 160);
}

/// Issue #10062: with multithreading off, an indoor area that should be lit stayed dark when the
/// player entered and lit up a few turns later. PR #10169 marks the CPU lightmap stale when the
/// transparency cache changes, and PR #10163 builds the lightmap in the per-turn map cache pass.
/// The test runs at night in clear weather, with MULTITHREADING off and on. A closed room has
/// walls, a roof and a closed door on its west wall; a lit torch lies on the ground outside the
/// door. The avatar opens the door (map::open_door), steps to the tile inside the door and waits
/// one turn through game::do_turn. The light on that tile must equal the light of a newly built
/// lightmap, and that light must be more than the light inside with the door closed.
TEST_CASE(
    "issue_10062_room_lights_up_on_the_turn_the_door_opens", "[verify_closable][issue_10062]") {
    const auto threads = GENERATE(false, true);
    CAPTURE(threads, cata_compute::uses_sdl_gpu_compute());
    const auto restore_threads = restore_on_out_of_scope<bool>(parallel_enabled);
    setup_wait_scene(wait_scene::field);
    parallel_enabled = threads;
    calendar::turn = sunset(calendar::turn) + 4_hours;
    MAPBUFFER.for_each_simulated_submap([](const tripoint_abs_sm&, submap& sm) {
        sm.last_touched = calendar::turn;
    });
    hold_weather(weather_type_id("clear"), 18_c);
    g->reset_light_level();

    auto& here = get_map();
    auto& you = get_avatar();
    const auto origin = you.bub_pos();
    const auto door = origin + tripoint_rel_ms(2, 0, 0);
    const auto inside = origin + tripoint_rel_ms(3, 0, 0);
    for (auto dx = 2; dx <= 6; ++dx) {
        for (auto dy = -2; dy <= 2; ++dy) {
            const auto p = origin + tripoint_rel_ms(dx, dy, 0);
            const auto wall = dx == 2 || dx == 6 || dy == -2 || dy == 2;
            here.ter_set(p, ter_id(wall ? "t_wall" : "t_floor"));
            here.furn_set(p, furn_id("f_null"));
            here.i_clear(p);
            here.ter_set(p + tripoint_above, ter_id("t_flat_roof"));
        }
    }
    here.ter_set(door, ter_id("t_door_c"));
    const auto torch_tile = origin + tripoint_rel_ms(1, 0, 0);
    here.add_item(torch_tile, item::spawn(itype_id("torch_lit")));
    you.setpos(torch_tile);
    here.invalidate_map_cache(origin.z());
    here.build_map_cache(origin.z());
    const auto closed_light = here.ambient_light_at(inside);

    REQUIRE(here.open_door(static_cast<Character*>(&you), door, false));
    REQUIRE(here.ter(door) == ter_id("t_door_o"));
    you.setpos(inside);
    const auto state = wait_through_activity(1_turns);
    INFO(state.error_or(""));
    REQUIRE(state.has_value());

    const auto light = here.ambient_light_at(inside);
    here.invalidate_lightmap_caches();
    here.build_map_cache(origin.z());
    const auto fresh_light = here.ambient_light_at(inside);
    CAPTURE(closed_light, light, fresh_light);
    REQUIRE(fresh_light > closed_light);
    CHECK(light == Approx(fresh_light));
}

/// Issue #10066: the "effective vs actual damage per second" check for the smoker zombie and the
/// clumsy sword sat on the 35% tolerance floor (ratio 0.652 against 0.65), so it passed or failed
/// with process state and platform. PR #8363 seeds the RNG before the estimate and the trials. The
/// issue asks for a check that does not sit on the boundary. The test runs that case as
/// check_actual_dps does, with the RNG seeded first. The result for seed 1 must not change when
/// earlier code used the RNG (rng_bits and a normal roll, which leaves a cached value in the
/// normal distribution). Then for seeds 1 to 8 the simulated DPS must stay within the 35%
/// tolerance of the estimate, so the check holds for any RNG sequence and not one chosen seed.
TEST_CASE(
    "issue_10066_smoker_dps_check_is_not_on_the_tolerance_boundary",
    "[verify_closable][issue_10066]") {
    const auto restore_rng = restore_on_out_of_scope(rng_get_engine());
    clear_all_state();

    SECTION("earlier RNG use does not change the result") {
        const auto first = smoker_dps_with_seed(1U);
        for (auto i = 0; i < 1000; ++i) { rng_bits(); }
        normal_roll(0.0, 1.0);
        const auto second = smoker_dps_with_seed(1U);
        CHECK(first.expected == second.expected);
        CHECK(first.actual == second.actual);
    }
    SECTION("every seed stays within the tolerance") {
        for (auto seed = 1U; seed <= 8U; ++seed) {
            const auto dps = smoker_dps_with_seed(seed);
            CAPTURE(seed, dps.expected, dps.actual, dps.actual / dps.expected);
            CHECK(dps.actual == Approx(dps.expected).epsilon(0.35f));
        }
    }
}

/// Issue #11024: crafting a STANAG 20 magazine or 5.56 NATO rounds stopped after a few minutes
/// with "You no longer have a none". The reporter had an active integrated toolset bionic, an
/// electric forge with a UPS mod running on an advanced UPS, and a press. PR #11029 lets the
/// crafter use a tool whose charges come from the player and the ground together, and drains the
/// UPS of a UPS-modded tool. The test gives the avatar the active integrated toolset (HAMMER
/// quality and toolset charges from bionic power), an anvil and tongs, and runs each craft
/// through make_craft and the ACT_CRAFT activity to the end, so every 5% tool check runs. For the
/// magazine the UPS-modded forge with no charges of its own is carried or on the ground, with a
/// carried advanced UPS; the magazine must be made and the UPS must lose charge. For the rounds
/// the toolset is the only heat source and a hand press gives CASING_PRESSING 2; one round must
/// be made and bionic power must drop.
TEST_CASE(
    "issue_11024_crafts_magazine_and_rounds_with_reported_tools",
    "[verify_closable][issue_11024]") {
    SECTION("STANAG 20 magazine with a UPS-modded forge") {
        const auto forge_on_ground = GENERATE(false, true);
        CAPTURE(forge_on_ground);
        const auto rid = recipe_id("stanag20");
        auto& you = prepare_crafter(rid);
        auto& here = get_map();
        give_integrated_toolset(you);
        you.i_add(item::spawn("anvil"));
        you.i_add(item::spawn("tongs"));
        you.i_add(item::spawn("small_repairkit", calendar::turn, 500));
        you.i_add(item::spawn("scrap"));
        you.i_add(item::spawn("scrap"));
        auto forge = item::spawn("forge", calendar::start_of_cataclysm, 0);
        forge->put_in(item::spawn("battery_ups"));
        REQUIRE(forge->has_flag(flag_USE_UPS));
        if (forge_on_ground) {
            here.add_item(you.bub_pos(), std::move(forge));
        } else {
            you.i_add(std::move(forge));
        }
        auto& ups = you.i_add(item::spawn("adv_UPS_off", calendar::start_of_cataclysm, 5000));
        const auto ups_before = ups.ammo_remaining();
        REQUIRE(ups_before > 0);

        REQUIRE(craft_to_completion(you, rid));
        CHECK_FALSE((you.activity && you.activity->id() == activity_id("ACT_CRAFT")));
        CHECK(you.has_amount(itype_id("stanag20"), 1));
        CHECK(ups.ammo_remaining() < ups_before);
    }
    SECTION("5.56 NATO round with the integrated toolset") {
        const auto rid = recipe_id("556");
        auto& you = prepare_crafter(rid);
        give_integrated_toolset(you);
        you.i_add(item::spawn("press"));
        you.i_add(spawn_with_charges("223_casing", 10));
        you.i_add(spawn_with_charges("smrifle_primer", 10));
        you.i_add(spawn_with_charges("gunpowder", 60));
        you.i_add(spawn_with_charges("copper", 10));
        you.i_add(spawn_with_charges("lead", 10));
        const auto power_before = you.get_power_level();

        REQUIRE(craft_to_completion(you, rid));
        CHECK_FALSE((you.activity && you.activity->id() == activity_id("ACT_CRAFT")));
        CHECK(you.charges_of(itype_id("556")) >= 1);
        CHECK(you.get_power_level() < power_before);
    }
}
