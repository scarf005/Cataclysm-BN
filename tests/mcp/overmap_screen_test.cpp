#include "avatar.h"
#include "cata_utility.h"
#include "catch/catch.hpp"
#include "client_screen_support.h"
#include "clzones.h"
#include "coordinates.h"
#include "cursesdef.h"
#include "dimension_info.h"
#include "engine_client/engine_client_component.h"
#include "engine_client/engine_client_contract.h"
#include "engine_client/engine_client_state.h"
#include "engine_client/overmap_screen.h"
#include "game.h"
#include "game/world_type.h"
#include "game_client/client_command.h"
#include "game_client/client_input.h"
#include "game_client/client_interaction.h"
#include "game_client/client_memory.h"
#include "game_client/client_memory_scope.h"
#include "input.h"
#include "output.h"
#include "overmap/overmap_notes.h"
#include "overmap/overmap_ui.h"
#include "overmap/overmapbuffer.h"
#include "overmap_helpers.h"
#include "player_helpers.h"
#include "rng.h"
#include "state_helpers.h"
#include "type_id.h"
#include "uistate.h"
#include "world.h"

#include <algorithm>
#include <cstdlib>
#include <format>
#include <nlohmann/json.hpp>
#include <optional>
#include <ranges>
#include <string>
#include <variant>
#include <vector>

namespace {
namespace ec = engine_client;
using json = nlohmann::json;
using game_client::interaction_position;

/// The squares the screen publishes around its cursor, which the tests below name.
constexpr auto published_cols = 61;
constexpr auto published_rows = 37;
constexpr auto map_id = "map:overmap";

using client_screen_test::screen_guard;

auto captured() -> ec::boundary_state {
    const auto state = ec::capture_boundary(
        {.epoch = "epoch:overmap",
         .ready =
             {.phase = "waiting_for_input",
              .game_ready = true,
              .accepts_interaction_commands = true,
              .accepts_registered_actions = true}});
    REQUIRE(state.has_value());
    return *state;
}

using client_screen_test::run_action;

/// The invoke a client sends for an affordance the screen's loop runs.
auto invoke(const std::string& affordance, game_client::interaction_arguments args = {})
    -> input_event {
    auto event = input_event{};
    event.type = input_event_t::interaction;
    event.interaction = game_client::interaction_event{
        .operation = game_client::interaction_operation::invoke,
        .target_id = affordance,
        .arguments = std::move(args)};
    return event;
}

auto move_to(const tripoint_abs_omt& at) -> input_event {
    return invoke("overmap:cursor",
                  {.position = interaction_position{.x = at.x(), .y = at.y(), .z = at.z()}});
}

auto part(const ec::screen_view& screen, const std::string& id) -> const ec::component& {
    REQUIRE(screen.root);
    const auto* const found = ec::find_component(*screen.root, id);
    INFO(id);
    REQUIRE(found != nullptr);
    return *found;
}
template <typename Body> auto body(const ec::component& value) -> const Body& {
    REQUIRE(std::holds_alternative<Body>(value.body));
    return std::get<Body>(value.body);
}
auto affordance(const ec::screen_view& screen, const std::string& id) -> const ec::affordance& {
    const auto found = std::ranges::find(screen.affordances, id, &ec::affordance::id);
    INFO(id);
    REQUIRE(found != screen.affordances.end());
    return *found;
}
auto toggle(const ec::screen_view& screen, const std::string& key) -> const ec::panel_stat& {
    const auto& stats = body<ec::panel_body>(part(screen, "overmap:toggles")).stats;
    const auto found = std::ranges::find(stats, key, &ec::panel_stat::key);
    INFO(key);
    REQUIRE(found != stats.end());
    return *found;
}
auto squares(const ec::screen_view& screen) -> const game_client::interaction_overmap& {
    const auto& map = body<ec::map_body>(part(screen, "map:overmap"));
    REQUIRE(map.overmap);
    return *map.overmap;
}
auto cursor_of(const ec::screen_view& screen) -> interaction_position {
    const auto& map = body<ec::map_body>(part(screen, "map:overmap"));
    REQUIRE(map.target);
    return map.target->cursor;
}

/// The top screen as a client reads it, with the ids of this screen instance left out.
auto published() -> json {
    auto top = json::parse(ec::serialize_boundary(captured()))["stack"].back();
    REQUIRE_FALSE(top["root"].is_null());
    top.erase("screen_id");
    return top;
}

/// A world whose overmap the code alone makes, with the toggles at their defaults and a player
/// who knows the squares around.
using overmap_helpers::fixed_world;

} // namespace

