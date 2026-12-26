#include "avatar.h"
#include "cata_utility.h"
#include "catacharset.h"
#include "catch/catch.hpp"
#include "client_screen_support.h"
#include "coordinates.h"
#include "debug.h"
#include "filesystem.h"
#include "fresh_world.h"
#include "game.h"
#include "game/map_constants.h"
#include "json.h"
#include "map/map.h"
#include "mongroup.h"
#include "npc.h"
#include "output.h"
#include "overmap/discovery.h"
#include "overmap/overmap.h"
#include "overmap/overmap_notes.h"
#include "overmap/overmapbuffer.h"
#include "overmap/overmapbuffer_registry.h"
#include "overmap/packed_masks.h"
#include "player_helpers.h"
#include "state_helpers.h"
#include "thread_pool.h"
#include "type_id.h"
#include "world.h"
#include "world_news.h"
#include "worldfactory.h"

#include <algorithm>
#include <array>
#include <functional>
#include <future>
#include <iterator>
#include <map>
#include <memory>
#include <nlohmann/json.hpp>
#include <optional>
#include <ranges>
#include <sqlite3.h>
#include <sstream>
#include <string>
#include <vector>

namespace {

/// A dimension of this test alone, gone with its overmaps and notes at the end. The server keeps
/// notes that are not saved while the world is open, so a shared one would pass them on.
struct own_dimension {
    explicit own_dimension(const std::string& name): id("notes_" + name + get_pid_string()) {}
    own_dimension(const own_dimension&) = delete;
    auto operator=(const own_dimension&) -> own_dimension& = delete;
    ~own_dimension() {
        unload_overmapbuffer_dimension(id);
        g->get_active_world()->delete_dimension_data(id.str());
    }
    auto buffer() const -> overmapbuffer& { return get_overmapbuffer(id); }
    /// Put the overmap of `at` in the save.
    auto save(const tripoint_abs_omt& at) const -> void {
        g->get_active_world()->start_save_tx();
        buffer().get_om_global(at).om->save(id);
        g->get_active_world()->commit_save_tx();
    }
    /// Drop the overmaps from memory, as travel to another dimension does.
    auto forget() const -> void { unload_overmapbuffer_dimension(id); }
    /// Forget, then open the overmap of `at` as the game does when it needs its terrain. A
    /// question about a note does not make an overmap that was never saved.
    auto reopen(const tripoint_abs_omt& at) const -> void {
        forget();
        buffer().get_om_global(at);
    }

    dimension_id id;
};

constexpr auto first = tripoint_abs_omt(10, 20, 0);
constexpr auto second = tripoint_abs_omt(12, 20, 0);

/// The monster groups that `om` saves, each with its place in the world and everything else it has.
auto groups_held_by(const overmap& om) -> std::vector<std::string> {
    auto text = std::stringstream();
    om.serialize(text);
    auto version = std::string();
    std::getline(text, version);
    auto found = std::vector<std::string>();
    auto in = JsonIn(text);
    in.start_object();
    while (!in.end_object()) {
        if (in.get_member_name() != "monster_groups") {
            in.skip_value();
            continue;
        }
        in.start_array();
        while (!in.end_array()) {
            in.start_array();
            auto group = mongroup();
            group.deserialize(in);
            in.start_array();
            while (!in.end_array()) {
                group.abs_pos.deserialize(in);
                found.push_back(serialize(group));
            }
            in.end_array();
        }
    }
    return found;
}

/// Put terrain that does not load where the overmap of `at` is saved, and open it.
auto open_broken(const dimension_id& dimension, const tripoint_abs_omt& at) -> void {
    auto* const world = g->get_active_world();
    world->start_save_tx();
    world->write_overmap(dimension.str(), project_to<coords::om>(at.xy()), [](std::ostream& out) {
        out << "not an overmap";
    });
    world->commit_save_tx();
    const auto opening = capture_debugmsg_during([&] {
        get_overmapbuffer(dimension).get_om_global(at);
    });
    CHECK_THAT(opening, Catch::Matchers::Contains("failed to load"));
}

/// Save as travel does, when `travelling`, and otherwise as the save command does.
auto save_game(bool travelling, const dimension_id& pocket) -> bool {
    if (!travelling) { return g->save(false); }
    auto data = pocket_dimension_data{};
    const auto target = get_avatar().abs_omt_pos();
    data.entry_point = project_combine(target, point_omt_ms(SEEX, SEEY));
    data.bounds = dimension_bounds{
        .min_bound = project_to<coords::sm>(target),
        .max_bound = project_to<coords::sm>(target) + point_rel_sm::south_east(),
        .boundary_terrain = ter_str_id("t_pd_border"),
        .boundary_overmap_terrain = oter_str_id("pd_border"),
    };
    return g->travel_to_dimension(
        pocket, world_type_id("pocket_dimension"), data,
        project_to<coords::sm>(data.entry_point)
            - tripoint_rel_sm(g_half_mapsize, g_half_mapsize, 0));
}

constexpr auto beside = tripoint_abs_omt(OMAPX + 10, 20, 0);

} // namespace

/// A saved overmap that is not open must open for a question or a deletion, in every dimension.
/// The game looked for it in the dimension of the player and answered that there is no note.
TEST_CASE("a saved overmap of another dimension opens for its notes", "[overmap][notes]") {
    clear_all_state();
    const auto dim = own_dimension("closed");
    dim.buffer().add_note(first, "cache");
    dim.save(first);

    dim.forget();
    CHECK(dim.buffer().note(first) == "cache");
    dim.forget();
    dim.buffer().delete_note(first);
    CHECK_FALSE(dim.buffer().has_note(first));
}

/// Each square has its own note, also with the same text. The server applies the deletion, so it
/// must still hold after the game forgot the overmap and asks the server again.
TEST_CASE("deleting one of two equal notes keeps the other", "[overmap][notes]") {
    clear_all_state();
    const auto dim = own_dimension("equal");
    dim.buffer().add_note(first, "same");
    dim.buffer().add_note(second, "same");

    dim.buffer().delete_note(first);

    CHECK_FALSE(dim.buffer().has_note(first));
    CHECK(dim.buffer().note(second) == "same");
    dim.reopen(first);
    CHECK_FALSE(dim.buffer().has_note(first));
    CHECK(dim.buffer().note(second) == "same");
}

/// The server takes no change while a save is open. The player is told, and the copy that the
/// game shows stays as it was. The screen guard makes the message wait for an answer, as in play.
TEST_CASE("a refused note change is shown and changes nothing", "[overmap][notes]") {
    using namespace client_screen_test;
    clear_all_state();
    const auto dim = own_dimension("refused");
    dim.buffer().add_note(first, "kept");

    auto shown = std::string{};
    {
        const auto screen = screen_guard{};
        g->get_active_world()->start_save_tx();
        const auto end_save = on_out_of_scope([] { g->get_active_world()->rollback_save_tx(); });
        open_stack(
            [&] {
                const auto person = overmap_notes::person_request{};
                dim.buffer().add_note(first, "lost");
            },
            [&](const snapshot_t&, const screen_view&) {
                shown = top_json().dump();
                return input_event(KEY_ESCAPE, input_event_t::keyboard);
            });
    }

    CHECK_THAT(shown, Catch::Matchers::Contains("The note was not changed"));
    CHECK(dim.buffer().note(first) == "kept");
}

