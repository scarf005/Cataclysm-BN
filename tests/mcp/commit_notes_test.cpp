#include "avatar.h"
#include "cata_utility.h"
#include "catch/catch.hpp"
#include "coordinates.h"
#include "filesystem.h"
#include "fresh_world.h"
#include "game.h"
#include "game/map_constants.h"
#include "overmap/overmap.h"
#include "overmap/overmapbuffer.h"
#include "overmap/overmapbuffer_registry.h"
#include "type_id.h"
#include "world.h"
#include "worldfactory.h"

#include <istream>
#include <iterator>
#include <ostream>
#include <stdexcept>
#include <string>

namespace {

constexpr auto first = tripoint_abs_omt(10, 20, 0);
constexpr auto second = tripoint_abs_omt(12, 20, 0);

auto here() -> world& { return *g->get_active_world(); }
auto home() -> overmapbuffer& { return get_overmapbuffer(g->get_current_dimension_id()); }

/// A fresh world, and a dimension in it that a save can write without the one of the player.
struct two_dimensions {
    explicit two_dimensions(save_format format): place(format) {}
    two_dimensions(const two_dimensions&) = delete;
    auto operator=(const two_dimensions&) -> two_dimensions& = delete;
    ~two_dimensions() {
        here().rollback_save_tx();
        get_avatar().set_save_id(name);
        unload_overmapbuffer_dimension(other);
    }
    /// Save one overmap of the other dimension and nothing else.
    auto save_other() const -> void {
        here().start_save_tx();
        get_overmapbuffer(other).get_om_global(first).om->save(other);
        here().commit_save_tx();
    }

    format_world place;
    dimension_id other = dimension_id("commit_notes_" + get_pid_string());
    std::string name = get_avatar().get_save_id();
};

auto any_format() -> save_format {
    return GENERATE(save_format::V1, save_format::V2_COMPRESSED_SQLITE3);
}

/// Only a square that was not seen before makes a discovery.
auto discover(const tripoint_abs_omt& at) -> void {
    home().get_om_global(at);
    REQUIRE_FALSE(home().seen(at));
    home().set_seen(at, true);
    REQUIRE(home().seen(at));
}

/// The document of the current character in the dimension of the player, or nothing if there is
/// none.
auto seen_document(world& in, const tripoint_abs_omt& at) -> std::string {
    auto text = std::string{};
    in.read_overmap_player_visibility(
        g->get_current_dimension_id().str(), project_to<coords::om>(at.xy()),
        [&](std::istream& from) { text.assign(std::istreambuf_iterator<char>(from), {}); });
    return text;
}

/// Close and open the world, so that only the save is left. Then open the overmap of `at`.
auto reopen(const tripoint_abs_omt& at) -> void {
    forget_overmaps();
    while_world_is_closed([] {});
    home().get_om_global(at);
}

} // namespace

/// The server refuses a save that lacks the seen document of a changed overmap, and a save of
/// another dimension does not write it. Everything on the loaded overmap must be in the save.
TEST_CASE(
    "a save of one dimension keeps discoveries of another", "[overmap][notes][save][commit]") {
    const auto format = any_format();
    CAPTURE(format);
    const auto test = two_dimensions(format);
    const auto extra = string_id<map_extra>("mx_test_path_cost");
    discover(first);
    home().toggle_explored(first);
    home().toggle_path(first);
    home().add_note(first, "cache");
    home().add_extra(first, extra);

    REQUIRE_NOTHROW(test.save_other());

    reopen(first);
    CHECK(home().seen(first));
    CHECK(home().is_explored(first));
    CHECK(home().is_path(first));
    CHECK(home().note(first) == "cache");
    CHECK(home().extra(first) == extra);
    CHECK_FALSE(home().seen(second));
}

/// Drawing the map during a save can show land that no save knows, after the save has written all
/// overmaps. That save must work, and the next one must write the terrain of the new overmap.
TEST_CASE("a new overmap found late in a save is saved", "[overmap][notes][save][commit]") {
    const auto format = any_format();
    CAPTURE(format);
    const auto test = two_dimensions(format);
    constexpr auto late = tripoint_abs_omt(OMAPX * 3 + 10, 20, 0);
    const auto dimension = g->get_current_dimension_id().str();
    const auto pos = project_to<coords::om>(late.xy());
    const auto extra = string_id<map_extra>("mx_test_path_cost");

    here().start_save_tx();
    save_all_overmapbuffers();
    discover(late);
    home().add_extra(late, extra);
    REQUIRE_NOTHROW(here().commit_save_tx());
    CHECK_FALSE(here().overmap_exists(dimension, pos));
    CHECK_FALSE(seen_document(here(), late).empty());

    const auto terrain = home().ter(late);
    REQUIRE(g->save(false));
    CHECK(here().overmap_exists(dimension, pos));
    reopen(late);
    CHECK(home().ter(late) == terrain);
    CHECK(home().seen(late));
    CHECK(home().extra(late) == extra);
}