TEST_CASE(
    "the overmap screen publishes the squares, cursor, facts and actions of its context",
    "[overmap_screen][engine_client_component]") {
    const auto world = fixed_world{};
    const auto guard = screen_guard{};
    auto& you = get_avatar();
    ACTIVE_OVERMAP_BUFFER.add_note(world.center + point(3, 0), "C:cache");
    ACTIVE_OVERMAP_BUFFER.add_note(world.center + point(-4, 2), "plain note");
    you.omt_path = {world.center + point_east, world.center + point_east * 2};
    auto step = 0;

    game_client::memory::set_input_provider([&](const int /*timeout*/) {
        const auto state = captured();
        const auto screen = ec::top_screen(state);
        REQUIRE(screen.root);
        CHECK(screen.role == "screen");
        CHECK(screen.context == "OVERMAP");
        CHECK(screen.title == "Overmap");
        const auto& om = squares(screen);
        const auto cursor = cursor_of(screen);
        const auto center =
            interaction_position{world.center.x(), world.center.y(), world.center.z()};
        // The squares come with the cursor in the middle, whatever the terminal is.
        CHECK(om.cols == published_cols);
        CHECK(om.rows == published_rows);
        REQUIRE(om.glyphs.size() == static_cast<std::size_t>(published_cols * published_rows));
        CHECK(om.foreground.size() == om.glyphs.size());
        CHECK(om.background.size() == om.glyphs.size());
        CHECK(om.origin.x == cursor.x - published_cols / 2);
        CHECK(om.origin.y == cursor.y - published_rows / 2);
        CHECK(om.origin.z == cursor.z);
        CHECK(om.player == center);

        // The square of the offset from the cursor, as published.
        const auto glyph = [&](const int x, const int y) {
            return om
                .glyphs[static_cast<std::size_t>((om.rows / 2 + y) * om.cols + om.cols / 2 + x)];
        };

        switch (step++) {
            case 0: {
                CHECK(cursor == center);
                CHECK(om.glyphs[static_cast<std::size_t>((om.rows / 2) * om.cols + om.cols / 2)]
                      == "@");
                // The first step of the route and the note with a glyph of its own.
                CHECK(glyph(1, 0) == "!");
                CHECK(glyph(3, 0) == "C");
                CHECK_FALSE(om.cursor_description.empty());
                CHECK(om.cursor_description.contains("forest"));
                CHECK(om.cursor_here == "You are here.");
                CHECK(om.cursor_note.empty());
                CHECK(om.route_text == "Route of 2 squares.");
                CHECK(std::ranges::contains(
                    om.legend,
                    std::format("LEVEL {}, {}, {}", world.center.z(), world.center.x(),
                                world.center.y())));
                CHECK(std::ranges::none_of(om.legend, [](const auto& line) {
                    return line.contains("│") || line.contains("Press") || line.contains("pan.");
                }));
                // The notes carry their visible text, not the symbol and colour that prefix it.
                REQUIRE(om.notes.size() == 2);
                CHECK(std::ranges::any_of(om.notes, [&](const auto& note) {
                    return note.text == "cache"
                        && note.position
                               == interaction_position{
                                   world.center.x() + 3, world.center.y(), world.center.z()};
                }));
                CHECK(std::ranges::any_of(om.notes, [](const auto& note) {
                    return note.text == "plain note";
                }));
                REQUIRE(om.path.size() == 2);
                CHECK(om.path.front().x == world.center.x() + 1);
                // The toggles say whether they are on.
                CHECK(toggle(screen, "TOGGLE_MAP_NOTES").value == "On");
                CHECK(toggle(screen, "TOGGLE_HORDES").value == "Off");
                CHECK(toggle(screen, "TOGGLE_LAND_USE_CODES").value == "Off");
                // The cursor is moved by an affordance of its own; the context's actions follow.
                const auto& move = affordance(screen, "overmap:cursor");
                REQUIRE(move.args.pos);
                CHECK(move.args.pos->unit == "overmap");
                CHECK_FALSE(move.label.empty());
                CHECK(ec::scope_of(move) == ec::expect_scope::boundary);
                CHECK(affordance(screen, "QUIT").role == "cancel");
                // Blinking takes the overlays the screen publishes away and back: it is no
                // layout of the native window only.
                CHECK(affordance(screen, "TOGGLE_BLINKING").role.empty());
                CHECK(affordance(screen, "CHOOSE_DESTINATION").enabled);
                CHECK(affordance(screen, "LEVEL_UP").enabled);
                CHECK(affordance(screen, "CREATE_NOTE").enabled);
                CHECK(affordance(screen, "SEARCH").enabled);
                // A square the bounds allow is taken; one outside them is refused.
                const auto near = ec::position{.x = cursor.x + 3, .y = cursor.y - 2, .z = cursor.z};
                CHECK(ec::resolve_invoke(
                          state, {.affordance_id = "overmap:cursor", .args = {.pos = near}})
                          .has_value());
                const auto far = ec::position{.x = 1 << 30, .y = 0, .z = 0};
                CHECK(
                    ec::resolve_invoke(
                        state, {.affordance_id = "overmap:cursor", .args = {.pos = far}})
                        .error()
                    == ec::error::invalid_arguments);
                CHECK(ec::resolve_invoke(state, {.affordance_id = "overmap:cursor", .args = {}})
                          .error()
                      == ec::error::invalid_arguments);
                return move_to(world.center + point(3, -2));
            }
            case 1:
                // The cursor moved and took the squares with it; the player did not move.
                CHECK(cursor == interaction_position{center.x + 3, center.y - 2, center.z});
                CHECK(om.player == center);
                CHECK(om.cursor_here.empty());
                CHECK(om.route_text == "Route of 2 squares.");
                CHECK(om.glyphs[static_cast<std::size_t>(
                          (om.rows / 2 + 2) * om.cols + om.cols / 2 - 3)]
                      == "@");
                return move_to(world.center + point(3, 0));
            case 2:
                // The note under the cursor is said in words.
                CHECK(om.cursor_note == "Note: cache");
                return move_to(world.center + point(3, -2) + tripoint_rel_omt(0, 0, 1));
            case 3:
                CHECK(cursor.z == center.z + 1);
                CHECK(om.origin.z == center.z + 1);
                return run_action("TOGGLE_MAP_NOTES");
            case 4:
                CHECK(toggle(screen, "TOGGLE_MAP_NOTES").value == "Off");
                CHECK(toggle(screen, "TOGGLE_MAP_NOTES").tone.empty());
                return run_action("QUIT");
            default:
                FAIL("the overmap outlived its quit");
                return run_action("QUIT");
        }
    });
    ui::omap::display();
    CHECK(step == 5);
}