/// Map generation can set notes from the thread pool. Every answer replaces the whole level, so
/// an older one that arrived late would drop a note of another thread.
TEST_CASE("notes set from worker threads all reach the copy", "[overmap][notes]") {
    clear_all_state();
    const auto dim = own_dimension("workers");
    auto& buffer = dim.buffer();
    buffer.get_om_global(first);

    auto done = std::vector<std::future<void>>{};
    for (const auto x : std::views::iota(0, 32)) {
        done.push_back(get_thread_pool().submit_returning([&buffer, x] {
            buffer.add_note(first + point(x, 0), std::to_string(x));
        }));
    }
    for (auto& one : done) { one.get(); }

    CHECK(buffer.get_all_notes(0).size() == 32);
    for (const auto x : std::views::iota(0, 32)) {
        CHECK(buffer.note(first + point(x, 0)) == std::to_string(x));
    }
}

/// Notes belong to the character, not to the body that the player controls. Another character of
/// the world sees none, and the first one gets its unsaved notes back.
TEST_CASE("notes stay with the character", "[overmap][notes]") {
    clear_all_state();
    const auto dim = own_dimension("character");
    auto& you = get_avatar();
    const auto name = you.get_save_id();
    const auto restore = on_out_of_scope([&] { you.set_save_id(name); });
    dim.buffer().add_note(first, "my own note");

    SECTION("another body") {
        auto& follower = spawn_npc(you.bub_pos() + point_south, "test_talker");
        follower.set_fac(faction_id("your_followers"));
        follower.set_attitude(NPCATT_FOLLOW);
        const auto guard = control_npc_guard(follower);
        you.control_npc(follower);

        CHECK(you.get_save_id() == name);
        dim.reopen(first);
        CHECK(dim.buffer().note(first) == "my own note");
    }
    SECTION("another character") {
        you.set_save_id("other");
        dim.reopen(first);
        CHECK_FALSE(dim.buffer().has_note(first));
        dim.buffer().add_note(first, "theirs");

        you.set_save_id(name);
        dim.reopen(first);
        CHECK(dim.buffer().note(first) == "my own note");
    }
}

/// Travel and a reroll of the start forget overmaps that were never saved. The server refuses a
/// save without the seen document of a changed overmap, so the game has to open it again.
TEST_CASE("a note on a forgotten overmap does not block the save", "[overmap][notes][save]") {
    clear_all_state();
    const auto dim = own_dimension("forgotten");
    dim.buffer().add_note(first, "cache");
    dim.forget();

    auto saved = false;
    const auto errors = capture_debugmsg_during([&] { saved = g->save(false); });

    CHECK(errors == "");
    REQUIRE(saved);
    dim.forget();
    CHECK(dim.buffer().note(first) == "cache");
}

/// Another character of the world finds the overmap saved, but has no seen document for it, and
/// the server cannot make one. The game skipped the overmap, and the whole save was refused.
TEST_CASE(
    "a second character's note on a saved overmap does not block the save",
    "[overmap][notes][save]") {
    clear_all_state();
    const auto old_id = get_avatar().get_save_id();
    const auto restore = on_out_of_scope([&] { get_avatar().set_save_id(old_id); });
    const auto dim = own_dimension("second");
    dim.buffer().add_note(first, "cache");
    dim.save(first);

    get_avatar().set_save_id("notes_second" + get_pid_string());
    dim.buffer().add_note(second, "theirs");
    dim.forget();

    REQUIRE(g->save(false));
    dim.forget();
    CHECK(dim.buffer().note(second) == "theirs");
    CHECK_FALSE(dim.buffer().has_note(first));
}

/// An overmap that did not load is never saved. The server only checks that its file exists, so it
/// took a note on it, and then refused every save of a character without a seen document.
TEST_CASE("a note on an overmap that did not load is refused", "[overmap][notes][save]") {
    using namespace client_screen_test;
    clear_all_state();
    const auto dim = own_dimension("broken");
    open_broken(dim.id, first);

    auto shown = std::string{};
    auto saved = false;
    {
        const auto screen = screen_guard{};
        open_stack(
            [&] {
                const auto person = overmap_notes::person_request{};
                dim.buffer().add_note(first, "lost");
                saved = g->save(false);
            },
            [&](const snapshot_t&, const screen_view&) {
                shown += top_json().dump();
                return input_event(KEY_ESCAPE, input_event_t::keyboard);
            });
    }

    CHECK_THAT(shown, Catch::Matchers::Contains("The note was not changed"));
    CHECK_FALSE(dim.buffer().has_note(first));
    CHECK(saved);
}

/// The game makes notes by itself, of ore for one up to many times in one walk. A message for each
/// refused one would wait for a key every time.
TEST_CASE(
    "automatic notes on an overmap that did not load wait for no key", "[overmap][notes][save]") {
    using namespace client_screen_test;
    clear_all_state();
    const auto dim = own_dimension("automatic");
    open_broken(dim.id, first);

    auto waits = 0;
    auto saved = false;
    {
        const auto screen = screen_guard{};
        open_stack(
            [&] {
                for (const auto x : std::views::iota(0, 3)) {
                    dim.buffer().add_note(first + point(x, 0), "Signs of iron ore nearby.");
                }
                saved = g->save(false);
            },
            [&](const snapshot_t&, const screen_view&) {
                ++waits;
                return input_event(KEY_ESCAPE, input_event_t::keyboard);
            });
    }

    CHECK(waits == 0);
    CHECK_FALSE(dim.buffer().has_note(first));
    CHECK(saved);
}

/// The server lists the notes it has of an overmap that did not load, so a client can ask to delete
/// or mark one. The answer gives the real reason, not that there is no note.
TEST_CASE("a client's note change on a broken overmap says why", "[overmap][notes]") {
    clear_all_state();
    // Far from where other tests play, because the overworld keeps the broken file.
    constexpr auto at = tripoint_abs_omt(61 * OMAPX + 10, 20, 0);
    open_broken(g->get_current_dimension_id(), at);

    const auto changes = std::vector<nlohmann::json>{
        {{"set", "C:cache"}}, "delete", {{"danger", {{"on", true}, {"radius", 2}}}}};
    for (const auto& change : changes) {
        CAPTURE(change.dump());
        const auto refusal =
            overmap_notes::apply({.dimension = {}, .at = at, .change = change}).value_or("");
        CHECK_THAT(refusal, Catch::Matchers::Contains("could not be loaded"));
    }
}

/// The save only asks whether the character has a seen document. Reading a damaged one there
/// reported it in the middle of the save.
TEST_CASE("the save does not read a seen document to find it", "[overmap][notes][save]") {
    clear_all_state();
    const auto dim = own_dimension("damaged");
    auto* const world = g->get_active_world();
    dim.buffer().add_note(first, "cache");
    dim.save(first);
    dim.buffer().add_note(second, "not saved");

    const auto path =
        world->info->folder_path() + "/" + base64_encode(get_avatar().get_save_id()) + ".sqlite3";
    auto* database = static_cast<sqlite3*>(nullptr);
    const auto close = on_out_of_scope([&] { sqlite3_close(database); });
    REQUIRE(sqlite3_open(path.c_str(), &database) == SQLITE_OK);
    const auto damage =
        "UPDATE files SET data = x'789c0bad' WHERE path LIKE '%" + dim.id.str() + "%'";
    REQUIRE(sqlite3_exec(database, damage.c_str(), nullptr, nullptr, nullptr) == SQLITE_OK);
    REQUIRE(sqlite3_changes(database) == 1);

    world->start_save_tx();
    const auto end_save = on_out_of_scope([&] { world->rollback_save_tx(); });
    CHECK(capture_debugmsg_during([] { overmap_notes::write_unsaved(); }) == "");
}