/// A failed commit drops the document with the rest of the save. The next save must write it again,
/// with the extra.
TEST_CASE("a discovery outlives a failed commit", "[overmap][notes][save][commit]") {
    const auto format = any_format();
    CAPTURE(format);
    const auto test = two_dimensions(format);
    const auto extra = string_id<map_extra>("mx_test_path_cost");
    discover(first);
    REQUIRE(home().add_extra(first, extra));

    here().start_save_tx();
    // The server refuses a file outside the world, and with it the save.
    CHECK_FALSE(
        here().write_to_file("../outside.json", [](std::ostream& out) { out << "data"; }, ""));
    CHECK_THROWS_AS(here().commit_save_tx(), std::runtime_error);
    CHECK_FALSE(here().is_save_tx_active());
    CHECK(seen_document(here(), first).empty());

    REQUIRE_NOTHROW(test.save_other());
    reopen(first);
    CHECK(home().seen(first));
    CHECK(home().extra(first) == extra);
}

/// The name of the character changes while the first one has a discovery that is not saved and was
/// not given up. The save of the second one must fail: working would lose the discovery, or give it
/// to the wrong character. The first one can still save it.
TEST_CASE(
    "a character who was not released blocks the save of another",
    "[overmap][notes][save][commit]") {
    const auto format = any_format();
    CAPTURE(format);
    const auto test = two_dimensions(format);
    discover(first);

    get_avatar().set_save_id("commit_second_" + get_pid_string());
    CHECK_THROWS_WITH(test.save_other(), Catch::Matchers::Contains("has no seen document"));
    CHECK(seen_document(here(), first).empty());

    get_avatar().set_save_id(test.name);
    CHECK(seen_document(here(), first).empty());
    REQUIRE_NOTHROW(test.save_other());
    reopen(first);
    CHECK(home().seen(first));
}

/// The first character has saved everything, and the overmap in memory still shows what they saw.
/// The save of the second one works, and must not write that copy as theirs.
TEST_CASE("a save writes no copy of another character", "[overmap][notes][save][commit]") {
    const auto format = any_format();
    CAPTURE(format);
    const auto test = two_dimensions(format);
    discover(first);
    here().start_save_tx();
    home().get_om_global(first).om->save(g->get_current_dimension_id());
    here().commit_save_tx();
    const auto theirs = seen_document(here(), first);
    REQUIRE_FALSE(theirs.empty());

    get_avatar().set_save_id("commit_second_" + get_pid_string());
    REQUIRE_NOTHROW(test.save_other());
    CHECK(seen_document(here(), first).empty());
    get_avatar().set_save_id(test.name);
    CHECK(seen_document(here(), first) == theirs);
}

/// A release gives up what is not saved. It must not block the save of the next character, and must
/// not come back for the same one with the next discovery.
TEST_CASE("a released discovery is gone", "[overmap][notes][save][commit]") {
    const auto format = any_format();
    CAPTURE(format);
    const auto test = two_dimensions(format);
    discover(first);

    SECTION("for another character") {
        switch_character("commit_second_" + get_pid_string());
        REQUIRE_NOTHROW(test.save_other());
        CHECK(seen_document(here(), first).empty());
        get_avatar().set_save_id(test.name);
        CHECK(seen_document(here(), first).empty());
    }
    SECTION("for the same one") {
        here().release_player_db();
        // The overmap is still in memory. The server takes nothing before it is read again.
        home().set_seen(second, true);
        CHECK(home().seen(second));
        CHECK_FALSE(home().seen(first));
        REQUIRE_NOTHROW(test.save_other());
        reopen(second);
        CHECK(home().seen(second));
        CHECK_FALSE(home().seen(first));
    }
}

/// A second world is opened and saved while the first has a discovery. The save must not write a
/// document of the first world there, and the first world must work again afterwards.
TEST_CASE("a save of another world takes no discoveries along", "[overmap][notes][save][commit]") {
    const auto format = any_format();
    CAPTURE(format);
    const auto test = two_dimensions(format);
    discover(first);

    auto info = test.place.info;
    info.world_name += "_other";
    const auto remove = on_out_of_scope([&] { remove_tree(info.folder_path()); });
    {
        auto unrelated = world(&info);
        unrelated.allow_saves();
        unrelated.start_save_tx();
        REQUIRE_NOTHROW(unrelated.commit_save_tx());
        CHECK(seen_document(unrelated, first).empty());
    }
    CHECK(seen_document(here(), first).empty());

    // Opening the other world gave up what was not saved, so this is a new discovery.
    home().set_seen(second, true);
    REQUIRE_NOTHROW(test.save_other());
    reopen(second);
    CHECK(home().seen(second));
}