TEST_CASE(
    "the overmap carries tile ids only for a client that renders tiles",
    "[overmap_screen][engine_client_component]") {
    const auto world = fixed_world{};
    const auto guard = screen_guard{};
    auto tiles = false;
    auto reads = 0;
    game_client::memory::set_input_provider([&](const int /*timeout*/) {
        ++reads;
        const auto screen = ec::top_screen(captured());
        const auto& om = squares(screen);
        if (!tiles) {
            CHECK(om.tiles.empty());
            CHECK(om.looks_like.empty());
        } else {
            REQUIRE(om.tiles.size() == om.glyphs.size());
            CHECK(std::ranges::none_of(om.tiles, [](const auto& tile) { return tile.id.empty(); }));
            const auto at = [&](const int x, const int y) {
                return om.tiles[static_cast<std::size_t>(y * om.cols + x)].id;
            };
            // The square under the player is known; the one the world leaves unseen is not.
            CHECK(at(om.cols / 2, om.rows / 2) == "forest_thick");
            CHECK(std::ranges::contains(
                om.tiles, "unknown_terrain", &game_client::interaction_overmap_tile::id));
            CHECK(om.looks_like.contains(at(om.cols / 2, om.rows / 2)));
        }
        return run_action("QUIT");
    });
    for (const auto wants_tiles : {false, true}) {
        tiles = wants_tiles;
        game_client::set_overmap_tiles(wants_tiles);
        ui::omap::display();
    }
    CHECK(reads == 2);
}

