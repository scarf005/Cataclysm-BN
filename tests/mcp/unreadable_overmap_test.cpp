#include "avatar.h"
#include "cata_utility.h"
#include "catacharset.h"
#include "catch/catch.hpp"
#include "coordinates.h"
#include "debug.h"
#include "filesystem.h"
#include "fresh_world.h"
#include "game.h"
#include "game/map_constants.h"
#include "game/mission.h"
#include "map_iterator.h"
#include "memory_fast.h"
#include "mongroup.h"
#include "npc.h"
#include "npc_class.h"
#include "overmap/overmap.h"
#include "overmap/overmap_place.h"
#include "overmap/overmapbuffer.h"
#include "overmap/overmapbuffer_registry.h"
#include "state_helpers.h"
#include "type_id.h"
#include "world.h"

#include <algorithm>
#include <functional>
#include <iterator>
#include <optional>
#include <ostream>
#include <ranges>
#include <set>
#include <sqlite3.h>
#include <string>
#include <vector>

namespace {

/// A world of its own whose overmap west of the start does not load until repair() is called.
struct unreadable_neighbour {
    unreadable_neighbour(): place(save_format::V2_COMPRESSED_SQLITE3) {
        overmaps().get(west);
        overmaps().get(home);
        REQUIRE(g->save(false));
        read_good();
        write("not an overmap");
        reload();
    }
    /// Keep the file as it is now for repair().
    auto read_good() -> void {
        REQUIRE(g->get_active_world()->read_overmap("", west, [&](std::istream& in) {
            good.assign(std::istreambuf_iterator<char>(in), {});
        }));
    }
    static auto overmaps() -> overmapbuffer& { return get_overmapbuffer(dimension_id()); }
    static auto write(const std::string& text) -> void {
        // Close the terrain before replacing its document with a broken one.
        forget_overmaps();
        auto* const world = g->get_active_world();
        world->start_save_tx();
        world->write_overmap("", west, [&](std::ostream& out) { out << text; });
        world->commit_save_tx();
    }
    /// Read both overmaps from the save again, as loading the game does.
    static auto reload() -> void {
        forget_overmaps();
        const auto messages = capture_debugmsg_during([] {
            overmaps().get(home);
            overmaps().get(west);
        });
        CAPTURE(messages);
        REQUIRE(overmaps().get(west).failed_to_load());
    }
    auto repair() const -> void {
        write(good);
        forget_overmaps();
        overmaps().get(home);
        REQUIRE_FALSE(overmaps().get(west).failed_to_load());
    }

    static constexpr auto home = point_abs_om(0, 0);
    static constexpr auto west = point_abs_om(-1, 0);
    format_world place;
    std::string good;
};

/// The first submap of the start overmap, and one behind its west border.
constexpr auto inside = tripoint_abs_sm(0, 8, 0);
constexpr auto outside = tripoint_abs_sm(-1, 8, 0);

/// The good text, broken at its end: whatever the reader took from it before the end was taken.
auto cut(const std::string& good) -> std::string {
    return good.substr(0, good.rfind('}')) + ", \"cut\": [";
}

/// How many groups at `at` head for `target`. No generated group does.
auto groups(const tripoint_abs_sm& at, const tripoint_abs_sm& target) -> int {
    return std::ranges::
        count_if(unreadable_neighbour::overmaps().groups_at(at), [&](const mongroup* group) {
            return group->target == target;
        });
}

} // namespace