/// The server cannot read these notes, seen squares or path marks. Their overmap is then never
/// saved, or the server would refuse the whole save, and a blank map would replace what the player
/// saw.
TEST_CASE("unreadable notes do not block the save", "[overmap][notes][save]") {
    const auto member =
        GENERATE(as<std::string>(), R"("notes":[5])", R"("visible":[[[true,32400]]])",
                 R"("path":[[[true,32400]]])");
    CAPTURE(member);
    clear_all_state();
    const auto source = own_dimension("readable");
    const auto dim = own_dimension("unreadable");
    auto* const world = g->get_active_world();
    source.buffer().get_om_global(first);
    source.save(first);
    const auto pos = project_to<coords::om>(first.xy());
    const auto text_of = [](std::istream& in) {
        return std::string(std::istreambuf_iterator<char>(in), {});
    };
    auto land = std::string{};
    REQUIRE(world->read_overmap(source.id.str(), pos, [&](std::istream& in) {
        land = text_of(in);
    }));
    const auto broken = "# version 33\n{" + member + "}";
    world->start_save_tx();
    world->write_overmap(dim.id.str(), pos, [&](std::ostream& out) { out << land; });
    world->write_overmap_player_visibility(dim.id.str(), pos, [&](std::ostream& out) {
        out << broken;
    });
    world->commit_save_tx();

    const auto opening = capture_debugmsg_during([&] { dim.buffer().get_om_global(first); });
    CHECK_THAT(opening, Catch::Matchers::Contains("failed to load"));
    dim.buffer().add_note(first, "lost");
    CHECK_FALSE(dim.buffer().has_note(first));
    CHECK(g->save(false));

    auto after = std::string{};
    REQUIRE(world->read_overmap_player_visibility(dim.id.str(), pos, [&](std::istream& in) {
        after = text_of(in);
    }));
    CHECK(after == broken);
}

/// The debug menu can give a character the save name of another. The server then drops what it
/// holds of the other one, and the overmaps in memory must not show it either.
TEST_CASE("a renamed character does not show the other one's notes", "[overmap][notes][save]") {
    clear_all_state();
    const auto old_id = get_avatar().get_save_id();
    const auto restore = on_out_of_scope([&] { get_avatar().set_save_id(old_id); });
    const auto theirs = "notes_theirs" + get_pid_string();
    const auto mine = "notes_mine" + get_pid_string();
    const auto dim = own_dimension("renamed");
    constexpr auto third = tripoint_abs_omt(14, 20, 0);

    switch_character(theirs);
    dim.buffer().add_note(second, "saved by the other");
    dim.save(second);
    dim.buffer().add_note(third, "not saved by the other");
    dim.forget();

    get_avatar().set_save_id(mine);
    dim.buffer().add_note(first, "cache");
    dim.save(first);
    REQUIRE(g->get_active_world()->rename_player(mine, theirs));
    get_avatar().set_save_id(theirs);

    CHECK(dim.buffer().note(first) == "cache");
    CHECK_FALSE(dim.buffer().has_note(second));
    CHECK_FALSE(dim.buffer().has_note(third));
    dim.forget();
    CHECK(dim.buffer().note(first) == "cache");
    CHECK_FALSE(dim.buffer().has_note(second));
    CHECK_FALSE(dim.buffer().has_note(third));
}

/// The save writes a seen document for a character who has none. Loading the overmap for it moved
/// the groups and NPCs over its border into the neighbour, which was not written with it.
TEST_CASE("a second character's note moves nothing over a border", "[overmap][notes][save]") {
    const auto in_main = GENERATE(false, true);
    const auto travelling = GENERATE(false, true);
    CAPTURE(in_main, travelling);
    const auto place = format_world(save_format::V2_COMPRESSED_SQLITE3);
    auto& you = get_avatar();
    const auto old_id = you.get_save_id();
    const auto origin = player_reality_bubble_origin();
    const auto pocket = dimension_id("notes_travel_" + get_pid_string());
    const auto other = own_dimension("groups");
    // A fresh world, so the main dimension is as unused as the other one.
    const auto dim = in_main ? dimension_id() : other.id;
    const auto buffer = [&]() -> overmapbuffer& { return get_overmapbuffer(dim); };
    const auto save = [&](const tripoint_abs_omt& at) {
        g->get_active_world()->start_save_tx();
        buffer().get_om_global(at).om->save(dim);
        g->get_active_world()->commit_save_tx();
    };
    const auto forget = [&] { unload_overmapbuffer_dimension(dim); };
    const auto cleanup = on_out_of_scope([&] {
        // The way home saves what this character found in the pocket, so nobody else can take it.
        if (travelling) {
            CHECK(g->travel_to_dimension(dimension_id(), world_type_id(), std::nullopt, origin));
            g->delete_dimension(pocket);
        }
        switch_character(old_id);
    });

    // Two groups and an NPC of the first overmap stand over its border before the neighbour exists.
    auto* const om = buffer().get_om_global(first).om;
    for (const auto population : {4321, 4322}) {
        auto* const group = buffer().create_horde(
            mongroup(mongroup_id("GROUP_ZOMBIE"), project_to<coords::sm>(first), 1, population));
        group->abs_pos = project_to<coords::sm>(beside);
        if (population == 4322) { group->horde_behaviour = "nemesis"; }
    }
    const auto who = make_shared_fast<npc>();
    who->randomize();
    who->setID(g->assign_npc_id(), true);
    const auto at = project_remain<coords::sm>(project_to<coords::ms>(beside));
    who->spawn_at_precise(at.quotient, at.remainder_tripoint);
    om->insert_npc(who);
    buffer().add_note(first, "cache");
    save(first);
    buffer().get_om_global(beside);
    save(beside);
    forget();

    you.set_save_id("notes_groups" + get_pid_string());
    buffer().add_note(second, "theirs");
    forget();
    REQUIRE(save_game(travelling, pocket));
    // Neither was loaded for the seen document.
    CHECK(buffer().is_unloaded_save(project_to<coords::om>(first.xy())));
    CHECK(buffer().is_unloaded_save(project_to<coords::om>(beside.xy())));

    // The neighbour alone first, then both: nothing is there twice, and then each is there once.
    forget();
    const auto there = [&] {
        auto* const neighbour = buffer().get_om_global(beside).om;
        const auto groups = buffer().groups_at(project_to<coords::sm>(beside));
        auto count = std::vector<int>{};
        for (const auto population : {4321U, 4322U}) {
            count.push_back(
                static_cast<int>(std::ranges::count(groups, population, [](const mongroup* one) {
                    return one->population;
                })));
        }
        count.push_back(static_cast<int>(
            std::ranges::count(neighbour->get_npcs(), who->getID(), [](const auto& one) {
                return one->getID();
            })));
        return count;
    };
    for (const auto count : there()) { CHECK(count <= 1); }
    auto* const again = buffer().get_om_global(first).om;
    CHECK(there() == std::vector<int>{1, 1, 1});
    CHECK(again->get_npcs().empty());
    CHECK(buffer().note(second) == "theirs");
}