TEST_CASE(
    "the overmap screen reads the model and draws no random number",
    "[overmap_screen][engine_client_component]") {
    const auto world = fixed_world{};
    const auto guard = screen_guard{};
    ACTIVE_OVERMAP_BUFFER.add_note(world.center + point(2, 1), "C:cache");
    get_avatar().omt_path = {world.center + point_east};
    auto reads = 0;
    game_client::memory::set_input_provider([&](const int /*timeout*/) {
        ++reads;
        const auto rng_before = rng_get_engine();
        const auto drawn = published();
        CHECK(rng_get_engine() == rng_before);
        CHECK(published().dump() == drawn.dump());
        return run_action("QUIT");
    });
    ui::omap::display();
    CHECK(reads == 1);
}

TEST_CASE(
    "a read of overmap squares leaves the cursor, the rng and the overmaps alone",
    "[overmap_screen][engine_client_component]") {
    const auto world = fixed_world{};
    const auto guard = screen_guard{};
    ACTIVE_OVERMAP_BUFFER.add_note(world.center + point(3, 0), "C:cache");
    get_avatar().omt_path = {world.center + point_east};
    auto reads = 0;
    game_client::memory::set_input_provider([&](const int /*timeout*/) {
        ++reads;
        const auto screen = ec::top_screen(captured());
        const auto& om = squares(screen);
        const auto cursor = cursor_of(screen);
        const auto rng_before = rng_get_engine();

        // A box around the player, a few squares of it outside the published window's reach.
        const auto min = world.center + point(-4, -2);
        const auto max = world.center + point(5, 3);
        const auto read = overmap_ui::known_squares(min, max, false);
        CHECK(read.cols == 10);
        CHECK(read.rows == 6);
        CHECK(read.origin == interaction_position{min.x(), min.y(), min.z()});
        CHECK(read.glyphs.size() == 60);
        CHECK(read.player == om.player);
        CHECK(read.path == om.path);
        CHECK(read.tiles.empty());
        // The squares are the screen's own, where the two overlap; the player marker is the
        // screen's overlay and shows in both.
        auto compared = 0;
        for (const auto y : std::views::iota(0, read.rows)) {
            for (const auto x : std::views::iota(0, read.cols)) {
                const auto there = static_cast<std::size_t>(
                    (min.y() + y - om.origin.y) * om.cols + (min.x() + x - om.origin.x));
                const auto here = static_cast<std::size_t>(y * read.cols + x);
                ++compared;
                CHECK(read.glyphs[here] == om.glyphs[there]);
                CHECK(read.foreground[here] == om.foreground[there]);
                CHECK(read.background[here] == om.background[there]);
            }
        }
        CHECK(compared == 60);
        CHECK(std::ranges::any_of(read.notes, [](const auto& note) {
            return note.text == "cache";
        }));

        // Squares no overmap holds are read as unknown, and no overmap is made for them.
        const auto far = world.center + point(180 * 40, 180 * 40);
        const auto om_of = [&](const tripoint_abs_omt& at) {
            return ACTIVE_OVERMAP_BUFFER.get_existing(project_to<coords::om>(at.xy()));
        };
        REQUIRE(om_of(far) == nullptr);
        const auto elsewhere = overmap_ui::known_squares(far, far + point(2, 2), true);
        CHECK(om_of(far) == nullptr);
        CHECK(elsewhere.cols == 3);
        CHECK(std::ranges::all_of(elsewhere.glyphs, [](const auto& glyph) {
            return glyph == "#";
        }));
        CHECK(std::ranges::all_of(elsewhere.tiles, [](const auto& tile) {
            return tile.id == "unknown_terrain";
        }));
        CHECK(rng_get_engine() == rng_before);
        // The controller's cursor did not move with the reads.
        CHECK(cursor_of(ec::top_screen(captured())) == cursor);
        return run_action("QUIT");
    });
    ui::omap::display();
    CHECK(reads == 1);
}