/// An overmap that did not load is never written, so that its file can still be repaired. A horde
/// that walked into it was gone after the next save. It must be there once the file is repaired.
TEST_CASE("a horde that walks into an unreadable overmap is not lost", "[overmap][save][horde]") {
    clear_all_state();
    const auto neighbour = unreadable_neighbour();
    constexpr auto target = tripoint_abs_sm(-20, 8, 0);
    auto& overmaps = unreadable_neighbour::overmaps();
    auto group = mongroup(mongroup_id("GROUP_ZOMBIE"), inside, 1, 5);
    group.horde = true;
    group.set_target(target);
    group.set_interest(100);

    SECTION("an ordinary one") {
        group.horde_behaviour = "roam";
        REQUIRE(overmaps.create_horde(group) != nullptr);
        for (auto turn = 0; turn < 80 && groups(inside, target) > 0; ++turn) {
            overmaps.move_hordes();
        }
    }
    SECTION("a nemesis") {
        group.horde_behaviour = "nemesis";
        group.set_nemesis_target(target);
        REQUIRE(overmaps.create_horde(group) != nullptr);
        for (auto turn = 0; turn < 80 && groups(inside, target) > 0; ++turn) {
            overmaps.move_nemesis();
        }
    }
    REQUIRE(groups(inside, target) == 0);
    // It keeps the place that it walked to, and shows up nowhere else.
    CHECK(groups(tripoint_abs_sm(OMAPX * 2 - 1, 8, 0), target) == 0);

    REQUIRE(g->save(false));
    // A second session with the damaged file, in which nothing moves.
    unreadable_neighbour::reload();
    REQUIRE(g->save(false));
    neighbour.repair();

    CHECK(groups(outside, target) == 1);
}

/// The same for an NPC, who also must be able to walk back.
TEST_CASE("an NPC who walks into an unreadable overmap is not lost", "[overmap][save][npc]") {
    clear_all_state();
    const auto neighbour = unreadable_neighbour();
    const auto who = make_shared_fast<npc>();
    who->randomize(NC_NONE);
    who->spawn_at_sm(inside);
    unreadable_neighbour::overmaps().insert_npc(who);
    const auto id = who->getID();

    const auto walk = capture_debugmsg_during([&] {
        who->travel_overmap(outside);
        who->travel_overmap(inside);
        who->travel_overmap(outside);
    });
    CHECK(walk.empty());

    REQUIRE(g->save(false));
    unreadable_neighbour::reload();
    REQUIRE(unreadable_neighbour::overmaps().find_npc(id) != nullptr);
    REQUIRE(g->save(false));
    neighbour.repair();

    const auto& owner = unreadable_neighbour::overmaps().get(unreadable_neighbour::west);
    REQUIRE(owner.find_npc(id) != nullptr);
    CHECK(owner.find_npc(id)->abs_sm_pos() == outside);
}

/// The read of a damaged file can fail after its hordes and NPCs were taken in. They walked over to
/// the neighbour, were saved there, and were in the world twice once the file was repaired.
TEST_CASE("nobody leaves a half-read overmap", "[overmap][save][horde][npc]") {
    clear_all_state();
    auto neighbour = unreadable_neighbour();
    neighbour.repair();
    auto& overmaps = unreadable_neighbour::overmaps();
    constexpr auto target = tripoint_abs_sm(20, 8, 0);
    auto group = mongroup(mongroup_id("GROUP_ZOMBIE"), outside, 1, 5);
    group.horde = true;
    group.horde_behaviour = "roam";
    group.set_target(target);
    group.set_interest(100);
    REQUIRE(overmaps.create_horde(group) != nullptr);
    const auto who = make_shared_fast<npc>();
    who->randomize(NC_NONE);
    who->spawn_at_sm(outside);
    overmaps.insert_npc(who);
    const auto id = who->getID();
    REQUIRE(g->save(false));
    neighbour.read_good();

    unreadable_neighbour::write(cut(neighbour.good));
    unreadable_neighbour::reload();
    if (const auto half_read = overmaps.find_npc(id)) { half_read->travel_overmap(inside); }
    for (auto turn = 0; turn < 80; ++turn) { overmaps.move_hordes(); }
    REQUIRE(g->save(false));
    neighbour.repair();

    CHECK(groups(outside, target) == 1);
    CHECK(groups(inside, target) == 0);
    const auto& home = overmaps.get(unreadable_neighbour::home);
    const auto& west = overmaps.get(unreadable_neighbour::west);
    CHECK(home.find_npc(id) == nullptr);
    CHECK(west.find_npc(id) != nullptr);
}