/// An overmap that the world has not got is written whole, and loading it can change its
/// neighbours. Writing it alone would leave them as they were.
TEST_CASE(
    "a note on an overmap that was never saved writes its neighbours too",
    "[overmap][notes][save]") {
    const auto travelling = GENERATE(false, true);
    CAPTURE(travelling);
    const auto place = format_world(save_format::V2_COMPRESSED_SQLITE3);
    const auto origin = player_reality_bubble_origin();
    const auto pocket = dimension_id("notes_travel_" + get_pid_string());
    auto dim = std::optional<own_dimension>();
    const auto cleanup = on_out_of_scope([&] {
        if (travelling) {
            g->travel_to_dimension(dimension_id(), world_type_id(), std::nullopt, origin);
            g->delete_dimension(pocket);
        }
    });
    constexpr auto sides = std::array{point_north, point_east, point_south, point_west};
    /// How many monster groups stand on the overmaps beside `pos`.
    const auto groups_beside = [&](const point_abs_om& pos) {
        auto count = size_t{0};
        for (const auto offset : sides) {
            const auto base = project_to<coords::sm>(tripoint_abs_om(pos + offset, 0));
            for (auto x = 0; x < OMAPX * 2; ++x) {
                for (auto y = 0; y < OMAPY * 2; ++y) {
                    count += dim->buffer().groups_at(base + point(x, y)).size();
                }
            }
        }
        return count;
    };
    /// Every group that the overmap at `pos` and the ones beside it hold, sorted. This has also the
    /// groups that wait to go over a border, which `groups_at` does not show: a load can hand them
    /// on.
    const auto held_around = [&](const point_abs_om& pos) {
        auto held = std::vector<std::string>();
        const auto add = [&](const point_abs_om& om) {
            for (auto& group : groups_held_by(dim->buffer().get(om))) {
                held.push_back(std::move(group));
            }
        };
        add(pos);
        for (const auto side : sides) { add(pos + side); }
        std::ranges::sort(held);
        return held;
    };
    const auto corner = [](const point_abs_om& pos) {
        return tripoint_abs_omt(project_combine(pos, point_om_omt(10, 20)), 0);
    };
    // Making an overmap moves the groups that it puts over a border into the saved neighbours. Not
    // every overmap puts one there, so try some. The neighbours go into the world first, because no
    // overmap can be saved alone once a note waits. Each try has a dimension of its own for that.
    constexpr auto middle = point_abs_om();
    auto found = false;
    for (auto i = 0; i < 8 && !found; ++i) {
        dim.reset();
        dim.emplace("unsaved" + std::to_string(i) + "_");
        for (const auto side : sides) {
            const auto at = corner(middle + side);
            dim->buffer().get_om_global(at);
            dim->save(at);
        }
        const auto before = groups_beside(middle);
        dim->buffer().add_note(corner(middle), "cache");
        const auto after = groups_beside(middle);
        cata_printf("monster groups around, try %d: %zu, then %zu\n", i, before, after);
        found = after > before;
    }
    REQUIRE(found);
    const auto before = held_around(middle);

    REQUIRE(save_game(travelling, pocket));

    dim->forget();
    for (const auto side : sides) { dim->buffer().get_om_global(corner(middle + side)); }
    dim->buffer().get_om_global(corner(middle));
    const auto after = held_around(middle);
    auto lost = std::vector<std::string>();
    std::ranges::set_difference(before, after, std::back_inserter(lost));
    auto twice = std::vector<std::string>();
    std::ranges::set_difference(after, before, std::back_inserter(twice));
    CHECK(lost == std::vector<std::string>());
    CHECK(twice == std::vector<std::string>());
}

/// B writes a note on a loaded overmap that A saved, and its file is damaged. When it leaves memory
/// before B saves, it cannot be opened again: the save must not need that, and leaves the file and
/// the seen document of A alone. When it stays loaded, the save writes it whole.
TEST_CASE(
    "an overmap that cannot be opened again does not block the save", "[overmap][notes][save]") {
    const auto dropped = GENERATE(true, false);
    CAPTURE(dropped);
    clear_all_state();
    const auto old_id = get_avatar().get_save_id();
    const auto restore = on_out_of_scope([&] {
        get_avatar().set_save_id(old_id);
        forget_overmaps();
    });
    const auto dim = own_dimension("lost");
    dim.buffer().add_note(first, "cache");
    dim.save(first);
    auto* const world = g->get_active_world();
    const auto pos = project_to<coords::om>(first.xy());
    const auto contents = [](std::string& into) {
        return [&into](std::istream& in) { into.assign(std::istreambuf_iterator<char>(in), {}); };
    };
    auto first_seen = std::string{};
    world->read_overmap_player_visibility(dim.id.str(), pos, contents(first_seen));
    REQUIRE_THAT(first_seen, Catch::Matchers::Contains("cache"));

    // Damaged while it is still in memory. No save can follow B's note before the file is bad,
    // because the server would check that note first.
    world->start_save_tx();
    world->write_overmap(dim.id.str(), pos, [](std::ostream& out) { out << "not an overmap"; });
    world->commit_save_tx();
    const auto second_id = "notes_lost" + get_pid_string();
    get_avatar().set_save_id(second_id);
    dim.buffer().add_note(second, "theirs");
    dim.buffer().set_seen(second, true);
    if (dropped) { dim.forget(); }

    auto saved = false;
    const auto errors = capture_debugmsg_during([&] { saved = g->save(false); });

    CAPTURE(errors);
    CHECK(saved);
    auto file = std::string{};
    world->read_overmap(dim.id.str(), pos, contents(file));
    CHECK((file == "not an overmap") == dropped);
    auto seen = std::string{};
    world->read_overmap_player_visibility(dim.id.str(), pos, contents(seen));
    CHECK_THAT(seen, Catch::Matchers::Contains("theirs"));
    CHECK_THAT(seen, !Catch::Matchers::Contains("cache"));
    // The server had what B has seen, so a dropped overmap did not take it along.
    CHECK(nlohmann::json::parse(seen.substr(seen.find('\n'))).at("visible").at(OVERMAP_DEPTH).dump()
          == "[[false,3612],[true,1],[false,28787]]");
    get_avatar().set_save_id(old_id);
    auto first_after = std::string{};
    world->read_overmap_player_visibility(dim.id.str(), pos, contents(first_after));
    CHECK(first_after == first_seen);
    // The terrain of a dropped one is still damaged.
    if (!dropped) {
        get_avatar().set_save_id(second_id);
        dim.reopen(second);
        CHECK(dim.buffer().seen(second));
        CHECK(dim.buffer().note(second) == "theirs");
    }
}

/// Travel can drop a region before saving. Reopen it from the server, then check that the mark
/// and note survive together and that a change to one leaves the other alone.
TEST_CASE("exploration marks and notes survive a region reload", "[overmap][notes][save]") {
    clear_all_state();
    const auto dim = own_dimension("marks");
    dim.buffer().get_om_global(first);
    dim.save(first);
    dim.buffer().toggle_explored(first);
    dim.buffer().add_note(first, "scout");
    dim.reopen(first);
    CHECK(dim.buffer().is_explored(first));
    CHECK_FALSE(dim.buffer().is_explored(second));
    CHECK(dim.buffer().note(first) == "scout");
    dim.save(first);
    dim.buffer().add_note(first, "return");
    dim.buffer().toggle_explored(first);
    dim.save(first);
    dim.reopen(first);
    CHECK_FALSE(dim.buffer().is_explored(first));
    CHECK(dim.buffer().note(first) == "return");
}