TEST_CASE(
    "the overmap screen publishes the labels, mission target and note heading",
    "[overmap_screen][engine_client_component]") {
    const auto world = fixed_world{};
    const auto guard = screen_guard{};
    uistate.overmap_show_city_labels = true;
    overmap_helpers::lay_city(world.center, point(-9, 4), "Testville");
    ACTIVE_OVERMAP_BUFFER.add_note(world.center + point(8, -5), "LABEL:Depot");
    ACTIVE_OVERMAP_BUFFER.set_seen(world.center + point(8, -5), true);
    // A city on a square the player has not seen is not a label.
    overmap_helpers::lay_city(world.center, point(-20, -9), "Hidden");
    ACTIVE_OVERMAP_BUFFER.set_seen(world.center + point(-20, -9), false);
    overmap_helpers::lay_mission(world.center + point(200, 3));
    auto step = 0;
    game_client::memory::set_input_provider([&](const int /*timeout*/) {
        const auto screen = ec::top_screen(captured());
        const auto& om = squares(screen);
        const auto label_at = [&](const point& offset) {
            const auto at = world.center + offset;
            return std::ranges::
                find(om.labels, interaction_position{at.x(), at.y(), at.z()},
                     &game_client::interaction_overmap_label::position);
        };
        switch (step++) {
            case 0: {
                const auto city = label_at(point(-9, 4));
                REQUIRE(city != om.labels.end());
                CHECK(city->text == "Testville");
                // City names are yellow.
                const auto [foreground, background] = overmap_ui::curses_indexes(i_yellow);
                CHECK(city->foreground == foreground);
                CHECK(city->background == background);
                const auto note = label_at(point(8, -5));
                REQUIRE(note != om.labels.end());
                CHECK(note->text == "Depot");
                CHECK(label_at(point(-20, -9)) == om.labels.end());
                REQUIRE(om.mission_target);
                CHECK(*om.mission_target
                      == interaction_position{
                          world.center.x() + 200, world.center.y() + 3, world.center.z()});
                CHECK(om.notes_title == "List Notes");
                // What the screen says about the mission.
                auto legend = std::vector<std::string>{
                    "Distance to active mission:", "200 tiles",
                    std::format("LEVEL {}, {}", world.center.z(),
                                overmap_ui::fmt_omt_coords(world.center))};
                // Only a game that was started or loaded, as by an earlier case, names its
                // dimension.
                if (const auto* const dimension = g->get_current_dimension_info()) {
                    legend.insert(legend.begin() + 2, dimension->world_type->name.translated());
                }
                CHECK(om.legend == legend);
                return run_action("TOGGLE_CITY_LABELS");
            }
            case 1:
                CHECK(om.labels.empty());
                return run_action("TOGGLE_OVERLAYS");
            case 2:
                // The marker is drawn only while the overlays are.
                CHECK_FALSE(om.mission_target);
                return run_action("QUIT");
            default:
                FAIL("the overmap outlived its quit");
                return run_action("QUIT");
        }
    });
    ui::omap::display();
    CHECK(step == 3);
}

TEST_CASE(
    "a map target in overmap squares says so whatever the mode of its map",
    "[overmap_screen][engine_client_component]") {
    const auto world = fixed_world{};
    const auto guard = screen_guard{};
    auto reads = 0;
    game_client::memory::set_input_provider([&](const int /*timeout*/) {
        ++reads;
        auto state = captured();
        auto stack = std::make_shared<std::vector<ec::screen_view>>(*state.stack);
        // The component is the copy's own, so that a mode other than `overmap` can be tried on it.
        auto& map = const_cast<ec::component&>(part(stack->back(), map_id));
        std::get<ec::map_body>(map.body).mode = "world";
        state.stack = std::move(stack);
        const auto top = json::parse(ec::serialize_boundary(state))["stack"].back();
        CHECK(top["root"]["children"][0]["target"]["unit"] == "omt");
        return run_action("QUIT");
    });
    ui::omap::display();
    CHECK(reads == 1);
}

TEST_CASE(
    "the overmap search publishes the result it points at and the cursor follows the next one",
    "[overmap_screen][engine_client_component]") {
    const auto world = fixed_world{};
    const auto guard = screen_guard{};
    ACTIVE_OVERMAP_BUFFER.add_note(world.center + point(3, 0), "Qzxv near");
    ACTIVE_OVERMAP_BUFFER.add_note(world.center + point(-6, 0), "Qzxv far");
    const auto stat_of = [](const ec::screen_view& screen, const std::string& key) {
        const auto& stats = body<ec::panel_body>(part(screen, "overmap:search")).stats;
        const auto found = std::ranges::find(stats, key, &ec::panel_stat::key);
        INFO(key);
        REQUIRE(found != stats.end());
        return *found;
    };
    auto step = 0;
    game_client::memory::set_input_provider([&](const int /*timeout*/) {
        const auto snapshot = game_client::current_interaction();
        if (snapshot.field) {
            auto input = game_client::input_command{};
            input.interaction = game_client::interaction_command{
                .input_id = snapshot.input_id,
                .operation = game_client::interaction_operation::fill,
                .target_id = snapshot.field->id,
                .value = "Qzxv",
                .submit = true};
            const auto result =
                game_client::resolve_input_command(input, game_client::memory::screen_size());
            REQUIRE(result.has_value());
            return *result;
        }
        const auto screen = ec::top_screen(captured());
        switch (step++) {
            case 0:
                return run_action("SEARCH");
            case 1:
                CHECK(screen.kind == "overmap_search");
                CHECK(stat_of(screen, "search").value == "Qzxv");
                CHECK(stat_of(screen, "result").value == "1");
                CHECK(stat_of(screen, "result").max == "2");
                CHECK(stat_of(screen, "direction").value == "3 E");
                return run_action("NEXT_TAB");
            case 2:
                CHECK(stat_of(screen, "result").value == "2");
                CHECK(stat_of(screen, "direction").value == "6 W");
                return run_action("CONFIRM");
            case 3: {
                const auto far = world.center + point(-6, 0);
                CHECK(cursor_of(screen) == interaction_position{far.x(), far.y(), far.z()});
                return run_action("QUIT");
            }
            default:
                FAIL("the overmap outlived its quit");
                return run_action("QUIT");
        }
    });
    ui::omap::display();
    CHECK(step == 4);
}