/// Another program can have the file of the character while the player walks into new land. Such an
/// overmap is never saved, but the unique specials on it counted as placed, also in the save. The
/// land was made without them later, and the world never got them.
TEST_CASE("land that could not be kept gives its unique specials back", "[overmap][save]") {
    clear_all_state();
    const auto place = format_world(save_format::V2_COMPRESSED_SQLITE3);
    const auto overmaps = []() -> overmapbuffer& { return get_overmapbuffer(dimension_id()); };
    overmaps().get(point_abs_om());
    REQUIRE(g->save(false));
    const auto save_id = get_avatar().get_save_id();
    const auto reload = [&] {
        g->setup(false);
        REQUIRE(g->load(save_t::from_save_id(save_id)));
    };
    const auto claims = [&] { return overmaps().unique_specials() | std::ranges::to<std::set>(); };
    // The start overmap has most of the unique specials, so the others would hardly get one.
    const auto reload_without_claims = [&] {
        reload();
        const auto taken = overmaps().unique_specials();
        overmaps().release_unique_specials({taken.begin(), taken.end()});
    };

    reload_without_claims();
    // Far enough from the start that a load does not open it. Not every new overmap has a unique
    // special.
    const auto before = claims();
    auto unlucky = std::vector<point_abs_om>{};
    auto found = std::optional<point_abs_om>{};
    for (auto x = 10; x < 20 && !found; ++x) {
        const auto at = point_abs_om(x, 10);
        overmaps().get(at);
        if (claims() != before) {
            found = at;
        } else {
            unlucky.push_back(at);
        }
    }
    REQUIRE(found);
    const auto wanted = claims();

    // Make the same land again, now while the file is in use.
    reload_without_claims();
    for (const auto& at : unlucky) { overmaps().get(at); }
    REQUIRE(claims() == before);
    {
        auto* other = static_cast<sqlite3*>(nullptr);
        const auto path = place.info.folder_path() + "/" + base64_encode(save_id) + ".sqlite3";
        const auto opened = sqlite3_open(path.c_str(), &other);
        const auto close = on_out_of_scope([&] { sqlite3_close(other); });
        REQUIRE(opened == SQLITE_OK);
        REQUIRE(
            sqlite3_exec(other, "PRAGMA locking_mode = EXCLUSIVE; BEGIN EXCLUSIVE", nullptr,
                         nullptr, nullptr)
            == SQLITE_OK);
        const auto told = capture_debugmsg_during([&] { overmaps().get(*found); });
        CAPTURE(told);
        REQUIRE(overmaps().get(*found).failed_to_load());
        REQUIRE(sqlite3_exec(other, "ROLLBACK", nullptr, nullptr, nullptr) == SQLITE_OK);
    }
    CHECK(claims() == before);
    REQUIRE(g->save(false));

    reload();
    CHECK_FALSE(overmaps().get(*found).failed_to_load());
    CHECK(claims() == wanted);
}

/// In a world of loose files only the view of the character is blank then. The terrain is good.
TEST_CASE("a damaged seen file does not close its overmap", "[overmap][save]") {
    clear_all_state();
    const auto place = format_world(save_format::V1);
    auto& overmaps = get_overmapbuffer(dimension_id());
    overmaps.get(point_abs_om());
    REQUIRE(g->save(false));
    const auto path =
        place.info.folder_path() + "/" + base64_encode(get_avatar().get_save_id()) + ".seen.0.0";
    REQUIRE(file_exist(path));
    REQUIRE(write_to_file(path, [](std::ostream& out) {
        out << "# version 33\n{\"visible\":[5]}";
    }));
    forget_overmaps();

    const auto told = capture_debugmsg_during([&] { overmaps.get(point_abs_om()); });

    CAPTURE(told);
    CHECK_FALSE(overmaps.get(point_abs_om()).failed_to_load());
}