/// The server holds what was seen, and the game still writes its copy. Every reload after a save
/// must show the last change, and nothing of another character.
TEST_CASE("seen squares are read again after each save", "[overmap][notes][save]") {
    clear_all_state();
    const auto old_id = get_avatar().get_save_id();
    const auto restore = on_out_of_scope([&] { get_avatar().set_save_id(old_id); });
    const auto dim = own_dimension("seen");
    // Not on the diagonal, so that swapped rows and columns show.
    dim.buffer().set_seen(first, true);
    dim.save(first);
    dim.reopen(first);
    CHECK(dim.buffer().seen(first));
    CHECK_FALSE(dim.buffer().seen(second));

    dim.buffer().set_seen(first, false);
    dim.buffer().set_seen(second, true);
    dim.save(first);
    dim.reopen(first);
    CHECK_FALSE(dim.buffer().seen(first));
    CHECK(dim.buffer().seen(second));

    get_avatar().set_save_id("notes_seen" + get_pid_string());
    dim.reopen(first);
    CHECK_FALSE(dim.buffer().seen(second));
}

/// Travel can drop an overmap before a save. The land that was shown or hidden on it must be the
/// same after each reload, before the first save and after it, and must not take the note along.
TEST_CASE("discoveries survive reloads without a save", "[overmap][notes][seen][save]") {
    clear_all_state();
    const auto dim = own_dimension("unsaved_seen");
    dim.buffer().add_note(first, "cache");
    const auto check = [&](const tripoint_abs_omt& seen, const tripoint_abs_omt& hidden) {
        for (auto i = 0; i < 2; ++i) {
            dim.reopen(first);
            CHECK(dim.buffer().seen(seen));
            CHECK_FALSE(dim.buffer().seen(hidden));
            CHECK(dim.buffer().note(first) == "cache");
        }
    };
    dim.buffer().set_seen(first, true);
    check(first, second);
    dim.buffer().set_seen(second, true);
    dim.buffer().set_seen(first, false);
    check(second, first);
    dim.save(first);
    check(second, first);
    dim.buffer().set_seen(first, true);
    dim.buffer().set_seen(second, false);
    check(first, second);
    dim.save(first);
    check(first, second);
}

/// The overmap may leave memory before the save, which then has to write what was seen without it.
TEST_CASE("a discovery on a forgotten overmap is saved", "[overmap][notes][seen][save]") {
    clear_all_state();
    const auto dim = own_dimension("forgotten_seen");
    dim.buffer().set_seen(first, true);
    dim.forget();

    auto saved = false;
    const auto errors = capture_debugmsg_during([&] { saved = g->save(false); });

    CHECK(errors == "");
    REQUIRE(saved);
    dim.reopen(first);
    CHECK(dim.buffer().seen(first));
}

/// Drawing the map during a save can show new land after the overmap was written. The copy in the
/// save is old then, and must not hide the land again, neither at once nor after the next save.
TEST_CASE("a discovery during a save is kept", "[overmap][notes][seen][save]") {
    clear_all_state();
    const auto dim = own_dimension("saving_seen");
    dim.buffer().set_seen(first, true);
    auto* const world = g->get_active_world();
    world->start_save_tx();
    dim.buffer().get_om_global(first).om->save(dim.id);
    dim.buffer().set_seen(second, true);
    CHECK(dim.buffer().seen(second));
    world->commit_save_tx();

    dim.reopen(first);
    CHECK(dim.buffer().seen(first));
    CHECK(dim.buffer().seen(second));
    dim.save(first);
    dim.reopen(first);
    CHECK(dim.buffer().seen(first));
    CHECK(dim.buffer().seen(second));
}

/// The save name can change while overmaps are in memory. The first discovery of the new character
/// must be recorded, and must not bring along what the other one saw.
TEST_CASE("a discovery belongs to the character of now", "[overmap][notes][seen]") {
    clear_all_state();
    auto& you = get_avatar();
    const auto name = you.get_save_id();
    const auto restore = on_out_of_scope([&] { you.set_save_id(name); });
    const auto dim = own_dimension("owner_seen");
    dim.buffer().set_seen(first, true);

    you.set_save_id("notes_owner" + get_pid_string());
    CHECK(dim.buffer().reveal(second, 0));
    for (auto i = 0; i < 2; ++i) {
        CHECK_FALSE(dim.buffer().seen(first));
        CHECK(dim.buffer().seen(second));
        dim.reopen(first);
    }

    you.set_save_id(name);
    CHECK(dim.buffer().reveal(first, 1));
    CHECK_FALSE(dim.buffer().seen(second));
    dim.reopen(first);
    CHECK(dim.buffer().seen(first));
    CHECK_FALSE(dim.buffer().seen(second));
}

/// An area can reach over a border, and only its new squares count. Reveals the same area twice,
/// and then with a filter that takes nothing.
TEST_CASE("an area is revealed over a border", "[overmap][notes][seen]") {
    clear_all_state();
    const auto dim = own_dimension("border_seen");
    constexpr auto corner = tripoint_abs_omt(OMAPX, 20, 0);
    const auto west = corner + point_west;
    const auto nothing = [](const oter_id&) { return false; };
    CHECK_FALSE(dim.buffer().reveal(corner, 1, nothing));
    CHECK_FALSE(dim.buffer().seen(corner));
    CHECK(dim.buffer().reveal(corner, 1));
    CHECK_FALSE(dim.buffer().reveal(corner, 1));
    dim.forget();
    for (const auto& at : {corner, west}) {
        CAPTURE(at);
        dim.buffer().get_om_global(at);
        CHECK(dim.buffer().seen(at));
    }
    CHECK_FALSE(dim.buffer().seen(west + point_west));
}

/// The server takes 32768 runs at most in one request. Every other square of three levels makes
/// 48600, so the change needs two, and every square must arrive.
TEST_CASE("a discovery of very many runs goes in parts", "[overmap][notes][seen]") {
    clear_all_state();
    const auto dim = own_dimension("many_seen");
    const auto each = [](const std::function<void(const tripoint_abs_omt&)>& act) {
        for (const auto z : {-1, 0, 1}) {
            for (const auto x : std::views::iota(0, OMAPX)) {
                for (const auto y : std::views::iota(0, OMAPY)) { act(tripoint_abs_omt(x, y, z)); }
            }
        }
    };
    auto found = overmap_notes::discovery(dim.buffer());
    each([&](const tripoint_abs_omt& at) {
        if (at.x() % 2 == 0) { found.mark(at, true); }
    });
    const auto result = found.commit();
    CHECK_FALSE(result.refused);
    CHECK(result.count == 3 * OMAPX * OMAPY / 2);

    dim.reopen(first);
    auto wrong = 0;
    each([&](const tripoint_abs_omt& at) {
        wrong += dim.buffer().seen(at) != (at.x() % 2 == 0) ? 1 : 0;
    });
    CHECK(wrong == 0);
}