TEST_CASE(
    "the overmap editor publishes what it places and its rotation",
    "[overmap_screen][engine_client_component]") {
    const auto world = fixed_world{};
    const auto guard = screen_guard{};
    auto step = 0;
    auto placed = std::string{};
    game_client::memory::set_input_provider([&](const int /*timeout*/) {
        const auto snapshot = game_client::current_interaction();
        if (snapshot.context == "UILIST") {
            // The first terrain the editor offers.
            const auto first =
                std::ranges::find_if(snapshot.choices, &game_client::interaction_choice::enabled);
            REQUIRE(first != snapshot.choices.end());
            auto input = game_client::input_command{};
            input.interaction = game_client::interaction_command{
                .input_id = snapshot.input_id,
                .operation = game_client::interaction_operation::choose,
                .target_id = first->id};
            const auto result =
                game_client::resolve_input_command(input, game_client::memory::screen_size());
            REQUIRE(result.has_value());
            return *result;
        }
        const auto screen = ec::top_screen(captured());
        switch (step++) {
            case 0:
                return run_action("PLACE_TERRAIN");
            case 1: {
                CHECK(screen.kind == "overmap_editor");
                const auto& stats = body<ec::panel_body>(part(screen, "overmap_editor")).stats;
                const auto stat = [&](const std::string& key) {
                    const auto found = std::ranges::find(stats, key, &ec::panel_stat::key);
                    INFO(key);
                    REQUIRE(found != stats.end());
                    return *found;
                };
                placed = stat("place").value;
                CHECK_FALSE(placed.empty());
                CHECK(stat("place").label == "Place overmap terrain:");
                CHECK(stat("rotation").label.starts_with("Rotation: "));
                CHECK(stat("warning").tone == "bad");
                return run_action("QUIT");
            }
            case 2:
                return run_action("QUIT");
            default:
                FAIL("the overmap outlived its quit");
                return run_action("QUIT");
        }
    });
    ui::omap::display_editor();
    CHECK(step == 3);
}

/// Places a special with the editor. Checks that all tiles of it are on the map and known to the
/// player.
TEST_CASE("the overmap editor places a special", "[overmap_screen][engine_client_component]") {
    const auto world = fixed_world{};
    const auto guard = screen_guard{};
    auto step = 0;
    game_client::memory::set_input_provider([&](const int /*timeout*/) {
        auto snapshot = game_client::current_interaction();
        if (snapshot.context == "UILIST") {
            // The specials of the test data are the last ones.
            constexpr auto last = std::size_t{100};
            snapshot = game_client::current_interaction(
                {.offset = snapshot.choice_total - last, .limit = last});
            const auto special = std::ranges::find(
                snapshot.choices, "test_special_args", &game_client::interaction_choice::label);
            REQUIRE(special != snapshot.choices.end());
            auto input = game_client::input_command{};
            input.interaction = game_client::interaction_command{
                .input_id = snapshot.input_id,
                .operation = game_client::interaction_operation::choose,
                .target_id = special->id};
            const auto result =
                game_client::resolve_input_command(input, game_client::memory::screen_size());
            REQUIRE(result.has_value());
            return *result;
        }
        switch (step++) {
            case 0:
                return run_action("PLACE_SPECIAL");
            case 1:
                CHECK(ec::top_screen(captured()).kind == "overmap_editor");
                return run_action("CONFIRM");
            default:
                return run_action("QUIT");
        }
    });
    auto& buffer = ACTIVE_OVERMAP_BUFFER;
    const auto other = world.center + tripoint_east;
    buffer.set_seen(other, false);
    ui::omap::display_editor();
    CHECK(step == 3);
    CHECK(buffer.ter(world.center) == oter_id("test_special_args_a"));
    CHECK(buffer.ter(other) == oter_id("test_special_args_b"));
    CHECK(buffer.seen(other));
}