/// Nothing that comes onto such an overmap is saved. A unique special placed there counted as
/// placed in the save, and the world had it nowhere.
TEST_CASE("no special is placed on an unreadable overmap", "[overmap][save]") {
    clear_all_state();
    const auto neighbour = unreadable_neighbour();
    auto& overmaps = unreadable_neighbour::overmaps();
    const auto special = overmap_special_id("LMOE Shelter Safe");
    // The start overmap can have it already.
    overmaps.release_unique_specials({special});
    const auto in = [](const point_abs_om& om) {
        return project_combine(om, tripoint_om_omt(90, 90, 0));
    };

    CHECK_FALSE(overmaps.place_special_at(
        {.special = special, .places = {in(unreadable_neighbour::west)}}));
    CHECK_FALSE(overmaps.contains_unique_special(special));

    // A crater can be on any field, and an overmap that failed to load is all field.
    const auto crater = overmap_special_id("Crater");
    const auto near = [&](const point_abs_om& om) {
        // The search leaves out the center itself.
        for (const auto& p : tripoint_range<
                 tripoint_abs_omt>(in(om)-point_rel_omt(5, 5), in(om) + point_rel_omt(5, 5))) {
            overmaps.ter_set(p, oter_id("field"));
        }
        return overmaps.place_special_near({.center = in(om), .max_radius = 10, .special = crater});
    };
    CHECK_FALSE(near(unreadable_neighbour::west));
    CHECK(near(unreadable_neighbour::home));

    CHECK(overmaps.place_special_at(
        {.special = special, .places = {in(unreadable_neighbour::home)}}));
    CHECK(overmaps.contains_unique_special(special));
}

/// The save would keep the mission and not the place that it made.
TEST_CASE("no mission makes its place on an unreadable overmap", "[overmap][mission][save]") {
    clear_all_state();
    const auto neighbour = unreadable_neighbour();
    auto& overmaps = unreadable_neighbour::overmaps();
    auto& you = get_avatar();
    const auto restore = on_out_of_scope([&, start = you.abs_pos()] { you.setpos(start); });
    // No type has the name of a turned tile, so the search finds none and always makes one.
    const auto made = oter_id("omt_ore_vein_gold_north");
    const auto place_near = [&](const point_abs_om& om) {
        const auto center = project_combine(om, tripoint_om_omt(90, 90, 0));
        overmaps.ter_set(center, oter_id("field"));
        you.setpos(project_to<coords::ms>(center));
        return mission_util::get_om_terrain_pos({
            .overmap_terrain = made.id().str(),
            .offset = std::nullopt,
            .replaceable_overmap_terrain = "field",
            .search_range = 5,
        });
    };

    const auto told = capture_debugmsg_during([&] {
        const auto at = place_near(unreadable_neighbour::west);
        CHECK(overmaps.ter(at) != made);
    });
    CHECK_THAT(told, Catch::Matchers::Contains("Unable to find and assign mission target"));

    CHECK(overmaps.ter(place_near(unreadable_neighbour::home)) == made);
}

/// Change the good file, and break it at its end. All of its terrain and cities are read then.
auto break_at_end(
    unreadable_neighbour& neighbour, const std::function<void(overmapbuffer&)>& change) -> void {
    neighbour.repair();
    change(unreadable_neighbour::overmaps());
    REQUIRE(g->save(false));
    neighbour.read_good();
    unreadable_neighbour::write(cut(neighbour.good));
    unreadable_neighbour::reload();
}