/// An overmap that did not load is never saved, so nothing on it may look seen. A walk over it
/// makes a discovery in each step, and only the first one may wait for a key.
TEST_CASE("a discovery on an overmap that did not load is refused", "[overmap][notes][seen]") {
    using namespace client_screen_test;
    clear_all_state();
    const auto dim = own_dimension("unseen");
    open_broken(dim.id, first);

    auto shown = std::string{};
    auto waits = 0;
    auto revealed = true;
    {
        const auto screen = screen_guard{};
        open_stack(
            [&] {
                dim.buffer().set_seen(first, true);
                revealed = dim.buffer().reveal(first, 2);
            },
            [&](const snapshot_t&, const screen_view&) {
                ++waits;
                shown += top_json().dump();
                return input_event(KEY_ESCAPE, input_event_t::keyboard);
            });
    }

    CHECK(waits == 1);
    CHECK_THAT(shown, Catch::Matchers::Contains("What you have seen of the map was not changed"));
    CHECK_THAT(shown, Catch::Matchers::Contains("could not be loaded"));
    CHECK_FALSE(revealed);
    CHECK_FALSE(dim.buffer().seen(first));
}

/// The server reads the masks byte by byte, so a wrong bit would show another square. Compares the
/// bytes of all three masks with ones made by hand, for mixed, empty and full levels.
TEST_CASE("a seen document starts with its packed masks", "[overmap][notes][save]") {
    clear_all_state();
    const auto extra = string_id<map_extra>("mx_test_path_cost");
    const auto om = std::make_unique<overmap>(point_abs_om());
    om->seen(tripoint_om_omt(9, 0, -OVERMAP_DEPTH)) = true;
    om->seen(tripoint_om_omt(0, 1, -OVERMAP_DEPTH)) = true;
    om->explored(tripoint_om_omt(OMAPX - 1, OMAPY - 1, 0)) = true;
    for (const auto x : std::views::iota(0, OMAPX)) {
        for (const auto y : std::views::iota(0, OMAPY)) {
            om->path(tripoint_om_omt(x, y, OVERMAP_HEIGHT)) = true;
        }
    }
    om->add_extra(tripoint_om_omt(3, 4, 0), extra);

    auto out = std::ostringstream{};
    CHECK(packed_masks(out) == 0);
    om->serialize_view(out);
    CHECK(packed_masks(out) == 1);

    const auto mixed = [](const std::map<int, int>& bytes) {
        auto bits = std::string(4050, '\0');
        for (const auto& [at, value] : bytes) { bits[at] = static_cast<char>(value); }
        return '\2' + bits;
    };
    const auto empty = [](int levels) { return std::string(levels, '\0'); };
    const auto visible = mixed({{1, 0x02}, {22, 0x10}}) + empty(20);
    const auto explored = empty(10) + mixed({{4049, 0x80}}) + empty(10);
    const auto path = empty(20) + '\1';
    const auto masks = visible + explored + path;
    const auto text = out.str();
    REQUIRE(text.starts_with(masks));

    const auto document = text.substr(masks.size());
    CHECK(document.starts_with("# version "));
    const auto members = nlohmann::json::parse(document.substr(document.find('\n')));
    CHECK(members.size() == 2);
    CHECK(members.at("notes").size() == OVERMAP_LAYERS);
    CHECK(members.at("extras").at(OVERMAP_DEPTH).dump() == R"([[3,4,"mx_test_path_cost"]])");
}

/// The server makes the saved document from the masks, also when no save is open. Each mask has
/// another square off the diagonal, so that swapped masks, rows or bits show in the document and
/// after a reload, and the note must come through unchanged.
TEST_CASE("packed masks are saved as the squares of the document", "[overmap][notes][save]") {
    const auto direct = GENERATE(false, true);
    CAPTURE(direct);
    clear_all_state();
    const auto dim = own_dimension("packed");
    constexpr auto third = tripoint_abs_omt(15, 20, 0);
    dim.buffer().set_seen(first, true);
    dim.buffer().toggle_explored(second);
    dim.buffer().toggle_path(third);
    dim.buffer().add_note(first, "cache \u00e9");
    if (direct) {
        dim.buffer().get_om_global(first).om->save(dim.id);
    } else {
        dim.save(first);
    }

    auto text = std::string{};
    REQUIRE(g->get_active_world()->read_overmap_player_visibility(
        dim.id.str(), project_to<coords::om>(first.xy()),
        [&](std::istream& in) { text.assign(std::istreambuf_iterator<char>(in), {}); }));
    REQUIRE(text.starts_with("# version "));
    const auto document = nlohmann::json::parse(text.substr(text.find('\n')));
    const auto level = [&](const std::string& name) {
        return document.at(name).at(OVERMAP_DEPTH).dump();
    };
    CHECK(level("visible") == "[[false,3610],[true,1],[false,28789]]");
    CHECK(level("explored") == "[[false,3612],[true,1],[false,28787]]");
    CHECK(level("path") == "[[false,3615],[true,1],[false,28784]]");

    dim.reopen(first);
    CHECK(dim.buffer().note(first) == "cache \u00e9");
    for (const auto& at : {first, second, third}) {
        CAPTURE(at);
        CHECK(dim.buffer().seen(at) == (at == first));
        CHECK(dim.buffer().is_explored(at) == (at == second));
        CHECK(dim.buffer().is_path(at) == (at == third));
    }
}

namespace {

/// The first character of a world saw parts of an overmap whose terrain the save then lost.
struct lost_land {
    explicit lost_land(const own_dimension& dim): dim(dim) {
        {
            const auto at = dim.buffer().get_om_global(first);
            dim.buffer().set_seen(first, true);
            dim.buffer().toggle_explored(first);
            dim.buffer().toggle_path(first);
            at.om->add_extra(at.local, extra);
        }
        dim.buffer().add_note(first, "cache");
        dim.save(first);
        dim.forget();
        const auto map = opened(folder + "/map.sqlite3");
        const auto lose = "DELETE FROM files WHERE path LIKE '%" + dim.id.str() + "%/o.%'";
        REQUIRE(sqlite3_exec(map.get(), lose.c_str(), nullptr, nullptr, nullptr) == SQLITE_OK);
        REQUIRE(sqlite3_changes(map.get()) == 1);
    }
    using database = std::unique_ptr<sqlite3, decltype(&sqlite3_close)>;
    static auto opened(const std::string& path) -> database {
        auto* open = static_cast<sqlite3*>(nullptr);
        const auto result = sqlite3_open(path.c_str(), &open);
        auto owned = database(open, &sqlite3_close);
        REQUIRE(result == SQLITE_OK);
        return owned;
    }
    auto check() const -> void {
        const auto at = dim.buffer().get_om_global(first);
        CHECK(at.om->seen(at.local));
        CHECK(at.om->explored(at.local));
        CHECK(at.om->path(at.local));
        REQUIRE(at.om->has_extra(at.local));
        CHECK(at.om->extra(at.local) == extra);
        CHECK(at.om->note(at.local) == "cache");
    }
    /// The database of the character.
    auto own_file() const -> std::string {
        return folder + "/" + base64_encode(get_avatar().get_save_id()) + ".sqlite3";
    }
    /// What the character saw, as the save has it.
    auto seen_document() const -> std::string {
        auto text = std::string{};
        g->get_active_world()->read_overmap_player_visibility(
            dim.id.str(), project_to<coords::om>(first.xy()),
            [&](std::istream& in) { text.assign(std::istreambuf_iterator<char>(in), {}); });
        return text;
    }