TEST_CASE(
    "the overmap screen names the zone it was asked to show",
    "[overmap_screen][engine_client_component]") {
    const auto world = fixed_world{};
    const auto guard = screen_guard{};
    zone_manager::reset_manager();
    const auto here = get_avatar().abs_pos();
    zone_manager::get_manager()
        .add("Stash", zone_type_id("LOOT_UNSORTED"), faction_id("your_followers"), false, true,
             here, here);
    const auto center = project_to<coords::omt>(here);
    game_client::memory::set_input_provider([&](const int /*timeout*/) {
        const auto screen = ec::top_screen(captured());
        const auto& legend = squares(screen).legend;
        CHECK(std::ranges::contains(legend, std::string("Zone: Stash")));
        return run_action("QUIT");
    });
    ui::omap::display_zones(center, center, 0);
    zone_manager::reset_manager();
}

/// The key on the overmap is how a player marks a path. The screen must show what the server took:
/// it takes no change while a save is open, so the player is told and the mark stays. After the
/// save the same key works again.
TEST_CASE("the overmap key marks a path", "[overmap_screen][notes][path]") {
    const auto world = fixed_world{};
    const auto guard = screen_guard{};
    auto* const saves = g->get_active_world();
    const auto end_save = on_out_of_scope([&] { saves->rollback_save_tx(); });
    auto step = 0;
    game_client::memory::set_input_provider([&](const int /*timeout*/) {
        const auto screen = ec::top_screen(captured());
        const auto shown = [&] { return toggle(screen, "TOGGLE_MARK_PATH").value; };
        switch (step++) {
            case 0:
                CHECK(shown() == "Off");
                return run_action("TOGGLE_MARK_PATH");
            case 1:
                CHECK(shown() == "On");
                CHECK(ACTIVE_OVERMAP_BUFFER.is_path(world.center));
                saves->start_save_tx();
                return run_action("TOGGLE_MARK_PATH");
            case 2:
                CHECK(client_screen_test::top_json().dump().contains(
                    "The path mark was not changed"));
                return input_event(KEY_ESCAPE, input_event_t::keyboard);
            case 3:
                CHECK(shown() == "On");
                saves->rollback_save_tx();
                return run_action("TOGGLE_MARK_PATH");
            case 4:
                CHECK(shown() == "Off");
                CHECK_FALSE(ACTIVE_OVERMAP_BUFFER.is_path(world.center));
                return run_action("QUIT");
            default:
                FAIL("the overmap outlived its quit");
                return run_action("QUIT");
        }
    });
    ui::omap::display();
    CHECK(step == 5);
}

/// A client can change a note while the screen is open, and the screen says so at once.
TEST_CASE("the overmap screen shows a note that a client sets", "[overmap_screen][notes]") {
    const auto world = fixed_world{};
    const auto guard = screen_guard{};
    const auto at = world.center + point(3, 0);
    ACTIVE_OVERMAP_BUFFER.delete_note(at);
    const auto cleanup = on_out_of_scope([&] { ACTIVE_OVERMAP_BUFFER.delete_note(at); });
    auto step = 0;
    game_client::memory::set_input_provider([&](const int /*timeout*/) {
        const auto screen = ec::top_screen(captured());
        const auto& notes = squares(screen).notes;
        if (step++ == 0) {
            CHECK(notes.empty());
            CHECK_FALSE(
                overmap_notes::apply({.dimension = {}, .at = at, .change = {{"set", "C:cache"}}}));
        } else {
            REQUIRE(notes.size() == 1);
            CHECK(notes.front().text == "cache");
        }
        return input_event(step < 2 ? KEY_F(5) : KEY_ESCAPE, input_event_t::keyboard);
    });
    ui::omap::display();
    CHECK(step == 2);
}