/// The terrain that was read before the fault looked like land for a mission. Nobody can say
/// whether the rest of such a place is there, and no save keeps what the mission puts on it.
TEST_CASE("no mission finds its place on a half-read overmap", "[overmap][mission][save]") {
    clear_all_state();
    auto neighbour = unreadable_neighbour();
    const auto middle = tripoint_om_omt(90, 90, 0);
    const auto west = project_combine(unreadable_neighbour::west, middle);
    const auto home = project_combine(unreadable_neighbour::home, middle);
    const auto wanted = oter_id("omt_ore_vein_gold_north");
    break_at_end(neighbour, [&](overmapbuffer& overmaps) {
        overmaps.ter_set(west, wanted);
        overmaps.ter_set(home, wanted);
        overmaps.get(unreadable_neighbour::west).cities.emplace_back(middle.xy(), 4);
    });
    auto& overmaps = unreadable_neighbour::overmaps();
    REQUIRE(overmaps.ter(west) == wanted);

    SECTION("by a search") {
        const auto finds = [&](const tripoint_abs_omt& at) {
            auto params = omt_find_params{};
            params.types.emplace_back(wanted.id().str(), ot_match_type::exact);
            params.search_range = {0, 5};
            const auto found = overmaps.find_closest(at, params) == at;
            for (const auto on_this_thread : {true, false}) {
                CAPTURE(on_this_thread);
                params.force_sync = on_this_thread;
                CHECK(overmaps.find_all(at, params).size() == (found ? 1 : 0));
            }
            return found;
        };
        CHECK_FALSE(finds(west));
        CHECK(finds(home));
    }
    // Only the other overmap has the place, and the target was at 0, 0, 0 then.
    SECTION("at random") {
        auto job = mission();
        const auto target = mission_util::
            target_om_ter_random(wanted->get_type_id().str(), -1, &job, false, 200, west);
        CHECK(target == get_avatar().abs_omt_pos());
        CHECK_FALSE(job.has_target());
    }
    SECTION("in a city") {
        const auto city = overmaps.closest_city(project_to<coords::sm>(west));
        CHECK(
            (!city || project_to<coords::om>(city.abs_sm_pos.xy()) != unreadable_neighbour::west));
    }
}

TEST_CASE("no mission goes over the border of a half-read overmap", "[overmap][mission][save]") {
    clear_all_state();
    auto neighbour = unreadable_neighbour();
    const auto edge = project_combine(unreadable_neighbour::home, tripoint_om_omt(1, 90, 0));
    const auto house = oter_id("house_01_north");
    const auto wanted = oter_id("omt_ore_vein_gold_north");
    REQUIRE(house.is_valid());
    break_at_end(neighbour, [&](overmapbuffer& overmaps) {
        for (const auto& p : points_in_radius(edge, 4)) {
            const auto is_west = project_to<coords::om>(p.xy()) == unreadable_neighbour::west;
            overmaps.ter_set(p, is_west ? house : oter_id("field"));
        }
        overmaps.ter_set(edge, wanted);
        auto& cities = overmaps.get(unreadable_neighbour::home).cities;
        cities.clear();
        cities.emplace_back(point_om_omt(1, 90), 4);
    });
    auto& overmaps = unreadable_neighbour::overmaps();
    REQUIRE(overmaps.ter(edge + point_rel_omt(-3, 0)) == house);
    auto& you = get_avatar();
    const auto restore = on_out_of_scope([&, start = you.abs_pos()] { you.setpos(start); });
    you.setpos(project_to<coords::ms>(edge));

    // The middle of the city stands for a city without a house.
    CHECK(mission_util::random_house_in_closest_city(overmaps) == edge);

    const auto target_beside = [&](const int x) {
        auto job = mission();
        auto params = mission_target_params{};
        params.overmap_terrain = wanted->get_type_id().str();
        params.offset = tripoint_rel_omt(x, 0, 0);
        params.create_if_necessary = false;
        params.search_range = 5;
        params.mission_pointer = &job;
        return mission_util::assign_mission_target(params);
    };
    CHECK_FALSE(target_beside(-3));
    CHECK(target_beside(3) == edge + point_rel_omt(3, 0));
}