    const own_dimension& dim;
    std::string folder = g->get_active_world()->info->folder_path();
    string_id<map_extra> extra = string_id<map_extra>("mx_test_path_cost");
};

struct old_files {
    std::string seen;
    /// Empty when the save lost it.
    std::string land = {};
};

/// Put the files of the overmap of `first` in the save, as an older game left them. No overmap of
/// `dim` may have been open before: the server would know its marks, and refuse a document with
/// others.
auto leave_files(const own_dimension& dim, const old_files& files) -> void {
    auto* const world = g->get_active_world();
    const auto pos = project_to<coords::om>(first.xy());
    world->start_save_tx();
    if (!files.land.empty()) {
        world->write_overmap(dim.id.str(), pos, [&](std::ostream& out) { out << files.land; });
    }
    world->write_overmap_player_visibility(dim.id.str(), pos, [&](std::ostream& out) {
        out << files.seen;
    });
    world->commit_save_tx();
}

} // namespace

/// A damaged database can lose the row of an overmap. The land is then made anew, and what the
/// character saw of the old one stays.
TEST_CASE("an overmap made anew keeps what the character saw of it", "[overmap][notes][save]") {
    clear_all_state();
    const auto dim = own_dimension("lost");
    const auto land = lost_land(dim);
    land.check();
    dim.save(first);
    dim.forget();
    land.check();
}

/// Another program can have the file of the character when the land is made anew. What was seen was
/// taken for lost then, and the next save wrote a blank document over it.
TEST_CASE("an overmap made anew keeps what cannot be read for a moment", "[overmap][notes][save]") {
    clear_all_state();
    const auto dim = own_dimension("busy");
    const auto land = lost_land(dim);
    const auto before = land.seen_document();
    REQUIRE_FALSE(before.empty());
    {
        const auto other = lost_land::opened(land.own_file());
        REQUIRE(
            sqlite3_exec(other.get(), "PRAGMA locking_mode = EXCLUSIVE; BEGIN EXCLUSIVE", nullptr,
                         nullptr, nullptr)
            == SQLITE_OK);
        const auto told = capture_debugmsg_during([&] {
            CHECK(dim.buffer().get_om_global(first).om->failed_to_load());
        });
        CHECK_THAT(told, Catch::Matchers::Contains("failed to load"));
        REQUIRE(sqlite3_exec(other.get(), "ROLLBACK", nullptr, nullptr, nullptr) == SQLITE_OK);
    }
    dim.save(first);
    CHECK(land.seen_document() == before);
    dim.forget();
    land.check();
}

/// Only a damaged document of what was seen is given up. The new land is then saved with a new one.
TEST_CASE("an overmap made anew replaces a damaged seen document", "[overmap][notes][save]") {
    clear_all_state();
    const auto dim = own_dimension("damaged");
    const auto land = lost_land(dim);
    {
        const auto own = lost_land::opened(land.own_file());
        const auto damage =
            "UPDATE files SET data = x'00' WHERE path LIKE '%" + dim.id.str() + "%'";
        REQUIRE(sqlite3_exec(own.get(), damage.c_str(), nullptr, nullptr, nullptr) == SQLITE_OK);
        REQUIRE(sqlite3_changes(own.get()) == 1);
    }
    const auto told = capture_debugmsg_during([&] {
        CHECK_FALSE(dim.buffer().get_om_global(first).om->failed_to_load());
    });
    CHECK_THAT(told, Catch::Matchers::Contains("is lost"));
    dim.buffer().set_seen(second, true);
    dim.save(first);
    dim.reopen(first);
    CHECK_FALSE(dim.buffer().get_om_global(first).om->failed_to_load());
    CHECK(dim.buffer().seen(second));
}

/// Only the seen squares of the document are damaged, and the land is lost. The new land opens with
/// a blank view and a message, and everything else that the character had there stays.
TEST_CASE("an overmap made anew loses only damaged seen squares", "[overmap][notes][save]") {
    clear_all_state();
    const auto source = own_dimension("whole_squares");
    const auto dim = own_dimension("squares");
    auto document = lost_land(source).seen_document();
    const auto from = document.find("\"visible\"");
    const auto to = document.find("\"explored\"");
    REQUIRE(from != std::string::npos);
    REQUIRE(to != std::string::npos);
    REQUIRE(from < to);
    document.replace(from, to - from, "\"visible\":[[[true,32400]]],");
    leave_files(dim, {.seen = document});
    // The server puts the squares that it knows into the document, which would repair it here.
    auto saved = std::string{};
    REQUIRE(g->get_active_world()->read_overmap_player_visibility(
        dim.id.str(), project_to<coords::om>(first.xy()),
        [&](std::istream& in) { saved.assign(std::istreambuf_iterator<char>(in), {}); }));
    REQUIRE(saved == document);

    const auto check_rest = [&] {
        const auto at = dim.buffer().get_om_global(first);
        CHECK_FALSE(at.om->failed_to_load());
        CHECK_FALSE(at.om->seen(at.local));
        CHECK(at.om->explored(at.local));
        CHECK(at.om->path(at.local));
        CHECK(at.om->has_extra(at.local));
        CHECK(at.om->note(at.local) == "cache");
    };
    const auto told = capture_debugmsg_during([&] { dim.buffer().get_om_global(first); });
    CHECK_THAT(told, Catch::Matchers::Contains("is lost"));
    check_rest();

    // The save replaces the damaged squares, so nothing is told again.
    dim.buffer().set_seen(second, true);
    dim.save(first);
    CHECK(capture_debugmsg_during([&] { dim.reopen(first); }) == "");
    check_rest();
    CHECK(dim.buffer().seen(second));
}

/// Only the path marks of the document are damaged, and the land is lost. The player is told once,
/// the marks are gone, and everything else that the character had there stays.
TEST_CASE("an overmap made anew loses only damaged path marks", "[overmap][notes][path][save]") {
    clear_all_state();
    const auto source = own_dimension("whole_paths");
    const auto dim = own_dimension("paths");
    const auto saved = lost_land(source).seen_document();
    const auto header = saved.substr(0, saved.find('\n') + 1);
    auto members = nlohmann::ordered_json::parse(saved.substr(header.size()));
    members["path"] = nlohmann::ordered_json::parse("[[[true,32400]]]");
    leave_files(dim, {.seen = header + members.dump()});

    const auto check_rest = [&] {
        const auto at = dim.buffer().get_om_global(first);
        CHECK_FALSE(at.om->failed_to_load());
        CHECK(at.om->seen(at.local));
        CHECK(at.om->explored(at.local));
        CHECK(at.om->has_extra(at.local));
        CHECK(at.om->note(at.local) == "cache");
    };
    const auto told = capture_debugmsg_during([&] { dim.buffer().get_om_global(first); });
    CHECK_THAT(told, Catch::Matchers::Contains("the path marks of overmap"));
    CHECK_FALSE(dim.buffer().is_path(first));
    check_rest();

    // The save replaces the damaged marks, so nothing is told again.
    dim.buffer().toggle_path(second);
    dim.save(first);
    CHECK(capture_debugmsg_during([&] { dim.reopen(first); }) == "");
    CHECK_FALSE(dim.buffer().is_path(first));
    CHECK(dim.buffer().is_path(second));
    check_rest();
}

/// A mark is set and cleared again on an overmap that was never saved, and then on a saved one. The
/// server holds it, so every reload must show the last change, also before a save.
TEST_CASE("path marks survive a region reload", "[overmap][notes][path][save]") {
    clear_all_state();
    const auto dim = own_dimension("route");
    dim.buffer().toggle_path(first);
    dim.reopen(first);
    CHECK(dim.buffer().is_path(first));
    CHECK_FALSE(dim.buffer().is_path(second));

    dim.save(first);
    dim.reopen(first);
    CHECK(dim.buffer().is_path(first));
    dim.buffer().toggle_path(first);
    dim.buffer().toggle_path(second);
    dim.reopen(first);
    CHECK_FALSE(dim.buffer().is_path(first));
    CHECK(dim.buffer().is_path(second));
}

/// The marks belong to one character and one dimension. Another character on the saved overmap has
/// none, and the save must be able to write their marks after the overmap has left memory.
TEST_CASE("path marks stay with the character and the dimension", "[overmap][notes][path][save]") {
    clear_all_state();
    auto& you = get_avatar();
    const auto name = you.get_save_id();
    const auto restore = on_out_of_scope([&] { you.set_save_id(name); });
    const auto dim = own_dimension("mine");
    const auto elsewhere = own_dimension("elsewhere");
    dim.buffer().toggle_path(first);
    dim.save(first);
    elsewhere.buffer().get_om_global(first);
    CHECK_FALSE(elsewhere.buffer().is_path(first));

    const auto other = "notes_path" + get_pid_string();
    you.set_save_id(other);
    dim.reopen(first);
    CHECK_FALSE(dim.buffer().is_path(first));
    dim.buffer().toggle_path(second);
    dim.forget();
    REQUIRE(g->save(false));
    dim.reopen(first);
    CHECK_FALSE(dim.buffer().is_path(first));
    CHECK(dim.buffer().is_path(second));

    you.set_save_id(name);
    dim.reopen(first);
    CHECK(dim.buffer().is_path(first));
    CHECK_FALSE(dim.buffer().is_path(second));
}

/// An overmap that did not load is never saved, so a mark on it would be lost. The player must be
/// told, and nothing may look marked.
TEST_CASE("a path mark on an overmap that did not load is refused", "[overmap][notes][path]") {
    using namespace client_screen_test;
    clear_all_state();
    const auto dim = own_dimension("unmarked");
    open_broken(dim.id, first);

    auto shown = std::string{};
    {
        const auto screen = screen_guard{};
        open_stack([&] { dim.buffer().toggle_path(first); },
                   [&](const snapshot_t&, const screen_view&) {
                       shown += top_json().dump();
                       return input_event(KEY_ESCAPE, input_event_t::keyboard);
                   });
    }

    CHECK_THAT(shown, Catch::Matchers::Contains("The path mark was not changed"));
    CHECK_THAT(shown, Catch::Matchers::Contains("could not be loaded"));
    CHECK_FALSE(dim.buffer().is_path(first));
}

/// Travel prices a marked square as a road. The straight way through a forest is cheapest without
/// marks, and a marked way beside it is cheaper. Plans the route with the search that the overmap
/// screen uses, before and after the marks, after a reload, and with the marks removed.
TEST_CASE("travel follows path marks", "[overmap][notes][path][travel_path]") {
    clear_all_state();
    const auto dim = own_dimension("travel");
    constexpr auto length = 6;
    const auto goal = first + point(length, 0);
    auto marks = std::vector<tripoint_abs_omt>{};
    for (const auto x : std::views::iota(0, length + 1)) {
        marks.push_back(first + point(x, 1));
        // Travel uses only seen squares, so nothing around the two rows matters.
        for (const auto& at : {first + point(x, 0), marks.back()}) {
            dim.buffer().ter_set(at, oter_id("forest"));
            dim.buffer().delete_extra(at);
            dim.buffer().set_seen(at, true);
        }
    }
    const auto marked_on_route = [&] {
        const auto route =
            dim.buffer().get_travel_path(first, goal, overmap_path_params::for_player());
        REQUIRE_FALSE(route.empty());
        return std::ranges::count_if(marks, [&](const auto& at) {
            return std::ranges::contains(route, at);
        });
    };
    const auto toggle_all = [&] {
        for (const auto& at : marks) { dim.buffer().toggle_path(at); }
    };

    CHECK(marked_on_route() == 0);
    toggle_all();
    CHECK(marked_on_route() == length + 1);
    dim.save(first);
    dim.reopen(first);
    CHECK(marked_on_route() == length + 1);
    toggle_all();
    CHECK(marked_on_route() == 0);
}

/// Squares that differ from each neighbour make the longest answer. In all three masks and on every
/// level it is longer than 16 MiB, and the overmap must still open. The document is written as an
/// old save has it, because setting each mark alone would take a request for each square.
TEST_CASE("the longest map masks can be read", "[overmap][notes][path][save]") {
    clear_all_state();
    const auto source = own_dimension("plain");
    const auto dim = own_dimension("checkered");
    source.buffer().get_om_global(first);
    source.save(first);
    auto land = std::string{};
    REQUIRE(g->get_active_world()->read_overmap(
        source.id.str(), project_to<coords::om>(first.xy()),
        [&](std::istream& in) { land.assign(std::istreambuf_iterator<char>(in), {}); }));
    auto level = std::string{"["};
    for (const auto i : std::views::iota(0, OMAPX * OMAPY)) {
        level += i % 2 == 0 ? "[true,1]," : "[false,1],";
    }
    level.back() = ']';
    auto mask = std::string{"["};
    for (auto z = 0; z < OVERMAP_LAYERS; ++z) { mask += level + ","; }
    mask.back() = ']';
    REQUIRE(mask.size() * 3 > size_t{16} * 1024 * 1024);
    REQUIRE(mask.size() * 3 < size_t{24} * 1024 * 1024);
    leave_files(
        dim,
        {.seen = "# version 33\n{\"visible\":" + mask + ",\"explored\":" + mask
               + ",\"path\":" + mask + "}",
         .land = land});

    CHECK(capture_debugmsg_during([&] { dim.buffer().get_om_global(first); }) == "");
    // An even number of squares in each row, so the columns alternate.
    const auto at = dim.buffer().get_om_global(first);
    REQUIRE_FALSE(at.om->failed_to_load());
    for (const auto x : {0, 1, OMAPX - 1}) {
        for (const auto z : {-OVERMAP_DEPTH, OVERMAP_HEIGHT}) {
            CAPTURE(x, z);
            const auto square = tripoint_om_omt(x, OMAPY - 1, z);
            CHECK(at.om->seen(square) == (x % 2 == 0));
            CHECK(at.om->is_explored(square) == (x % 2 == 0));
            CHECK(at.om->is_path(square) == (x % 2 == 0));
        }
    }
}

TEST_CASE("the repair message says what becomes of a lost overmap", "[save]") {
    const auto text = [](const nlohmann::json& lost) {
        return world_news::repair_text(
            {{"file", "map.sqlite3"},
             {"kept", "map.sqlite3.damaged"},
             {"lost_unnamed", false},
             {"lost", lost},
             {"uncertain", nlohmann::json::array()}});
    };
    const auto land = Catch::Matchers::Contains("Its explored map is kept and shows again then.");
    CHECK_THAT(text(nlohmann::json::array({"maps/1.2.3/4.5.6.map", "o.0.-1"})), land);
    CHECK_THAT(text(nlohmann::json::array({"dimensions/pocket/o.0.0"})), land);
    CHECK_THAT(text(nlohmann::json::array({"dimensions/o.0.0/maps/4.5.6.map"})), !land);
    CHECK_THAT(text(nlohmann::json::array()), !land);
}
