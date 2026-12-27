#include "action.h"
#include "avatar.h"
#include "avatar_action.h"
#include "cached_options.h"
#include "calendar.h"
#include "cata_utility.h"
#include "catch/catch.hpp"
#include "character_functions.h"
#include "character_martial_arts.h"
#include "client_screen_support.h"
#include "craft/recipe_dictionary.h"
#include "crafting.h"
#include "cursesdef.h"
#include "cursesport.h"
#include "debug_menu.h"
#include "editmap.h"
#include "engine_client/engine_client_component.h"
#include "engine_client/engine_client_contract.h"
#include "engine_client/engine_client_event.h"
#include "engine_client/engine_client_panels.h"
#include "engine_client/engine_client_session.h"
#include "engine_client/engine_client_world.h"
#include "engine_client/game_session.h"
#include "engine_client/item_facts.h"
#include "engine_client/message_feed.h"
#include "engine_client/tile_description.h"
#include "engine_client/tile_parts.h"
#include "faction.h"
#include "fresh_world.h"
#include "game.h"
#include "game/gamemode.h"
#include "game/last_words.h"
#include "game/save_progress.h"
#include "game_client/client_command.h"
#include "game_client/client_input.h"
#include "game_client/client_interaction.h"
#include "game_client/client_memory.h"
#include "game_client/client_memory_scope.h"
#include "game_constants.h"
#include "gamemode_tutorial.h"
#include "iexamine.h"
#include "input.h"
#include "inventory_ui.h"
#include "item.h"
#include "item/drop_token.h"
#include "item_factory.h"
#include "itype.h"
#include "json.h"
#include "magic/magic.h"
#include "magic/magic_teleporter_list.h"
#include "magic/spellbook_callback.h"
#include "map/map.h"
#include "map/mapbuffer.h"
#include "map/mapdata.h"
#include "map/submap.h"
#include "map_helpers.h"
#include "mcp/mcp_session.h"
#include "messages.h"
#include "monster.h"
#include "npc.h"
#include "options.h"
#include "options_helpers.h"
#include "output.h"
#include "overmap/overmap_ui.h"
#include "overmap/overmapbuffer.h"
#include "player_activity.h"
#include "player_helpers.h"
#include "popup.h"
#include "ranged.h"
#include "recipe.h"
#include "rng.h"
#include "skill.h"
#include "state_helpers.h"
#include "string_input_popup.h"
#include "trap.h"
#include "ui.h"
#include "uistate.h"
#include "units/units_utility.h"
#include "utils/debug_test_support.h"
#include "utils/path_info.h"
#include "utils/string_utils.h"
#include "vehicle/vehicle.h"
#include "world.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <nlohmann/json.hpp>
#include <ranges>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <variant>
#include <vector>

namespace {

using client_screen_test::screen_guard;

auto resolve(game_client::interaction_command command) -> input_event {
    return client_screen_test::event_of({.interaction = std::move(command)});
}

auto current_boundary() -> engine_client::boundary_state {
    const auto state = engine_client::capture_boundary(
        {.epoch = "screen-test-epoch",
         .ready = {.phase = "waiting_for_input",
                   .game_ready = false,
                   .accepts_interaction_commands = true}});
    REQUIRE(state.has_value());
    return *state;
}

/// The screen input goes to, as a client reads it at this boundary.
/// The same screen as the wire carries it.
auto screen_wire() -> nlohmann::json {
    return nlohmann::json::parse(engine_client::serialize_boundary(current_boundary()))
        .at("stack")
        .back();
}

using client_screen_test::run_action;

/// The invoke a 0.2 client sends: the affordance with its arguments, as the screen's loop reads it.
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

/// A boundary of a game that takes input, with no 0.1 interaction beside the 0.2 screens.
auto stack_state() -> engine_client::boundary_state {
    return {
        .id = "boundary:test",
        .epoch = "epoch:test",
        .ready =
            {.phase = "waiting_for_input",
             .game_ready = true,
             .accepts_interaction_commands = true,
             .accepts_registered_actions = true},
        .interaction = std::nullopt,
        .frame = {.dim = "", .x = 100, .y = 200}};
}

/// The screen on top of the published 0.2 stack.
auto top_screen() -> nlohmann::json {
    return nlohmann::json::parse(engine_client::serialize_boundary(stack_state()))["stack"].back();
}

/// The weight and volume stats of the pickup list on top, by key.
auto pickup_stat(const std::string& key) -> nlohmann::json {
    for (const auto& stat : top_screen()["root"]["stats"]) {
        if (stat["key"].get<std::string>() == key) { return stat; }
    }
    return nlohmann::json::object();
}

/// The target the map of the screen on top shows: the aiming or the look cursor, as a client reads
/// it.
auto cursor_target() -> nlohmann::json {
    const auto screen = top_screen();
    REQUIRE(screen["root"]["id"] == "target");
    return screen["root"]["child"]["target"];
}
/// A square of the published target, in the bubble: the test boundary's frame is taken off.
auto bubble_at(const nlohmann::json& position) -> tripoint_bub_ms {
    return {position["x"].get<int>() - stack_state().frame.x,
            position["y"].get<int>() - stack_state().frame.y, position["z"].get<int>()};
}
/// Why the screen on top refuses to put its cursor on `to`; none when it takes the move.
auto refused_move(const tripoint_bub_ms& to) -> std::optional<engine_client::error> {
    const auto frame = stack_state().frame;
    const auto resolved = engine_client::resolve_invoke(
        stack_state(),
        {.affordance_id = "target:move",
         .args = {
             .pos = engine_client::position{
                 .dim = frame.dim, .x = to.x() + frame.x, .y = to.y() + frame.y, .z = to.z()}}});
    return resolved ? std::nullopt : std::optional{resolved.error()};
}
auto move_cursor(const tripoint_bub_ms& to) -> input_event {
    return invoke(
        "target:move",
        {.position = game_client::interaction_position{.x = to.x(), .y = to.y(), .z = to.z()}});
}
/// The screen on top at a terminal of 80x24 and at one of 200x60.
auto at_two_viewports() -> std::pair<std::string, std::string> {
    const auto saved_x = TERMX;
    const auto saved_y = TERMY;
    TERMX = 80;
    TERMY = 24;
    auto narrow = top_screen().dump();
    TERMX = 200;
    TERMY = 60;
    auto wide = top_screen().dump();
    TERMX = saved_x;
    TERMY = saved_y;
    return {std::move(narrow), std::move(wide)};
}

constexpr auto pickup_test_pos = tripoint_bub_ms{60, 60, 0};

auto clear_pickup_fixture_state() -> void {
    const auto previous_test_mode = test_mode;
    test_mode = true;
    clear_all_state();
    clear_character(get_avatar(), false);
    test_mode = previous_test_mode;
}

struct pickup_fixture_guard {
    explicit pickup_fixture_guard(const bool with_storage = true) {
        clear_pickup_fixture_state();
        auto& you = get_avatar();
        you.setpos(map_local_to_abs(get_map(), pickup_test_pos));
        you.set_moves(1000);
        if (with_storage) { you.worn.push_back(item::spawn("test_backpack")); }
        g->w_terrain = catacurses::newwin(21, 21, point_zero);
    }

    ~pickup_fixture_guard() {
        g->w_terrain = terrain;
        clear_pickup_fixture_state();
    }

private:
    /// A client acts only on squares the terrain window shows.
    catacurses::window terrain = g->w_terrain;
};

auto add_ground_item(const itype_id& id, const int charges = -1) -> item& {
    auto added = item::spawn(id, calendar::turn, charges);
    auto& result = *added;
    get_map().add_item(pickup_test_pos, std::move(added));
    return result;
}

auto ground_item_count(const itype_id& id) -> int {
    return std::ranges::count_if(get_map().i_at(pickup_test_pos), [&](const auto* candidate) {
        return candidate->typeId() == id;
    });
}

auto ground_charges(const itype_id& id) -> int {
    auto result = 0;
    for (const auto* candidate : get_map().i_at(pickup_test_pos)) {
        if (candidate->typeId() == id) { result += candidate->charges; }
    }
    return result;
}

auto finish_pickup_activity(avatar& you) -> void {
    REQUIRE(you.activity);
    REQUIRE(you.activity->id() == activity_id("ACT_PICKUP"));
    process_activity(you);
    REQUIRE_FALSE(you.activity);
}

class counting_callback final: public uilist_callback {
public:
    auto select(uilist* /*menu*/) -> void override { ++selections; }
    int selections = 0;
};

} // namespace

TEST_CASE("interaction_test_guard leaves a borrowed compositor intact", "[client][mcp]") {
    const auto outer = game_client::memory::scoped_state{};
    game_client::memory::resize(7, 3);
    catacurses::stdscr = catacurses::newwin(3, 7, point_zero);
    catacurses::mvwprintw(catacurses::stdscr, point_zero, "x");
    catacurses::wrefresh(catacurses::stdscr);
    const auto borrowed = catacurses::stdscr;
    {
        const auto guard = screen_guard{};
        CHECK(catacurses::stdscr.get<cata_cursesport::WINDOW>() != nullptr);
    }
    CHECK(game_client::memory::screen_size() == point(7, 3));
    CHECK(game_client::memory::snapshot().cells[0].text == "x");
    CHECK(catacurses::stdscr.get<cata_cursesport::WINDOW>()
          == borrowed.get<cata_cursesport::WINDOW>());
    CHECK(catacurses::stdscr.get<cata_cursesport::WINDOW>()->width == 7);
}
TEST_CASE("every native input read is a new input boundary", "[client][interaction][mcp]") {
    const auto guard = screen_guard{};
    auto context = input_context{"BOUNDARY_READS"};
    const auto rows = game_client::interaction_scope{
        context, [] {
            return game_client::interaction_snapshot{
                .kind = game_client::interaction_kind::choices, .choices = {{.id = "row"}}};
        }};
    const auto before = game_client::current_input_id();
    auto reads = std::vector<std::uint64_t>{};
    game_client::memory::set_input_provider([&](const int /*timeout*/) {
        reads.push_back(game_client::current_input_id());
        // No registered action: handle_input reads again.
        if (reads.size() == 1) { return input_event('x', input_event_t::keyboard); }
        return resolve(
            {.input_id = reads.back(),
             .operation = game_client::interaction_operation::choose,
             .target_id = "row"});
    });
    CHECK(context.handle_input() == "ANY_INPUT");
    REQUIRE(reads.size() == 2);
    CHECK(reads[0] != before);
    CHECK(reads[1] != reads[0]);
    REQUIRE(context.get_raw_input().interaction);
    CHECK(context.get_raw_input().interaction->target_id == "row");
}
TEST_CASE(
    "a choices page outside the row limits is refused before the screen is read",
    "[client][interaction][mcp][engine_client_contract]") {
    auto context = input_context{"PAGE_LIMITS"};
    const auto input = game_client::input_context_scope{context, "PAGE_LIMITS"};
    auto reads = 0;
    const auto rows = game_client::interaction_scope{
        context, [&] {
            ++reads;
            return game_client::interaction_snapshot{.choices = {{.id = "row"}}};
        }};
    for (const auto limit : {std::size_t{0}, std::size_t{201}}) {
        CAPTURE(limit);
        const auto page = engine_client::read_rows(
            {.epoch = "epoch:limits",
             .boundary_id = "boundary:limits",
             .component_id = "list:choices",
             .limit = limit},
            {.id = "boundary:limits", .epoch = "epoch:limits"});
        REQUIRE_FALSE(page);
        CHECK(page.error() == engine_client::error::resource_limit);
    }
    CHECK(reads == 0);
}
TEST_CASE(
    "the map offers Options as an action of its own", "[client][interaction][mcp][main_menu]") {
    const auto ctxt = get_default_mode_input_context();
    const auto actions = ctxt.get_registered_actions_copy();
    CHECK(std::ranges::find(actions, "open_options") != actions.end());
    CHECK(ctxt.get_action_name("open_options") == "Options");
}
TEST_CASE(
    "the map offers zoom to a client that draws the map itself",
    "[client][interaction][mcp][zoom]") {
    const auto ctxt = get_default_mode_input_context();
    const auto actions = ctxt.get_registered_actions_copy();
    for (const auto* const action : {"zoom_in", "zoom_out"}) {
        CAPTURE(action);
        CHECK(std::ranges::find(actions, action) != actions.end());
        // The client zooms its own map on the key the engine names for the action.
        CHECK(ctxt.keys_bound_to(action)
              == std::vector<char>{std::string_view(action) == "zoom_in" ? 'z' : 'Z'});
    }
}
TEST_CASE("real uilist publishes each printable entry hotkey", "[client][interaction][mcp]") {
    const auto guard = screen_guard{};
    auto menu = uilist{};
    menu.title = "Hotkeys";
    menu.entries.emplace_back(10, true, 'e', "explicit");
    menu.entries.emplace_back(20, true, 300, "unprintable");
    menu.entries.emplace_back(30, true, -1, "none");
    auto observed = game_client::interaction_snapshot{};
    game_client::memory::set_input_provider([&](const int /*timeout*/) {
        observed = game_client::current_interaction();
        return resolve({
            .input_id = observed.input_id,
            .operation = game_client::interaction_operation::cancel,
        });
    });

    menu.query();

    REQUIRE(observed.choices.size() == 3);
    CHECK(observed.choices[0].hotkey == "e");
    CHECK(observed.choices[1].hotkey.empty());
    CHECK(observed.choices[2].hotkey == "1");
}
TEST_CASE(
    "the in-game main menu names the engine action of each entry", "[client][interaction][mcp]") {
    const auto guard = screen_guard{};
    auto observed = game_client::interaction_snapshot{};
    game_client::memory::set_input_provider([&](const int /*timeout*/) {
        observed = game_client::current_interaction();
        return resolve({
            .input_id = observed.input_id,
            .operation = game_client::interaction_operation::cancel,
        });
    });

    handle_main_menu();

    const auto options = std::ranges::
        find(observed.choices, "open_options", &game_client::interaction_choice::action_id);
    REQUIRE(options != observed.choices.end());
    CHECK(options->label == "Options");
}
TEST_CASE("real uilist exposes filtered effective choices", "[client][interaction][mcp]") {
    const auto guard = screen_guard{};
    auto menu = uilist{};
    menu.title = "Live list";
    menu.allow_disabled = false;
    menu.entries.emplace_back(10, true, MENU_AUTOASSIGN, "show enabled", "first description");
    menu.entries.emplace_back(20, false, MENU_AUTOASSIGN, "show disabled", "blocked");
    menu.entries.emplace_back(30, true, MENU_AUTOASSIGN, "hidden", "filtered");
    menu.set_filter("show");
    auto callback = counting_callback{};
    menu.callback = &callback;
    auto observed = game_client::interaction_snapshot{};
    auto stale_error = std::string{};
    auto disabled_error = std::string{};
    game_client::memory::set_input_provider([&](const int /*timeout*/) {
        observed = game_client::current_interaction();
        REQUIRE(observed.structured);
        REQUIRE(observed.choices.size() == 2);
        const auto disabled = std::ranges::
            find(observed.choices, false, &game_client::interaction_choice::selectable);
        REQUIRE(disabled != observed.choices.end());
        const auto disabled_result = game_client::resolve_interaction_command({
            .input_id = observed.input_id,
            .operation = game_client::interaction_operation::choose,
            .target_id = disabled->id,
        });
        REQUIRE_FALSE(disabled_result);
        disabled_error = disabled_result.error();
        const auto stale = game_client::resolve_interaction_command({
            .input_id = observed.input_id + 1,
            .operation = game_client::interaction_operation::choose,
            .target_id = observed.choices.front().id,
        });
        REQUIRE_FALSE(stale);
        stale_error = stale.error();
        return resolve({
            .input_id = observed.input_id,
            .operation = game_client::interaction_operation::choose,
            .target_id = observed.choices.front().id,
        });
    });

    menu.query();

    CHECK(menu.ret == 10);
    CHECK(observed.choices.front().description == "first description");
    CHECK(disabled_error.starts_with("disabled:"));
    CHECK(stale_error.starts_with("stale:"));
    CHECK(callback.selections > 0);
}
TEST_CASE(
    "real query popup supports semantic choice acknowledgement and cancel",
    "[client][interaction][mcp]") {
    const auto guard = screen_guard{};
    SECTION("option") {
        game_client::memory::set_input_provider([&](const int /*timeout*/) {
            const auto snapshot = game_client::current_interaction();
            REQUIRE(snapshot.choices.size() == 2);
            const auto choice = std::ranges::
                find(snapshot.choices, "YES", &game_client::interaction_choice::action_id);
            REQUIRE(choice != snapshot.choices.end());
            return resolve({
                .input_id = snapshot.input_id,
                .operation = game_client::interaction_operation::choose,
                .target_id = choice->id,
            });
        });
        const auto result =
            query_popup()
                .context("YESNO")
                .message("%s", "Continue?")
                .option("YES")
                .option("NO")
                .query();
        CHECK(result.action == "YES");
    }
    SECTION("acknowledgement") {
        game_client::memory::set_input_provider([&](const int /*timeout*/) {
            const auto snapshot = game_client::current_interaction();
            REQUIRE(snapshot.choices.size() == 1);
            CHECK(snapshot.choices.front().action_id == "ANY_INPUT");
            CHECK(snapshot.choices.front().description.empty());
            CHECK(snapshot.choices.front().label == "Press any key");
            CHECK(snapshot.any_key_choice_id == snapshot.choices.front().id);
            // The key the player presses is the field's; the message is said once, by the popup.
            REQUIRE(snapshot.field.has_value());
            CHECK(snapshot.field->type == "key");
            CHECK(snapshot.field->label.empty());
            return resolve({
                .input_id = snapshot.input_id,
                .operation = game_client::interaction_operation::choose,
                .target_id = snapshot.choices.front().id,
            });
        });
        const auto result = query_popup().message("%s", "Notice").allow_anykey(true).query();
        CHECK(result.action == "ANY_INPUT");
    }
    SECTION("a popup that only closes offers OK") {
        game_client::memory::set_input_provider([&](const int /*timeout*/) {
            const auto snapshot = game_client::current_interaction();
            REQUIRE(snapshot.choices.size() == 1);
            CHECK(snapshot.choices.front().action_id == "QUIT");
            CHECK(snapshot.choices.front().description.empty());
            CHECK(snapshot.choices.front().label == "OK");
            return resolve({
                .input_id = snapshot.input_id,
                .operation = game_client::interaction_operation::choose,
                .target_id = snapshot.choices.front().id,
            });
        });
        const auto result = query_popup().message("%s", "Done").allow_cancel(true).query();
        CHECK(result.action == "QUIT");
    }
    SECTION("cancel") {
        game_client::memory::set_input_provider([&](const int /*timeout*/) {
            const auto snapshot = game_client::current_interaction();
            REQUIRE(snapshot.allow_cancel);
            return resolve({
                .input_id = snapshot.input_id,
                .operation = game_client::interaction_operation::cancel,
            });
        });
        const auto result =
            query_popup()
                .context("YESNO")
                .message("%s", "Cancel?")
                .option("YES")
                .allow_cancel(true)
                .query();
        CHECK(result.action == "QUIT");
    }
}
TEST_CASE(
    "real string popup validates replacement fields and submit state",
    "[client][interaction][mcp]") {
    const auto guard = screen_guard{};
    auto reads = 0;
    auto numeric_error = std::string{};
    auto length_error = std::string{};
    game_client::memory::set_input_provider([&](const int /*timeout*/) {
        const auto snapshot = game_client::current_interaction();
        REQUIRE(snapshot.field);
        CHECK(snapshot.field->type == "integer");
        CHECK(snapshot.field->max_length == 4);
        if (reads++ == 0) {
            const auto invalid_numeric = game_client::resolve_interaction_command({
                .input_id = snapshot.input_id,
                .operation = game_client::interaction_operation::fill,
                .target_id = snapshot.field->id,
                .value = "1x",
                .submit = true,
            });
            REQUIRE_FALSE(invalid_numeric);
            numeric_error = invalid_numeric.error();
            const auto invalid_length = game_client::resolve_interaction_command({
                .input_id = snapshot.input_id,
                .operation = game_client::interaction_operation::fill,
                .target_id = snapshot.field->id,
                .value = "12345",
                .submit = true,
            });
            REQUIRE_FALSE(invalid_length);
            length_error = invalid_length.error();
            for (const auto* wide : {"\xED\x95\x9C", "\xEF\xBC\x91"}) {
                const auto invalid_unicode = game_client::resolve_interaction_command({
                    .input_id = snapshot.input_id,
                    .operation = game_client::interaction_operation::fill,
                    .target_id = snapshot.field->id,
                    .value = wide,
                    .submit = true,
                });
                REQUIRE_FALSE(invalid_unicode);
                CHECK(invalid_unicode.error().starts_with("invalid:"));
            }
            return resolve({
                .input_id = snapshot.input_id,
                .operation = game_client::interaction_operation::fill,
                .target_id = snapshot.field->id,
                .value = "-12",
                .submit = false,
            });
        }
        CHECK(snapshot.field->value == "-12");
        return resolve({
            .input_id = snapshot.input_id,
            .operation = game_client::interaction_operation::fill,
            .target_id = snapshot.field->id,
            .value = "42",
            .submit = true,
        });
    });
    auto popup = string_input_popup{};
    const auto value =
        popup.title("Number").text("0").max_length(4).only_digits(true).query_string();
    CHECK(value == "42");
    CHECK(popup.confirmed());
    CHECK_FALSE(popup.canceled());
    CHECK(reads == 2);
    CHECK(numeric_error.starts_with("invalid:"));
    CHECK(length_error.starts_with("invalid:"));

    game_client::memory::set_input_provider([&](const int /*timeout*/) {
        const auto snapshot = game_client::current_interaction();
        return resolve({
            .input_id = snapshot.input_id,
            .operation = game_client::interaction_operation::cancel,
        });
    });
    auto canceled = string_input_popup{};
    CHECK(canceled.text("unchanged").query_string().empty());
    CHECK(canceled.canceled());
}
TEST_CASE("the last words are asked on a screen that says who died", "[client][interaction][mcp]") {
    const auto guard = screen_guard{};
    auto asked = game_client::interaction_snapshot{};
    game_client::memory::set_input_provider([&](const int /*timeout*/) {
        asked = game_client::current_interaction();
        return resolve({
            .input_id = asked.input_id,
            .operation = game_client::interaction_operation::fill,
            .target_id = asked.field->id,
            .value = "Tell them.",
            .submit = true,
        });
    });

    const auto words = query_last_words(
        {.name = "Kestrel", .survived = 1_days + 2_hours + 3_minutes, .kills = 5});

    CHECK(words == "Tell them.");
    CHECK(asked.title == "Last Words:");
    CHECK(asked.message == "In memory of: Kestrel\nSurvived: 1d 2h 3m\nKills: 5");
}

TEST_CASE(
    "real target UI moves the cursor by invoke and holds a move beyond the range at its end",
    "[client][interaction][target][mcp]") {
    clear_all_state();
    const auto cleanup = on_out_of_scope([]() { clear_all_state(); });
    const auto guard = screen_guard{};
    build_test_map(ter_id("t_floor"));
    auto& you = get_avatar();
    const auto source = you.bub_pos();
    const auto visible = source + tripoint(2, 0, 0);
    const auto barrier = source + tripoint(4, 0, 0);
    const auto hidden = source + tripoint(5, 0, 0);
    spawn_test_monster("mon_zombie", visible);
    spawn_test_monster("mon_zombie", hidden);
    REQUIRE(get_map().ter_set(barrier, ter_id("t_wall")));
    get_map().invalidate_map_cache(0);
    get_map().build_map_cache(0, true);
    get_map().update_visibility_cache(0);
    REQUIRE(you.sees(visible));
    REQUIRE_FALSE(you.sees(hidden));
    auto rock = item::spawn("rock");
    auto reads = 0;
    game_client::memory::set_input_provider([&](const int /*timeout*/) {
        const auto target = cursor_target();
        const auto range = target["range"].get<int>();
        const auto step = reads++;
        if (step == 0) {
            CHECK(bubble_at(target["source"]) == source);
            // The line of fire is published square by square up to the cursor, the source left out.
            const auto line = target["trajectory"];
            REQUIRE_FALSE(line.empty());
            CHECK(bubble_at(line.back()) == bubble_at(target["current"]));
            CHECK(std::ranges::none_of(line, [&](const nlohmann::json& at) {
                return bubble_at(at) == source;
            }));
            const auto has_candidate = [&](const tripoint_bub_ms& at) {
                return std::ranges::any_of(target["candidates"], [&](const nlohmann::json& entry) {
                    return bubble_at(entry["position"]) == at;
                });
            };
            CHECK(has_candidate(visible));
            CHECK_FALSE(has_candidate(hidden));
            const auto stats = top_screen()["root"]["stats"];
            const auto reported = std::ranges::find_if(stats, [](const nlohmann::json& stat) {
                return stat["key"] == "range";
            });
            REQUIRE(reported != stats.end());
            CHECK((*reported)["max"].get<std::string>() == std::to_string(range));
            const auto [narrow, wide] = at_two_viewports();
            CHECK(narrow == wide);
            // A square beyond the range is taken, as the native mouse takes it.
            CHECK(refused_move(source + tripoint(range + 1, 0, 0)) == std::nullopt);
            return move_cursor(source + tripoint(range + 3, 0, 0));
        }
        if (step == 1) {
            // The cursor stops on the farthest square in range.
            CHECK(bubble_at(target["current"]) == source + tripoint(range, 0, 0));
            return move_cursor(source + tripoint_east);
        }
        CHECK(bubble_at(target["current"]) == source + tripoint_east);
        CHECK(target["distance"] == 1);
        REQUIRE(target["trajectory"].size() == 1);
        CHECK(bubble_at(target["trajectory"].front()) == source + tripoint_east);
        return run_action("FIRE");
    });

    const auto trajectory = target_handler::mode_throw(you, *rock, false);
    REQUIRE_FALSE(trajectory.empty());
    CHECK(trajectory.back() == source + tripoint_east);
}
TEST_CASE(
    "semantic targeting retains the normal neutral attack confirmation",
    "[client][interaction][target][mcp]") {
    clear_all_state();
    const auto cleanup = on_out_of_scope([]() { clear_all_state(); });
    const auto guard = screen_guard{};
    build_test_map(ter_id("t_floor"));
    auto& you = get_avatar();
    const auto npc_position = you.bub_pos() + tripoint_east;
    auto& bystander = spawn_npc(npc_position, "test_talker");
    bystander.set_attitude(NPCATT_NULL);
    get_map().invalidate_map_cache(0);
    get_map().build_map_cache(0, true);
    get_map().update_visibility_cache(0);
    REQUIRE(you.sees(bystander));
    auto rock = item::spawn("rock");
    auto reads = 0;
    game_client::memory::set_input_provider([&](const int /*timeout*/) {
        if (reads++ == 0) {
            const auto target = cursor_target();
            const auto candidate =
                std::ranges::find_if(target["candidates"], [&](const nlohmann::json& entry) {
                    return bubble_at(entry["position"]) == npc_position;
                });
            REQUIRE(candidate != target["candidates"].end());
            CHECK((*candidate)["creature"] == true);
            return move_cursor(npc_position);
        }
        if (reads == 2) {
            CHECK(bubble_at(cursor_target()["current"]) == npc_position);
            return run_action("FIRE");
        }
        if (reads == 3) {
            const auto snapshot = game_client::current_interaction();
            REQUIRE(snapshot.kind == game_client::interaction_kind::choices);
            CHECK(snapshot.message.contains("Really attack"));
            const auto no = std::ranges::
                find(snapshot.choices, "NO", &game_client::interaction_choice::action_id);
            REQUIRE(no != snapshot.choices.end());
            return resolve({
                .input_id = snapshot.input_id,
                .operation = game_client::interaction_operation::choose,
                .target_id = no->id,
            });
        }
        // The question is answered: the target screen is the top again, and QUIT leaves it.
        CHECK(top_screen()["root"]["id"] == "target");
        return run_action("QUIT");
    });

    CHECK(target_handler::mode_throw(you, *rock, false).empty());
}

TEST_CASE(
    "debugmsg reaches an engine client as a structured interaction with its text",
    "[client][interaction][debug_prompt][mcp]") {
    const auto guard = screen_guard{};
    const auto debug = debug_test_support::scoped_state{};
    auto authority = engine_client::session{};
    auto published = std::string{};
    auto reads = 0;
    game_client::memory::set_input_provider([&](const int /*timeout*/) {
        REQUIRE(++reads == 1);
        REQUIRE(authority.publish_boundary());
        const auto current = authority.current();
        REQUIRE(current);
        const auto wire = engine_client::serialize_snapshot(*current);
        REQUIRE(wire);
        published = wire->header;
        for (const auto& part : wire->parts) { published += part; }
        const auto snapshot = game_client::current_interaction();
        const auto found = std::ranges::find(
            snapshot.choices, std::string("Continue"), &game_client::interaction_choice::label);
        REQUIRE(found != snapshot.choices.end());
        return resolve({
            .input_id = snapshot.input_id,
            .operation = game_client::interaction_operation::choose,
            .target_id = found->id,
        });
    });
    debugmsg("wire path marker %d", 4217);
    CHECK(reads == 1);
    CHECK(published.contains("DEBUG_MSG"));
    CHECK(published.contains("wire path marker 4217"));
    CHECK(published.contains("Continue"));
    CHECK(published.contains("Ignore"));
}
TEST_CASE(
    "a schema id is the same in every build, as replays recorded elsewhere compare it",
    "[client][interaction][mcp]") {
    const auto context = input_context("SCHEMA_PIN");
    const auto input = game_client::input_context_scope(context, "SCHEMA_PIN");
    const auto interaction = game_client::interaction_scope(context, [] {
        return game_client::interaction_snapshot{
            .kind = game_client::interaction_kind::choices,
            .choices = {{.id = "yes", .label = "Yes"}},
        };
    });
    CHECK(game_client::current_interaction().schema_id == "1b1c25a14a0818af");
}
TEST_CASE("semantic count bounds include an optional minimum", "[client][interaction][mcp]") {
    const auto context = input_context("COUNT_BOUNDS");
    const auto input = game_client::input_context_scope(context, "COUNT_BOUNDS");
    auto minimum = std::optional<std::uint64_t>{};
    const auto interaction = game_client::interaction_scope(context, [&] {
        return game_client::interaction_snapshot{
            .kind = game_client::interaction_kind::choices,
            .choices = {{
                .id = "bounded",
                .label = "Bounded",
                .selected_count = minimum.value_or(0),
                .minimum_count = minimum,
                .available_count = 50,
            }},
            .allow_set_count = true,
        };
    });

    const auto inventory = game_client::current_interaction();
    CHECK(game_client::resolve_interaction_command({
        .input_id = inventory.input_id,
        .operation = game_client::interaction_operation::set_count,
        .target_id = "bounded",
        .count = 0,
    }));
    minimum = 1;
    const auto crafting = game_client::current_interaction();
    CHECK(crafting.schema_id != inventory.schema_id);
    for (const auto count : {std::uint64_t{1}, std::uint64_t{50}}) {
        CHECK(game_client::resolve_interaction_command({
            .input_id = crafting.input_id,
            .operation = game_client::interaction_operation::set_count,
            .target_id = "bounded",
            .count = count,
        }));
    }
    for (const auto count : {std::uint64_t{0}, std::uint64_t{51}}) {
        const auto result = game_client::resolve_interaction_command({
            .input_id = crafting.input_id,
            .operation = game_client::interaction_operation::set_count,
            .target_id = "bounded",
            .count = count,
        });
        REQUIRE_FALSE(result);
        CHECK(result.error().starts_with("invalid:"));
    }
}
TEST_CASE(
    "interaction providers do not leak into nested raw contexts", "[client][interaction][mcp]") {
    const auto outer = input_context("OUTER_INTERACTION");
    const auto inner = input_context("INNER_RAW");
    const auto outer_input = game_client::input_context_scope(outer, "OUTER_INTERACTION");
    const auto outer_interaction = game_client::interaction_scope(outer, [] {
        return game_client::interaction_snapshot{
            .kind = game_client::interaction_kind::choices,
            .choices = {{.id = "outer", .label = "Outer"}},
        };
    });
    CHECK(game_client::current_interaction().structured);

    REQUIRE_THROWS_AS(
        [&] {
            const auto inner_input = game_client::input_context_scope(inner, "INNER_RAW");
            CHECK_FALSE(game_client::current_interaction().structured);
            throw std::runtime_error("nested failure");
        }(),
        std::runtime_error);

    CHECK(game_client::current_interaction().structured);
    CHECK(game_client::current_interaction().choices.front().id == "outer");
}
TEST_CASE(
    "look around moves its cursor by invoke, refuses a square outside the map and leaves on QUIT",
    "[client][interaction][look][mcp]") {
    clear_map();
    auto& you = get_avatar();
    clear_character(you, false);
    const auto guard = screen_guard{};
    auto reads = 0;
    auto cursor = tripoint_bub_ms{};
    game_client::memory::set_input_provider([&](const int /*timeout*/) {
        const auto target = cursor_target();
        CHECK(target["status"] == "look");
        CHECK_FALSE(target.contains("trajectory"));
        CHECK(top_screen()["role"] == "dialog");
        cursor = bubble_at(target["current"]);
        switch (reads++) {
            case 0:
                return run_action("RIGHT");
            // The map the game holds starts at 0; a square before it is refused, one on it is not.
            case 1:
                CHECK(refused_move({-5, you.bub_pos().y(), you.bub_pos().z()})
                      == engine_client::error::invalid_arguments);
                CHECK(refused_move({0, you.bub_pos().y(), you.bub_pos().z()}) == std::nullopt);
                return run_action("QUIT");
            default:
                FAIL("the look screen stays after QUIT");
                return run_action("QUIT");
        }
    });
    auto center = you.bub_pos();
    const auto result = g->look_around(false, center, center, false, false, false);
    CHECK_FALSE(result.position);
    REQUIRE(reads == 2);
    CHECK(cursor == tripoint_bub_ms(you.bub_pos().x() + 1, you.bub_pos().y(), you.bub_pos().z()));
}
TEST_CASE(
    "look around moves only its cursor to a pointed square, as the native mouse does",
    "[client][interaction][look][mcp]") {
    clear_map();
    auto& you = get_avatar();
    clear_character(you, false);
    const auto guard = screen_guard{};
    const auto pointed = you.bub_pos() + tripoint(3, 2, 0);
    auto reads = 0;
    auto cursor = tripoint_bub_ms{};
    auto offset = tripoint_rel_ms{};
    game_client::memory::set_input_provider([&](const int /*timeout*/) {
        cursor = bubble_at(cursor_target()["current"]);
        offset = you.view_offset;
        return reads++ == 0 ? move_cursor(pointed) : run_action("QUIT");
    });
    auto center = you.bub_pos();
    g->look_around(false, center, center, false, false, false);
    REQUIRE(reads == 2);
    CHECK(cursor == pointed);
    CHECK(offset == tripoint_rel_ms());
}
TEST_CASE(
    "look around tells what is on the cursor square fact by fact, wherever it moves",
    "[client][interaction][look][mcp]") {
    clear_map();
    auto& you = get_avatar();
    clear_character(you, false);
    const auto guard = screen_guard{};
    auto reads = 0;
    game_client::memory::set_input_provider([&](const int /*timeout*/) {
        const auto target = cursor_target();
        CHECK(target["status"] == "look");
        // The square under the cursor, as the mouse view describes it too.
        const auto cursor = bubble_at(target["current"]);
        const auto expected = engine_client::tile_parts(cursor);
        REQUIRE(target["parts"].size() == expected.size());
        for (const auto index : std::views::iota(std::size_t{0}, expected.size())) {
            CHECK(target["parts"][index]["kind"].get<std::string>() == expected[index].kind);
            CHECK(target["parts"][index]["text"].get<std::string>() == expected[index].text);
            CHECK(target["parts"][index].value("id", "") == expected[index].id);
        }
        CHECK_FALSE(target.contains("description"));
        const auto [narrow, wide] = at_two_viewports();
        CHECK(narrow == wide);
        if (reads++ == 0) {
            CHECK(cursor == you.bub_pos());
            return run_action("RIGHT");
        }
        CHECK(cursor == you.bub_pos() + tripoint_east);
        CHECK(target["distance"] == 1);
        return run_action("QUIT");
    });
    auto center = you.bub_pos();
    g->look_around(false, center, center, false, false, false);
    CHECK(reads == 2);
}

namespace {
auto part_of_kind(const nlohmann::json& parts, const std::string& kind) -> nlohmann::json {
    for (const auto& part : parts) {
        if (part["kind"].get<std::string>() == kind) { return part; }
    }
    return nullptr;
}
} // namespace
TEST_CASE(
    "the map editor tells its cursor square by id and number, toggles its view and moves by invoke",
    "[client][interaction][editmap][mcp]") {
    clear_map();
    auto& you = get_avatar();
    clear_character(you, false);
    const auto guard = screen_guard{};
    const auto restore_view = restore_on_out_of_scope<bool>(uistate.editmap_nsa_viewmode);
    uistate.editmap_nsa_viewmode = false;
    const auto start = you.bub_pos();
    auto reads = 0;
    game_client::memory::set_input_provider([&](const int /*timeout*/) {
        const auto target = cursor_target();
        CHECK(target["status"] == "editmap");
        CHECK(top_screen()["role"] == "dialog");
        const auto terrain = part_of_kind(target["parts"], "terrain");
        REQUIRE(terrain.is_object());
        const auto& floor = get_map().ter(bubble_at(target["current"])).obj();
        CHECK(terrain["id"].get<std::string>() == floor.id.str());
        CHECK(terrain["values"]["move_cost"] == floor.movecost);
        switch (reads++) {
            case 0:
                CHECK(bubble_at(target["current"]) == start);
                CHECK(pickup_stat("show_all")["value"] == "Off");
                return run_action("EDITMAP_SHOW_ALL");
            case 1:
                CHECK(pickup_stat("show_all")["value"] == "On");
                CHECK(pickup_stat("show_all")["tone"] == "good");
                return move_cursor(start + tripoint(2, 0, 0));
            default:
                CHECK(bubble_at(target["current"]) == start + tripoint(2, 0, 0));
                return run_action("QUIT");
        }
    });
    auto edit = editmap{};
    edit.edit();
    CHECK(reads == 3);
}
TEST_CASE(
    "the map editor menus open from its screen and give it back",
    "[client][interaction][editmap][mcp]") {
    clear_map();
    auto& you = get_avatar();
    clear_character(you, false);
    get_map().add_item(you.bub_pos(), item::spawn("rock"));
    const auto guard = screen_guard{};
    const auto menus = std::vector<std::pair<std::string, std::string>>{
        {"EDIT_TERRAIN", "EDITMAP_FEATURE"},
        {"EDIT_FIELDS", "EDIT_FIELDS"},
        {"EDIT_ITEMS", "EDIT_ITEMS"},
        {"EDIT_OVERMAP", "EDIT_MAPGEN"}};
    auto reads = 0;
    game_client::memory::set_input_provider([&](const int /*timeout*/) {
        const auto index = static_cast<std::size_t>(reads++ / 2);
        if (reads % 2 == 1) {
            CHECK(cursor_target()["status"] == "editmap");
            return run_action(index == menus.size() ? "QUIT" : menus[index].first);
        }
        const auto snapshot = game_client::current_interaction();
        CHECK(snapshot.context == menus[index].second);
        CHECK(snapshot.choices.size() > 1);
        return resolve(
            {.input_id = snapshot.input_id,
             .operation = game_client::interaction_operation::cancel});
    });
    auto edit = editmap{};
    edit.edit();
    CHECK(reads == static_cast<int>(menus.size()) * 2 + 1);
}
TEST_CASE(
    "the map editor shape and retarget screens move their cursor by invoke",
    "[client][interaction][editmap][mcp]") {
    clear_map();
    auto& you = get_avatar();
    clear_character(you, false);
    const auto guard = screen_guard{};
    // The shape and retarget screens pan the view to their cursor; the editor that opens them puts
    // it back.
    const auto restore_offset = restore_on_out_of_scope<tripoint_rel_ms>(you.view_offset);
    const auto start = you.bub_pos();
    auto edit = editmap{};
    edit.target = edit.origin = start;
    edit.target_list = {start};
    auto reads = 0;
    game_client::memory::set_input_provider([&](const int /*timeout*/) {
        const auto target = cursor_target();
        switch (reads++) {
            case 0:
                CHECK(target["status"] == "editmap_shape_resize");
                return move_cursor(start + tripoint(2, 1, 0));
            case 1:
                CHECK(bubble_at(target["current"]) == start + tripoint(2, 1, 0));
                return run_action("EDITMAP_MOVE");
            case 2:
                CHECK(target["status"] == "editmap_shape_move");
                return move_cursor(start + tripoint(4, 1, 0));
            default:
                CHECK(bubble_at(target["current"]) == start + tripoint(4, 1, 0));
                return run_action("CONFIRM");
        }
    });
    const auto shape_size = edit.select_shape(editmap_rect);
    CHECK(reads == 4);
    CHECK(edit.target == start + tripoint(4, 1, 0));
    CHECK(edit.origin == start + tripoint_rel_ms(2, 0, 0));
    CHECK(shape_size > 1);

    // The retarget moves in whole map squares and keeps the old target when it is left.
    edit.target = start;
    const auto east = start + tripoint(24, 0, 0);
    reads = 0;
    game_client::memory::set_input_provider([&](const int /*timeout*/) {
        const auto target = cursor_target();
        CHECK(target["status"] == "editmap_retarget");
        if (reads++ == 0) { return move_cursor(east); }
        CHECK(bubble_at(target["current"]) == east);
        return run_action("QUIT");
    });
    edit.mapgen_retarget();
    CHECK(reads == 2);
    CHECK(edit.target == start);
}

namespace {
/// The marks of `role` on a published target.
auto marks_of(const nlohmann::json& target, const std::string& role)
    -> std::vector<nlohmann::json> {
    const auto marks = target.value("marks", nlohmann::json::array());
    return marks | std::views::filter([&](const auto& mark) {
               return mark["role"].template get<std::string>() == role;
           })
         | std::ranges::to<std::vector>();
}
/// The squares a mark lists, in the bubble and sorted.
auto squares_of(const nlohmann::json& mark) -> std::vector<tripoint_bub_ms> {
    auto squares =
        mark["squares"] | std::views::transform(bubble_at) | std::ranges::to<std::vector>();
    std::ranges::sort(squares, std::less{});
    return squares;
}
/// The map editor's target as its screen in the stack publishes it, wherever that screen is.
auto editmap_target() -> nlohmann::json {
    const auto stack = nlohmann::json::parse(
        engine_client::serialize_boundary(stack_state()))["stack"];
    const auto screen = std::ranges::find_if(stack, [](const auto& screen) {
        return screen.value("kind", "") == "editmap";
    });
    REQUIRE(screen != stack.end());
    return (*screen)["root"]["child"]["target"];
}
} // namespace
TEST_CASE(
    "the map editor shape screen publishes the selected squares",
    "[client][interaction][editmap][mcp]") {
    clear_map();
    auto& you = get_avatar();
    clear_character(you, false);
    const auto guard = screen_guard{};
    // The shape and retarget screens pan the view to their cursor; the editor that opens them puts
    // it back.
    const auto restore_offset = restore_on_out_of_scope<tripoint_rel_ms>(you.view_offset);
    const auto start = you.bub_pos();
    auto edit = editmap{};
    edit.target = edit.origin = start;
    edit.target_list = {start};
    auto reads = 0;
    game_client::memory::set_input_provider([&](const int /*timeout*/) {
        const auto target = cursor_target();
        if (reads++ == 0) {
            const auto marks = marks_of(target, "selection");
            REQUIRE(marks.size() == 1);
            CHECK(squares_of(marks.front()) == std::vector{start});
            return move_cursor(start + tripoint(2, 2, 0));
        }
        const auto marks = marks_of(target, "selection");
        REQUIRE(marks.size() == 1);
        auto expected = std::vector<tripoint_bub_ms>{};
        for (const auto dx : std::views::iota(0, 3)) {
            for (const auto dy : std::views::iota(0, 3)) {
                expected.push_back(start + tripoint(dx, dy, 0));
            }
        }
        CHECK(squares_of(marks.front()) == expected);
        CHECK_FALSE(marks.front().contains("rect"));
        CHECK(marks_of(target, "omt_border").empty());
        return run_action("CONFIRM");
    });
    CHECK(edit.select_shape(editmap_rect_filled) == 9);
    CHECK(reads == 2);
}
TEST_CASE(
    "the map editor mapgen retarget publishes the border of the targeted map square",
    "[client][interaction][editmap][mcp]") {
    clear_map();
    auto& you = get_avatar();
    clear_character(you, false);
    const auto guard = screen_guard{};
    // The shape and retarget screens pan the view to their cursor; the editor that opens them puts
    // it back.
    const auto restore_offset = restore_on_out_of_scope<tripoint_rel_ms>(you.view_offset);
    const auto start = you.bub_pos();
    const auto east = start + tripoint(24, 0, 0);
    auto edit = editmap{};
    edit.target = edit.origin = start;
    edit.target_list = {start};
    auto reads = 0;
    game_client::memory::set_input_provider([&](const int /*timeout*/) {
        if (reads++ == 0) { return move_cursor(east); }
        const auto target = cursor_target();
        const auto borders = marks_of(target, "omt_border");
        REQUIRE(borders.size() == 1);
        const auto& rect = borders.front()["rect"];
        CHECK(bubble_at(rect["min"]) == east + tripoint(1 - SEEX, 1 - SEEY, 0));
        CHECK(bubble_at(rect["max"]) == east + tripoint(SEEX, SEEY, 0));
        CHECK_FALSE(borders.front().contains("squares"));
        CHECK(marks_of(target, "selection").empty());
        return run_action("QUIT");
    });
    edit.mapgen_retarget();
    CHECK(reads == 2);
}
TEST_CASE(
    "the map editor publishes the mapgen stamp and its border under the preview",
    "[client][interaction][editmap][mcp]") {
    clear_map();
    auto& you = get_avatar();
    clear_character(you, false);
    const auto guard = screen_guard{};
    auto reads = 0;
    auto omt_target = tripoint_bub_ms{};
    game_client::memory::set_input_provider([&](const int /*timeout*/) {
        const auto snapshot = game_client::current_interaction();
        switch (reads++) {
            case 0:
                return run_action("EDIT_OVERMAP");
            case 1: {
                CHECK(snapshot.context == "EDIT_MAPGEN");
                const auto target = editmap_target();
                omt_target = bubble_at(target["current"]);
                const auto borders = marks_of(target, "omt_border");
                REQUIRE(borders.size() == 1);
                CHECK(bubble_at(borders.front()["rect"]["min"])
                      == omt_target + tripoint(1 - SEEX, 1 - SEEY, 0));
                CHECK(bubble_at(borders.front()["rect"]["max"])
                      == omt_target + tripoint(SEEX, SEEY, 0));
                CHECK(marks_of(target, "stamp").empty());
                // The first overmap terrain the list offers; the null terrain before it is
                // disabled.
                const auto oter = std::ranges::
                    find_if(snapshot.choices, &game_client::interaction_choice::enabled);
                REQUIRE(oter != snapshot.choices.end());
                return resolve(
                    {.input_id = snapshot.input_id,
                     .operation = game_client::interaction_operation::choose,
                     .target_id = oter->id});
            }
            case 2: {
                CHECK(snapshot.context == "MAPGEN_PREVIEW");
                const auto target = editmap_target();
                const auto stamps = marks_of(target, "stamp");
                REQUIRE(stamps.size() == 1);
                CHECK(bubble_at(stamps.front()["rect"]["min"])
                      == omt_target + tripoint(-SEEX, -SEEY, 0));
                CHECK(bubble_at(stamps.front()["rect"]["max"])
                      == omt_target + tripoint(1 + SEEX, 1 + SEEY, 0));
                CHECK(marks_of(target, "omt_border").size() == 1);
                return resolve(
                    {.input_id = snapshot.input_id,
                     .operation = game_client::interaction_operation::cancel});
            }
            case 3:
                CHECK(snapshot.context == "EDIT_MAPGEN");
                CHECK(marks_of(editmap_target(), "stamp").empty());
                return resolve(
                    {.input_id = snapshot.input_id,
                     .operation = game_client::interaction_operation::cancel});
            default:
                // Back on the editor, the border the mapgen targeted is what the edits apply to.
                CHECK(cursor_target()["status"] == "editmap");
                CHECK(marks_of(cursor_target(), "selection").size() == 1);
                CHECK(marks_of(cursor_target(), "omt_border").empty());
                return run_action("QUIT");
        }
    });
    auto edit = editmap{};
    edit.edit();
    CHECK(reads == 5);
}
TEST_CASE(
    "an invoke names its affordance and its arguments and needs no native widget",
    "[client][interaction][mcp]") {
    const auto guard = screen_guard{};
    auto ctxt = input_context{"INVOKE_TEST"};
    const auto invoke = [&](game_client::interaction_event event) {
        event.operation = game_client::interaction_operation::invoke;
        return game_client::validate_interaction_event(ctxt, event);
    };
    // No interaction is bound to the context: the screen runs the affordance itself.
    CHECK(invoke({.target_id = "aim:move", .arguments = game_client::interaction_arguments{}}));
    CHECK(invoke(
        {.target_id = "aim:move",
         .arguments = game_client::interaction_arguments{.pane = "pane:right"}}));
    CHECK_FALSE(invoke({.arguments = game_client::interaction_arguments{}}));
    CHECK_FALSE(invoke({.target_id = "aim:move"}));
    CHECK_FALSE(invoke(
        {.target_id = "aim:move", .value = "x", .arguments = game_client::interaction_arguments{}}));
    CHECK_FALSE(invoke(
        {.target_id = "aim:move", .count = 1, .arguments = game_client::interaction_arguments{}}));
    CHECK_FALSE(game_client::validate_interaction_event(
        ctxt,
        {.operation = game_client::interaction_operation::choose,
         .schema_id = "schema",
         .target_id = "entry:1",
         .arguments = game_client::interaction_arguments{}}));
}
TEST_CASE(
    "a choice editor accepts only values of its own type and range",
    "[client][interaction][settings][mcp]") {
    const auto guard = screen_guard{};
    auto ctxt = input_context{"EDITOR_TEST"};
    const auto editor = [](std::string type, std::string value) {
        return game_client::interaction_editor{.type = std::move(type), .value = std::move(value)};
    };
    auto number = editor("integer", "5");
    number.minimum = 0;
    number.maximum = 10;
    auto real = editor("float", "0.5");
    real.minimum = 0;
    real.maximum = 1.5;
    auto text = editor("text", "");
    text.max_length = 3;
    auto select = editor("select", "a");
    select.values = {{.id = "a", .label = "A"}, {.id = "b", .label = "B"}};
    const auto scope = game_client::interaction_scope(ctxt, [&]() {
        return game_client::interaction_snapshot{
            .kind = game_client::interaction_kind::choices,
            .choices =
                {
                    {.id = "flag", .label = "Flag", .editor = editor("bool", "true")},
                    {.id = "mode", .label = "Mode", .editor = select},
                    {.id = "count", .label = "Count", .editor = number},
                    {.id = "ratio", .label = "Ratio", .editor = real},
                    {.id = "name", .label = "Name", .editor = text},
                    {.id = "locked",
                     .label = "Locked",
                     .selectable = false,
                     .editor = editor("bool", "false")},
                    {.id = "plain", .label = "Plain"},
                },
            .field = game_client::interaction_field{.id = "key", .type = "key"},
        };
    });
    const auto active = game_client::input_context_scope(ctxt, "EDITOR_TEST");
    const auto schema = game_client::current_interaction().schema_id;
    const auto fill = [&](const std::string& id, const std::string& value) {
        return game_client::validate_interaction_event(
            ctxt,
            {.operation = game_client::interaction_operation::fill,
             .schema_id = schema,
             .target_id = id,
             .value = value,
             .submit = true});
    };

    CHECK(fill("flag", "false"));
    CHECK_FALSE(fill("flag", "False"));
    CHECK(fill("mode", "b"));
    CHECK_FALSE(fill("mode", "c"));
    CHECK(fill("count", "0"));
    CHECK(fill("count", "10"));
    CHECK_FALSE(fill("count", "11"));
    CHECK_FALSE(fill("count", "-1"));
    CHECK_FALSE(fill("count", "2.5"));
    CHECK_FALSE(fill("count", ""));
    CHECK(fill("ratio", "1.5"));
    CHECK_FALSE(fill("ratio", "1.51"));
    CHECK_FALSE(fill("ratio", "nan"));
    CHECK(fill("name", "abc"));
    CHECK_FALSE(fill("name", "abcd"));
    CHECK_FALSE(fill("locked", "true"));
    CHECK_FALSE(fill("plain", "x"));
    CHECK(fill("key", "F9"));
    CHECK(fill("key", "="));
    CHECK_FALSE(fill("key", "no such key"));
}
namespace {

/// The first snapshot of the menu the callable opens; the menu is cancelled right after.
template <typename Open>
auto first_menu_snapshot(Open&& open) -> game_client::interaction_snapshot {
    auto observed = std::vector<game_client::interaction_snapshot>{};
    game_client::memory::set_input_provider([&](const int /*timeout*/) {
        observed.push_back(game_client::current_interaction({.limit = 1000}));
        return resolve({
            .input_id = observed.back().input_id,
            .operation = game_client::interaction_operation::cancel,
        });
    });
    open();
    REQUIRE_FALSE(observed.empty());
    return observed.front();
}

auto selected_entry(const game_client::interaction_snapshot& snapshot)
    -> const game_client::interaction_choice& {
    const auto row = std::ranges::find_if(snapshot.choices, [](const auto& choice) {
        return choice.id.starts_with("entry:") && choice.selected;
    });
    REQUIRE(row != snapshot.choices.end());
    return *row;
}

} // namespace

TEST_CASE(
    "real martial art style menu publishes the selected style's info window",
    "[client][interaction][mcp][uilist_panel]") {
    clear_all_state();
    const auto guard = screen_guard{};
    auto& you = get_avatar();

    const auto snapshot = first_menu_snapshot([&]() { you.martial_arts_data->pick_style(you); });

    const auto& row = selected_entry(snapshot);
    INFO(row.label << ": " << row.description);
    // the panel behind the "more info" key, not only the one-line style summary
    CHECK(row.description.find("can be used with all weapons") != std::string::npos);
    CHECK(row.description.find("arm block") != std::string::npos);
    // the entry's own description and the style panel are two blocks, not one run-on sentence
    CHECK(row.description.find("kicking.\n--\n") != std::string::npos);
}
TEST_CASE(
    "real translocator menu publishes the selected gate's distance",
    "[client][interaction][mcp][uilist_panel]") {
    clear_all_state();
    const auto guard = screen_guard{};
    auto& you = get_avatar();
    const auto restore = on_out_of_scope([&you]() {
        you.translocators = pimpl<teleporter_list>();
    });
    const auto target = you.abs_omt_pos() + point(3, 0);
    auto data = std::istringstream{string_format(
        R"({"known_teleporters":[{"position":[%d,%d,%d],"name":"north gate"}]})", target.x(),
        target.y(), target.z())};
    auto in = JsonIn{data};
    you.translocators->deserialize(in);

    const auto snapshot = first_menu_snapshot([&]() { you.translocators->translocate({}); });

    const auto& row = selected_entry(snapshot);
    INFO(row.label << ": " << row.description);
    CHECK(row.description.find("Distance: 3") != std::string::npos);
}
TEST_CASE(
    "real spellbook menu publishes the selected spell's info without an entry description",
    "[client][interaction][mcp][uilist_panel]") {
    clear_all_state();
    const auto guard = screen_guard{};

    const auto snapshot = first_menu_snapshot([]() {
        auto callback = spellbook_callback{};
        callback.add_spell(spell_id("test_spell_pew"));
        auto menu = uilist{};
        menu.callback = &callback;
        menu.entries.emplace_back("test_spell_pew");
        menu.query();
    });

    const auto& row = selected_entry(snapshot);
    INFO(row.label << ": " << row.description);
    CHECK(row.description.find("Difficulty") != std::string::npos);
    // no entry description, so no leading separator
    CHECK_FALSE(row.description.starts_with("\n--"));
}
TEST_CASE(
    "an item operation picks up or drops the stack a row names",
    "[client][interaction][mcp][engine_client_contract]") {
    const auto guard = pickup_fixture_guard{};
    auto& you = get_avatar();
    for (const auto _ : std::views::iota(0, 3)) { add_ground_item(itype_id("test_1kg_cube")); }
    add_ground_item(itype_id("test_2x4"));
    const auto ground_id = [&](const std::string& name) {
        const auto stacks = engine_client::world::item_stacks(get_map(), you);
        const auto row = std::ranges::find(stacks.ground, name, [](const auto& stack) {
            return stack.row.appearance.id.value_or("");
        });
        REQUIRE(row != stacks.ground.end());
        return row->row.id;
    };
    const auto test_1kg_cube = ground_id("test_1kg_cube");

    SECTION("a row id names the row's place in its list") {
        CHECK(test_1kg_cube == "item:@g:0");
        CHECK(ground_id("test_2x4") == "item:@g:1");
        you.i_add(item::spawn("test_2x4"));
        const auto stacks = engine_client::world::item_stacks(get_map(), you);
        REQUIRE_FALSE(stacks.inventory.empty());
        CHECK(stacks.inventory.back().row.id
              == "item:@u:" + std::to_string(stacks.inventory.size() - 1));
    }
    SECTION("a ground row stands for its equal items") {
        const auto stack = engine_client::item_operation_stack(
            {.item_id = test_1kg_cube, .count = 3});
        REQUIRE(stack);
        CHECK(stack->items.size() == 3);
        CHECK(stack->row.count == 3);
        CHECK(test_1kg_cube != ground_id("test_2x4"));
    }
    SECTION("an unknown row, a row of the other list and a count past the stack name nothing") {
        CHECK_FALSE(engine_client::item_operation_stack({.item_id = "item:none", .count = 1}));
        CHECK_FALSE(engine_client::item_operation_stack({.item_id = test_1kg_cube, .count = 4}));
        CHECK_FALSE(engine_client::item_operation_stack(
            {.verb = engine_client::item_verb::drop, .item_id = test_1kg_cube, .count = 1}));
    }
    SECTION("pickup moves only the asked count to the avatar") {
        engine_client::run_item_operation({.item_id = test_1kg_cube, .count = 2});
        finish_pickup_activity(you);
        CHECK(ground_item_count(itype_id("test_1kg_cube")) == 1);
        CHECK(ground_item_count(itype_id("test_2x4")) == 1);
        CHECK(you.amount_of(itype_id("test_1kg_cube")) == 2);
    }
    SECTION("drop puts the asked count of a carried stack on the ground") {
        for (const auto _ : std::views::iota(0, 3)) { you.i_add(item::spawn("test_1kg_cube")); }
        const auto stacks = engine_client::world::item_stacks(get_map(), you);
        const auto carried = std::ranges::find(stacks.inventory, "carried", [](const auto& stack) {
            return stack.row.slot.value_or("");
        });
        REQUIRE(carried != stacks.inventory.end());
        const auto before = ground_item_count(itype_id("test_1kg_cube"));
        engine_client::run_item_operation(
            {.verb = engine_client::item_verb::drop, .item_id = carried->row.id, .count = 2});
        REQUIRE(you.activity);
        process_activity(you);
        CHECK(ground_item_count(itype_id("test_1kg_cube")) == before + 2);
    }
}
/// What the facts say of an item nested in another, of a gun without a strap, of weights under a
/// gram and in the player's units.
TEST_CASE(
    "item facts place a nested item, cover nothing for a bare gun and word the player's units",
    "[client][interaction][mcp][engine_client_contract]") {
    const auto guard = pickup_fixture_guard{};
    auto& you = get_avatar();
    const auto facts = [&](item& thing) { return engine_client::facts_of(you, {&thing}); };

    add_ground_item(itype_id("test_backpack"));
    auto& pack = **get_map().i_at(you.bub_pos()).begin();
    pack.put_in(item::spawn("test_2x4"));
    CHECK(facts(*pack.contents.all_items_top().front()).slot == "ground");

    // A row is always of an item that lies somewhere.
    CHECK(facts(add_ground_item(itype_id("test_shotgun"))).covers.empty());

    auto& speck = add_ground_item(itype_id("test_half_gram"));
    CHECK(engine_client::facts_of(you, std::vector<item*>(10, &speck)).weight_g == 5);

    const auto pounds = override_option("USE_METRIC_WEIGHTS", "lbs");
    const auto cups = override_option("VOLUME_UNITS", "c");
    const auto worded = facts(pack);
    CHECK(worded.weight_text.ends_with(" lbs"));
    CHECK(worded.volume_text.ends_with(" c"));
    CHECK(worded.storage_text.ends_with(" c"));
    CHECK(engine_client::carry_load_of(you).volume_text.ends_with(" c"));
}

/// Each row offers its verbs, and wear, take off, wield and drop act on it as their keys do.
TEST_CASE(
    "an item operation wears, takes off, wields and drops the row it names",
    "[client][interaction][mcp][engine_client_contract]") {
    using engine_client::item_verb;
    const auto guard = pickup_fixture_guard{};
    auto& you = get_avatar();
    add_ground_item(itype_id("test_longshirt"));
    const auto row = [&] {
        auto stacks = engine_client::world::item_stacks(get_map(), you);
        std::ranges::copy(stacks.ground, std::back_inserter(stacks.inventory));
        const auto found =
            std::ranges::find(stacks.inventory, "test_longshirt", [](const auto& stack) {
                return stack.row.appearance.id.value_or("");
            });
        REQUIRE(found != stacks.inventory.end());
        return found->row;
    };
    const auto run = [&](const item_verb verb) {
        const auto moves = you.moves;
        REQUIRE(engine_client::run_item_operation({.verb = verb, .item_id = row().id}));
        CHECK(you.moves < moves);
    };

    CHECK(row().actions == std::vector<std::string>{"pickup", "wield", "wear"});
    CHECK_FALSE(
        engine_client::item_operation_stack({.verb = item_verb::take_off, .item_id = row().id}));
    run(item_verb::wear);
    CHECK(row().slot == "worn");
    CHECK(row().actions == std::vector<std::string>{"take_off", "drop"});
    run(item_verb::take_off);
    CHECK(row().slot == "carried");
    CHECK(row().actions == std::vector<std::string>{"drop", "wield", "wear"});
    run(item_verb::wield);
    CHECK(row().slot == "wielded");
    CHECK(row().actions == std::vector<std::string>{"unwield", "drop"});
    run(item_verb::unwield);
    CHECK(row().slot == "carried");
    run(item_verb::wield);
    REQUIRE(engine_client::run_item_operation({.verb = item_verb::drop, .item_id = row().id}));
    process_activity(you);
    CHECK(row().slot == std::nullopt);
}
TEST_CASE(
    "an item operation counts a row of a charges item in charges",
    "[client][interaction][mcp][engine_client_contract]") {
    const auto guard = pickup_fixture_guard{};
    auto& you = get_avatar();
    const auto bits = itype_id("test_platinum_bit");
    const auto row = [&](const bool carried) {
        const auto stacks = engine_client::world::item_stacks(get_map(), you);
        const auto& rows = carried ? stacks.inventory : stacks.ground;
        const auto found = std::ranges::find(rows, bits.str(), [](const auto& stack) {
            return stack.row.appearance.id.value_or("");
        });
        REQUIRE(found != rows.end());
        return found->row;
    };

    SECTION("pickup takes the asked charges of a ground row, up to the charges it holds") {
        add_ground_item(bits, 30);
        const auto ground = row(false);
        CHECK(ground.count == 30);
        CHECK(engine_client::item_operation_stack({.item_id = ground.id, .count = 30}));
        CHECK_FALSE(engine_client::item_operation_stack({.item_id = ground.id, .count = 31}));
        engine_client::run_item_operation({.item_id = ground.id, .count = 12});
        finish_pickup_activity(you);
        CHECK(ground_charges(bits) == 18);
        CHECK(you.charges_of(bits) == 12);
    }
    SECTION("drop of the whole carried row puts every charge on the ground") {
        you.i_add(item::spawn(bits, calendar::turn, 30));
        const auto carried = row(true);
        CHECK(carried.count == 30);
        engine_client::run_item_operation(
            {.verb = engine_client::item_verb::drop, .item_id = carried.id, .count = 30});
        REQUIRE(you.activity);
        process_activity(you);
        CHECK(ground_charges(bits) == 30);
        CHECK(you.charges_of(bits) == 0);
    }
    SECTION("drop of part of a carried row puts that many charges on the ground") {
        you.i_add(item::spawn(bits, calendar::turn, 30));
        engine_client::run_item_operation(
            {.verb = engine_client::item_verb::drop, .item_id = row(true).id, .count = 10});
        REQUIRE(you.activity);
        process_activity(you);
        CHECK(ground_charges(bits) == 10);
        CHECK(you.charges_of(bits) == 20);
    }
}
namespace {

/// `game::handle_action` is private; the explicit instantiation reaches the native dispatch without
/// changing the game's headers, as map_perception_bionics_boundary_test.cpp does.
struct handle_action_member {
    using type = auto (game::*)() -> bool;
    friend auto native_member(handle_action_member) -> type;
};
template <typename Tag, typename Tag::type Member> struct native_test_member {
    friend auto native_member(Tag /*tag*/) -> typename Tag::type { return Member; }
};
struct mode_member {
    using type = std::unique_ptr<special_game> game::*;
    friend auto native_member(mode_member) -> type;
};
template struct native_test_member<handle_action_member, &game::handle_action>;
template struct native_test_member<mode_member, &game::gamemode>;

auto handle_action() -> bool {
    // The native loop has a game mode by the time it reads input; the one made here goes with the
    // call.
    auto& mode = g.get()->*native_member(mode_member{});
    const auto made = !mode;
    if (made) { mode = std::make_unique<special_game>(); }
    const auto restore = on_out_of_scope([&] {
        if (made) { mode.reset(); }
    });
    return (g.get()->*native_member(handle_action_member{}))();
}

} // namespace

namespace {

auto tile_ids(const tripoint_bub_ms& at) -> std::vector<std::string> {
    return engine_client::tile_actions(at) | std::views::transform(&engine_client::tile_action::id)
         | std::ranges::to<std::vector>();
}

auto absolute(const tripoint_bub_ms& at) -> engine_client::position {
    return engine_client::world::position_at(at);
}

/// Brings what the avatar sees up to date after the map or the avatar changed.
auto look_again() -> void {
    auto& here = get_map();
    get_avatar().recalc_sight_limits();
    here.build_map_cache(0, true);
    here.update_visibility_cache(0);
}

/// The action one click takes on a square; empty for none.
auto default_of(const tripoint_bub_ms& at) -> std::string {
    const auto actions = engine_client::tile_actions(at);
    const auto found = std::ranges::find_if(actions, &engine_client::tile_action::primary);
    return found == actions.end() ? std::string{} : found->id;
}

auto offers(const tripoint_bub_ms& at, const std::string& id) -> bool {
    return std::ranges::contains(tile_ids(at), id);
}

/// Whether the square lists the native action `id` as out of reach; the list names it by its label.
auto blocks(const tripoint_bub_ms& at, const std::string& id) -> bool {
    return std::ranges::contains(
        engine_client::blocked_tile_actions(at),
        get_default_mode_input_context().get_action_name(id),
        &engine_client::blocked_action::label);
}

/// Terrain that hides a creature of medium size from everyone who is not beside it.
auto hiding_place() -> ter_id {
    const auto& all = ter_t::get_all();
    const auto found = std::ranges::find_if(all, [](const auto& terrain) {
        return terrain.has_flag("HIDE_PLACE") && terrain.has_flag("TRANSPARENT")
            && terrain.examine == &iexamine::none;
    });
    REQUIRE(found != all.end());
    return found->id;
}

/// A tank that gives out whatever liquid it was filled with, so its description reads its
/// variables.
auto universal_tank() -> furn_id {
    const auto& all = furn_t::get_all();
    const auto found = std::ranges::find_if(all, [](const auto& furniture) {
        const auto& grid = furniture.fluid_grid;
        return grid && grid->role == fluid_grid_role::tank && grid->allow_output
            && grid->universal_liquids;
    });
    REQUIRE(found != all.end());
    return found->id;
}

/// Mounting takes the rider to the horse, so the avatar steps aside for it first.
auto ride_horse_at(const tripoint_bub_ms& at) -> void {
    auto& you = get_avatar();
    you.setpos(at + tripoint_south);
    you.mount_creature(spawn_test_monster("mon_horse", at));
    REQUIRE(you.is_mounted());
    REQUIRE(you.bub_pos() == at);
}

/// What describing a square must leave as it was.
struct read_trace {
    std::size_t messages = 0;
    unsigned int random = 0;
    int moves = 0;
    time_point turn;
    tripoint_bub_ms place;
    auto operator==(const read_trace&) const -> bool = default;
};
auto trace_now() -> read_trace {
    const auto feed = Messages::feed_since({});
    const auto& you = get_avatar();
    return {
        .messages = static_cast<std::size_t>(std::ranges::fold_left(
            feed, 0, [](const int sum, const auto& entry) { return sum + entry.count; })),
        .random = rng_peek(),
        .moves = you.moves,
        .turn = calendar::turn,
        .place = you.bub_pos()};
}

/// The whole description a client gets of `at`, by the read that serves it.
auto describe(const tripoint_bub_ms& at) -> engine_client::tile_description {
    const auto epoch = std::string{"epoch:test"};
    const auto result = engine_client::describe_tile(
        {.epoch = epoch,
         .boundary_id = engine_client::live_boundary_of(epoch),
         .target = absolute(at)},
        epoch);
    REQUIRE(result);
    return *result;
}

/// As the controller delivers a command: the session validates the operation at the native
/// boundary, then hands the game what it validated.
auto deliver(const engine_client::command_operation& operation)
    -> std::expected<input_event, engine_client::error> {
    auto& session = engine_client::process_session();
    REQUIRE(session.publish_boundary());
    const auto current = session.current();
    REQUIRE(current);
    REQUIRE(session.submit({
        .epoch = session.epoch(),
        .expect = {.revision = current->at.revision, .boundary_id = current->value.interaction.id},
        .operation = operation,
    }));
    const auto native = session.prepare_input(game_client::memory::screen_size());
    if (!native) { return std::unexpected(native.error()); }
    const auto event =
        game_client::resolve_input_command(*native, game_client::memory::screen_size());
    REQUIRE(event);
    return session.delivered(*event);
}

struct vehicle_parts {
    bool controls = false;
    bool horn = false;
    bool door = false;
};

/// A one-square vehicle on `at` with the given parts on its frame.
auto place_vehicle(const tripoint_bub_ms& at, const vehicle_parts& parts) -> void {
    auto& here = get_map();
    auto* const veh = here.add_vehicle(vproto_id("none"), at, 0_degrees, 0, 0);
    REQUIRE(veh != nullptr);
    const auto install = [&](const char* part) {
        REQUIRE(veh->install_part(tripoint_mnt_veh::zero(), vpart_id(part), true) >= 0);
    };
    install("frame_vertical");
    if (parts.controls) { install("controls"); }
    if (parts.horn) { install("test_horn"); }
    if (parts.door) { install("door"); }
    here.add_vehicle_to_cache(veh);
}

auto logged(const std::string& text) -> bool {
    return std::ranges::contains(Messages::feed_since({}), text, &Messages::feed_entry::text);
}

/// Has the map view take one native action.
auto run_map_action(const std::string& id) -> void {
    const auto running = game_session::running();
    const auto cleanup = on_out_of_scope([&] {
        game_client::memory::set_input_provider({});
        game_session::set_running(running);
    });
    game_session::set_running(true);
    game_client::memory::set_input_provider([&](const int /*timeout*/) { return run_action(id); });
    handle_action();
}

/// Runs one turn in which the client takes the tile action `id` on `at`, with the activity it
/// starts; `then` answers every later read, numbered from 1.
auto run_tile_action(
    const std::string& id, const tripoint_bub_ms& at,
    const std::function<auto(int)->input_event>& then) -> void {
    const auto running = game_session::running();
    const auto cleanup = on_out_of_scope([&] {
        game_client::memory::set_input_provider({});
        game_session::set_running(running);
    });
    game_session::set_running(true);
    engine_client::process_session().replace_world();
    auto reads = 0;
    game_client::memory::set_input_provider([&](const int /*timeout*/) {
        if (reads++ > 0) { return then(reads - 1); }
        const auto event = deliver(
            engine_client::tile_operation{.action_id = id, .target = absolute(at)});
        REQUIRE(event);
        return *event;
    });
    handle_action();
    // As the game loop goes on: an aim, for one, runs as the activity the action started.
    if (auto& you = get_avatar(); you.activity) { you.activity->do_turn(you); }
}

} // namespace

TEST_CASE(
    "an item operation the game reads counts its moves as a key's action does",
    "[client][interaction][mcp][engine_client_contract]") {
    const auto guard = screen_guard{};
    const auto fixture = pickup_fixture_guard(false);
    auto& you = get_avatar();
    add_ground_item(itype_id("test_longshirt"));
    const auto shirt = engine_client::world::item_stacks(get_map(), you).ground.front().row.id;

    const auto running = game_session::running();
    const auto cleanup = on_out_of_scope([&] {
        game_client::memory::set_input_provider({});
        game_session::set_running(running);
    });
    game_session::set_running(true);
    engine_client::process_session().replace_world();
    game_client::memory::set_input_provider([&](const int /*timeout*/) {
        const auto event = deliver(
            engine_client::item_operation{.verb = engine_client::item_verb::wear, .item_id = shirt});
        REQUIRE(event);
        return *event;
    });
    you.moves = 1000;
    you.movecounter = 0;
    handle_action();

    CHECK(you.moves < 1000);
    CHECK(you.movecounter == 1000 - you.moves);
}

TEST_CASE(
    "the character sheet is read as a panel without opening it",
    "[client][interaction][mcp][engine_client_contract]") {
    const auto guard = screen_guard{};
    const auto panel = [](const std::string& name, const std::string& row) {
        return engine_client::panel_view({.panel = name, .row = row});
    };
    const auto moves = get_avatar().moves;

    const auto sheet = panel("character", "skill:melee");
    REQUIRE(sheet);
    CHECK(sheet->screen_id == "panel:character");
    CHECK(sheet->affordances.empty());
    CHECK(sheet->focus_row == "skill:melee");
    CHECK(get_avatar().moves == moves);
    // A client asks for a tab by the tab's own id, and is shown that tab at its first line.
    const auto tab = panel("character", "encumbrance");
    REQUIRE(tab);
    CHECK(tab->focus_row.starts_with("part:"));
    CHECK_FALSE(panel("inventory", ""));
    CHECK(engine_client::decode_panel_request(R"({"epoch":"e","panel":"character"})"));
    CHECK_FALSE(engine_client::decode_panel_request(R"({"epoch":"e"})"));
}

TEST_CASE(
    "a square offers the actions the avatar can take on it now",
    "[client][interaction][mcp][engine_client_contract][tile_action]") {
    const auto guard = screen_guard{};
    const auto fixture = pickup_fixture_guard(false);
    auto& here = get_map();
    const auto east = pickup_test_pos + tripoint_east;
    const auto far_away = pickup_test_pos + tripoint(6, 0, 0);

    SECTION("a closed door opens, an open one closes, and neither works from afar") {
        // At midnight, as the avatar makes out what is beside it in any light.
        set_time(calendar::turn_zero);
        REQUIRE(here.ter_set(east, ter_id("t_door_c")));
        look_again();
        CHECK(offers(east, "open"));
        CHECK_FALSE(offers(east, "close"));
        REQUIRE(here.ter_set(east, ter_id("t_door_o")));
        look_again();
        CHECK(engine_client::tile_parts(east).front().kind == "location");
        CHECK(offers(east, "close"));
        CHECK_FALSE(offers(east, "open"));
        REQUIRE(here.ter_set(far_away, ter_id("t_door_c")));
        CHECK_FALSE(offers(far_away, "open"));
    }
    SECTION("items are picked up underfoot and beside, not from afar") {
        here.add_item(pickup_test_pos, item::spawn("test_1kg_cube"));
        here.add_item(east, item::spawn("test_1kg_cube"));
        here.add_item(far_away, item::spawn("test_1kg_cube"));
        look_again();
        CHECK(offers(pickup_test_pos, "pickup"));
        CHECK(offers(east, "pickup"));
        CHECK_FALSE(offers(far_away, "pickup"));
    }
    SECTION(
        "every square can be looked at; walking is offered for any square but the avatar's own") {
        set_time(calendar::turn_zero + 12_hours);
        look_again();
        CHECK(offers(far_away, "look"));
        CHECK(offers(pickup_test_pos + tripoint(3, 0, 0), "travel"));
        CHECK(offers(pickup_test_pos, "look"));
        CHECK_FALSE(offers(pickup_test_pos, "travel"));
        CHECK_FALSE(offers(far_away, "open"));
        CHECK_FALSE(offers(far_away, "close"));
        CHECK_FALSE(offers(far_away, "attack"));
    }
    SECTION("a monster beside the avatar is attacked, and shot at only with a gun") {
        look_again();
        spawn_test_monster("mon_zombie", east);
        look_again();
        CHECK(offers(east, "attack"));
        CHECK_FALSE(offers(east, "fire"));
        get_avatar().wield(item::spawn("glock_19", calendar::start_of_cataclysm, 0));
        CHECK(offers(east, "fire"));
        CHECK_FALSE(offers(pickup_test_pos, "attack"));
    }
    SECTION("a driver is offered no step and no route, as the native mouse steers nothing") {
        set_time(calendar::turn_zero + 12_hours);
        look_again();
        spawn_test_monster("mon_zombie", east);
        look_again();
        auto& you = get_avatar();
        const auto driving = on_out_of_scope([&] { you.controlling_vehicle = false; });
        you.controlling_vehicle = true;
        CHECK_FALSE(offers(east, "attack"));
        CHECK_FALSE(offers(pickup_test_pos + tripoint(3, 0, 0), "travel"));
        CHECK(offers(east, "look"));
    }
    SECTION("a person is talked to only within the range the native chat lists") {
        set_time(calendar::turn_zero + 12_hours);
        const auto near = pickup_test_pos + tripoint(SEEX * 2, 0, 0);
        const auto far = pickup_test_pos + tripoint(0, SEEX * 2 + 1, 0);
        spawn_npc(near, "test_talker");
        spawn_npc(far, "test_talker");
        look_again();
        REQUIRE(get_avatar().sees(far));
        CHECK(offers(near, "talk"));
        CHECK_FALSE(offers(far, "talk"));
    }
    SECTION(
        "a hostile person beside the avatar is attacked as moving into it does; a peaceful one is "
        "not") {
        set_time(calendar::turn_zero + 12_hours);
        const auto west = pickup_test_pos + tripoint_west;
        auto& foe = spawn_npc(east, "test_talker");
        foe.set_attitude(NPCATT_KILL);
        spawn_npc(west, "test_talker").set_attitude(NPCATT_NULL);
        look_again();
        REQUIRE(foe.is_enemy());
        CHECK(offers(east, "attack"));
        CHECK_FALSE(offers(west, "attack"));
    }
    SECTION("vehicle controls are used on their square beside or under the avatar, not from afar") {
        const auto north = pickup_test_pos + tripoint_north;
        place_vehicle(east, {.controls = true});
        place_vehicle(north, {.controls = false});
        place_vehicle(pickup_test_pos + tripoint(3, 0, 0), {.controls = true});
        place_vehicle(pickup_test_pos, {.controls = true});
        look_again();
        CHECK(offers(east, "control_vehicle"));
        CHECK(offers(pickup_test_pos, "control_vehicle"));
        CHECK_FALSE(offers(north, "control_vehicle"));
        CHECK_FALSE(offers(pickup_test_pos + tripoint(3, 0, 0), "control_vehicle"));
    }
    SECTION("controls beside the avatar are not offered while the native control first takes or "
            "drives the avatar's own vehicle") {
        auto& you = get_avatar();
        place_vehicle(east, {.controls = true});
        place_vehicle(pickup_test_pos, {.controls = true});
        look_again();
        const auto seated = on_out_of_scope([&] {
            you.in_vehicle = false;
            you.controlling_vehicle = false;
        });
        you.in_vehicle = true;
        CHECK_FALSE(offers(east, "control_vehicle"));
        you.in_vehicle = false;
        you.controlling_vehicle = true;
        CHECK_FALSE(offers(east, "control_vehicle"));
        you.controlling_vehicle = false;
        CHECK(offers(east, "control_vehicle"));
    }
    /// A closed door beside the avatar makes opening it the one default, ahead of the other
    /// actions.
    SECTION("one click on an adjacent square opens its door, and lists that action first") {
        REQUIRE(here.ter_set(east, ter_id("t_door_c")));
        look_again();
        const auto actions = engine_client::tile_actions(east);
        REQUIRE_FALSE(actions.empty());
        CHECK(actions.front().id == "open");
        CHECK(actions.front().primary);
        CHECK(std::ranges::count_if(actions, &engine_client::tile_action::primary) == 1);
    }
    /// With an armed avatar beside a zombie, nothing offered is the default, so a click cannot
    /// attack.
    SECTION("an attack or a shot is never the action of one click") {
        set_time(calendar::turn_zero + 12_hours);
        spawn_test_monster("mon_zombie", east);
        get_avatar().wield(item::spawn("glock_19", calendar::start_of_cataclysm, 0));
        look_again();
        REQUIRE(offers(east, "attack"));
        CHECK(std::ranges::none_of(
            engine_client::tile_actions(east), &engine_client::tile_action::primary));
    }
    /// Three squares off, a click must not act, so no action is marked.
    SECTION("a distant square names no action of one click, so a click plans the route first") {
        set_time(calendar::turn_zero + 12_hours);
        look_again();
        const auto actions = engine_client::tile_actions(pickup_test_pos + tripoint(3, 0, 0));
        CHECK(std::ranges::none_of(actions, &engine_client::tile_action::primary));
    }
    /// A far door lists opening as blocked while the avatar sees it, and nothing once it is dark.
    SECTION(
        "what only reach prevents is listed as blocked with the reason, and only for seen squares") {
        set_time(calendar::turn_zero + 12_hours);
        const auto door = pickup_test_pos + tripoint(3, 0, 0);
        REQUIRE(here.ter_set(door, ter_id("t_door_c")));
        look_again();
        REQUIRE(get_avatar().sees(door));
        CHECK_FALSE(offers(door, "open"));
        REQUIRE(here.ter_set(east, ter_id("t_door_c")));
        look_again();
        const auto beside = engine_client::tile_actions(east);
        const auto open = std::ranges::find(beside, "open", &engine_client::tile_action::id);
        REQUIRE(open != beside.end());
        const auto blocked = engine_client::blocked_tile_actions(door);
        const auto far =
            std::ranges::find(blocked, open->label, &engine_client::blocked_action::label);
        REQUIRE(far != blocked.end());
        CHECK_FALSE(far->reason.empty());
        CHECK(engine_client::blocked_tile_actions(east).empty());
        set_time(calendar::turn_zero);
        look_again();
        REQUIRE_FALSE(get_avatar().sees(door));
        CHECK(engine_client::blocked_tile_actions(door).empty());
    }
    /// The avatar sees the square but not the zombie hidden in it, so nothing may hint at it.
    SECTION("a creature the avatar does not see is not something to examine") {
        set_time(calendar::turn_zero + 12_hours);
        const auto hidden = pickup_test_pos + tripoint(3, 0, 0);
        REQUIRE(here.ter_set(hidden, hiding_place()));
        look_again();
        REQUIRE(get_avatar().sees(hidden));
        REQUIRE_FALSE(blocks(hidden, "examine"));
        const auto& zombie = spawn_test_monster("mon_zombie", hidden);
        REQUIRE_FALSE(get_avatar().sees(zombie));
        CHECK_FALSE(blocks(hidden, "examine"));
        spawn_test_monster("mon_zombie", far_away);
        CHECK(blocks(far_away, "examine"));
    }
    /// A closed container shows its contents only from beside it, so a far one must look the same
    /// full or empty.
    SECTION("a far container does not tell that something is inside") {
        set_time(calendar::turn_zero + 12_hours);
        const auto container = pickup_test_pos + tripoint(3, 0, 0);
        here.furn_set(container, furn_id("test_f_small_stove"));
        here.add_item(container, item::spawn("test_1kg_cube"));
        here.furn_set(east, furn_id("test_f_small_stove"));
        here.add_item(east, item::spawn("test_1kg_cube"));
        here.add_item(far_away, item::spawn("test_1kg_cube"));
        look_again();
        REQUIRE(get_avatar().sees(container));
        CHECK_FALSE(blocks(container, "pickup"));
        CHECK_FALSE(blocks(container, "examine"));
        CHECK(offers(east, "pickup"));
        CHECK(offers(east, "examine"));
        CHECK(blocks(far_away, "pickup"));
    }
    /// Controls work from beside the vehicle, so only the distance keeps the avatar from them.
    SECTION("vehicle controls out of reach are listed as blocked") {
        set_time(calendar::turn_zero + 12_hours);
        const auto car = pickup_test_pos + tripoint(3, 0, 0);
        place_vehicle(car, {.controls = true});
        place_vehicle(far_away, {.controls = false});
        look_again();
        REQUIRE(get_avatar().sees(car));
        CHECK(blocks(car, "control_vehicle"));
        CHECK_FALSE(blocks(far_away, "control_vehicle"));
    }
    SECTION("each action carries the native label and the player's keys") {
        const auto actions = engine_client::tile_actions(east);
        const auto look = std::ranges::find(actions, "look", &engine_client::tile_action::id);
        REQUIRE(look != actions.end());
        CHECK_FALSE(look->label.empty());
        CHECK(std::ranges::contains(look->keys, ";"));
        const auto travel = std::ranges::find(actions, "travel", &engine_client::tile_action::id);
        REQUIRE(travel != actions.end());
        CHECK_FALSE(travel->label.empty());
        CHECK(travel->keys.empty());
    }
}

/// A client describes the square under the mouse at every move of it. The test describes squares
/// that hold each kind of thing a description reads and compares the game before and after.
TEST_CASE(
    "describing a square writes no message, draws no random number and spends no move",
    "[client][interaction][mcp][engine_client_contract][tile_action]") {
    const auto guard = screen_guard{};
    const auto fixture = pickup_fixture_guard(false);
    const auto restore_terrain = restore_on_out_of_scope<catacurses::window>(g->w_terrain);
    const auto restore_view = restore_on_out_of_scope<tripoint_bub_ms>(g->ter_view_p);
    g->w_terrain = catacurses::newwin(21, 21, point_zero);
    g->ter_view_p = pickup_test_pos;
    auto& here = get_map();
    auto& you = get_avatar();
    set_time(calendar::turn_zero + 12_hours);
    const auto far_door = pickup_test_pos + tripoint(3, 0, 0);
    const auto near_door = pickup_test_pos + tripoint_east;

    /// Each kind of door is asked in its own way, so each stands alone, near and in sight afar.
    SECTION("a rider and a closed door, near and far") {
        const auto kind = GENERATE("terrain", "furniture", "vehicle");
        CAPTURE(kind);
        const auto off_line = pickup_test_pos + tripoint(3, 2, 0);
        const auto doors = std::array{near_door, off_line};
        for (const auto& door : doors) {
            if (kind == std::string_view{"terrain"}) {
                REQUIRE(here.ter_set(door, ter_id("t_door_c")));
            } else if (kind == std::string_view{"furniture"}) {
                here.furn_set(door, furn_id("f_canvas_door"));
            } else {
                place_vehicle(door, {.door = true});
            }
        }
        look_again();
        REQUIRE(offers(near_door, "open"));
        ride_horse_at(pickup_test_pos);
        look_again();
        for (const auto& door : doors) {
            REQUIRE(you.sees(door));
            const auto before = trace_now();
            const auto text = describe(door);
            CHECK(trace_now() == before);
            CHECK_FALSE(
                std::ranges::contains(text.actions, "open", &engine_client::tile_action::id));
            CHECK_FALSE(blocks(door, "open"));
        }
    }
    SECTION("creatures, items, a fire, a vehicle and a square in the dark") {
        const auto at = [](const int x, const int y) {
            return pickup_test_pos + tripoint(x, y, 0);
        };
        spawn_test_monster("mon_zombie", at(2, 0));
        spawn_npc(at(-2, 0), "test_talker").set_attitude(NPCATT_KILL);
        here.add_item(at(0, 2), item::spawn("glock_19", calendar::start_of_cataclysm, 0));
        here.add_item(at(0, 2), item::spawn("test_backpack"));
        here.furn_set(at(0, -2), furn_id("f_brazier"));
        here.add_field(at(0, -2), fd_fire, 1);
        place_vehicle(at(3, 3), {.controls = true, .horn = true});
        for (const auto hour : {12_hours, 0_hours}) {
            set_time(calendar::turn_zero + hour);
            look_again();
            const auto before = trace_now();
            for (const auto& square : here.points_in_radius(pickup_test_pos, 4)) {
                CHECK_FALSE(describe(square).parts.empty());
            }
            CHECK(trace_now() == before);
        }
    }
    /// Furniture placed with a whole submap has no variables yet; reading them must not make some.
    SECTION("a tank without variables of its own gets none") {
        const auto vars_of = [&](const tripoint_bub_ms& at) {
            const auto tile = here.get_tile_view_at(at);
            REQUIRE(tile);
            return &tile->get_furn_vars();
        };
        auto* const submap = here.get_submap_at(pickup_test_pos);
        REQUIRE(submap != nullptr);
        submap->set_all_furn(universal_tank());
        const auto restore = on_out_of_scope([&] { submap->set_all_furn(f_null); });
        look_again();
        const auto* const none = vars_of(near_door);
        REQUIRE(vars_of(far_door) == none);
        const auto text = describe(near_door);
        REQUIRE(std::ranges::contains(text.parts, "dispenser", &engine_client::tile_part::kind));
        CHECK(vars_of(near_door) == none);
    }
}

/// The description asks silently, so the native ways to open a door have to give the reason.
TEST_CASE(
    "a rider who tries to open a door is told once why it stays shut",
    "[client][interaction][mcp][tile_action]") {
    const auto guard = screen_guard{};
    const auto fixture = pickup_fixture_guard(false);
    const auto auto_select = override_option("AUTOSELECT_SINGLE_VALID_TARGET", "true");
    auto& here = get_map();
    auto& you = get_avatar();
    const auto refusal = std::string{"You can't open things while you're riding."};
    const auto east = pickup_test_pos + tripoint_east;
    const auto refusals = [&] {
        const auto feed = Messages::feed_since({});
        const auto found = std::ranges::find(feed, refusal, &Messages::feed_entry::text);
        return found == feed.end() ? 0 : found->count;
    };
    ride_horse_at(pickup_test_pos);

    SECTION("asking is silent, opening is not") {
        const auto furniture = GENERATE(false, true);
        if (furniture) {
            here.furn_set(east, furn_id("f_canvas_door"));
        } else {
            REQUIRE(here.ter_set(east, ter_id("t_door_c")));
        }
        Messages::clear_messages();
        CHECK_FALSE(here.can_open_door(&you, east, true));
        CHECK(refusals() == 0);
        CHECK_FALSE(here.open_door(&you, east, true));
        CHECK(refusals() == 1);
    }
    /// A gate can be ridden through, so movement tries it once as a gate and once as any door.
    SECTION("moving at a door gives the reason once") {
        const auto kind = GENERATE("door", "gate", "furniture", "vehicle");
        CAPTURE(kind);
        if (kind == std::string_view{"door"}) {
            REQUIRE(here.ter_set(east, ter_id("t_door_c")));
        } else if (kind == std::string_view{"gate"}) {
            REQUIRE(here.ter_set(east, ter_id("t_fencegate_c")));
        } else if (kind == std::string_view{"furniture"}) {
            here.furn_set(east, furn_id("f_canvas_door"));
        } else {
            place_vehicle(east, {.door = true});
        }
        look_again();
        Messages::clear_messages();
        run_map_action("RIGHT");
        CHECK(refusals() == 1);
    }
    SECTION("the open command gives the reason too") {
        REQUIRE(here.ter_set(east, ter_id("t_door_c")));
        Messages::clear_messages();
        run_map_action("open");
        CHECK(refusals() == 1);
        CHECK(here.ter(east) == ter_id("t_door_c"));
    }
}

/// A click travels unless the description says otherwise, and travelling at an enemy is the one
/// click nobody means. The test puts a creature on a square and changes one fact at a time.
TEST_CASE(
    "a click on a hostile creature the avatar sees asks what to do",
    "[client][interaction][mcp][engine_client_contract][tile_action]") {
    const auto guard = screen_guard{};
    const auto fixture = pickup_fixture_guard(false);
    const auto restore_terrain = restore_on_out_of_scope<catacurses::window>(g->w_terrain);
    const auto restore_view = restore_on_out_of_scope<tripoint_bub_ms>(g->ter_view_p);
    g->w_terrain = catacurses::newwin(21, 21, point_zero);
    g->ter_view_p = pickup_test_pos;
    auto& here = get_map();
    auto& you = get_avatar();
    set_time(calendar::turn_zero + 12_hours);
    look_again();
    const auto asks = [](const tripoint_bub_ms& at) { return describe(at).click_chooses; };
    const auto square = pickup_test_pos + GENERATE(tripoint(1, 0, 0), tripoint(5, 0, 0));

    SECTION("an empty square does not") { CHECK_FALSE(asks(square)); }
    SECTION("a hostile monster does, whatever the avatar wields") {
        const auto& zombie = spawn_test_monster("mon_zombie", square);
        REQUIRE(zombie.attitude_to(you) == Attitude::A_HOSTILE);
        CHECK(asks(square));
        you.wield(item::spawn("glock_19", calendar::start_of_cataclysm, 0));
        CHECK(asks(square));
    }
    SECTION("a friendly monster does not") {
        spawn_test_monster("mon_zombie", square).friendly = -1;
        CHECK_FALSE(asks(square));
    }
    SECTION("a neutral monster does not") {
        const auto& animal = spawn_test_monster("mon_test_food_seeker", square);
        REQUIRE(animal.attitude_to(you) == Attitude::A_NEUTRAL);
        CHECK_FALSE(asks(square));
    }
    SECTION("a hostile person does, a neutral one does not") {
        auto& person = spawn_npc(square, "test_talker");
        person.set_attitude(NPCATT_NULL);
        REQUIRE(person.attitude_to(you) == Attitude::A_NEUTRAL);
        CHECK_FALSE(asks(square));
        person.set_attitude(NPCATT_KILL);
        CHECK(asks(square));
    }
    /// One of a faction that kills on sight is hostile before noticing the avatar.
    SECTION("a person of a hostile faction does from afar, before turning on the avatar") {
        const auto far = pickup_test_pos + tripoint(0, 5, 0);
        auto& person = spawn_npc(far, "test_talker");
        person.set_attitude(NPCATT_NULL);
        const auto factions = g->faction_manager_ptr->all();
        const auto hostile = std::ranges::find_if(factions, [&](const auto& entry) {
            const auto* const relation = entry.second.relationship_flags_with(
                you.get_faction()->id);
            return relation != nullptr && relation->test(npc_factions::kill_on_sight);
        });
        REQUIRE(hostile != factions.end());
        person.set_fac(hostile->first);
        REQUIRE_FALSE(person.is_enemy());
        REQUIRE(person.attitude_to(you) == Attitude::A_HOSTILE);
        CHECK(asks(far));
    }
    SECTION("a primary action keeps the click") {
        spawn_test_monster("mon_zombie", square);
        CHECK(engine_client::click_chooses(square, {{.id = "travel"}}));
        CHECK_FALSE(engine_client::click_chooses(square, {{.id = "open", .primary = true}}));
    }
}

/// Neither case may tell more than the avatar knows or get in the way of a click on oneself.
TEST_CASE(
    "a click asks neither about an unseen creature nor on the avatar's own square",
    "[client][interaction][mcp][engine_client_contract][tile_action]") {
    const auto guard = screen_guard{};
    const auto fixture = pickup_fixture_guard(false);
    auto& here = get_map();
    set_time(calendar::turn_zero + 12_hours);
    const auto hidden = pickup_test_pos + tripoint(3, 0, 0);
    REQUIRE(here.ter_set(hidden, hiding_place()));
    look_again();
    const auto& zombie = spawn_test_monster("mon_zombie", hidden);
    REQUIRE_FALSE(get_avatar().sees(zombie));
    CHECK_FALSE(engine_client::click_chooses(hidden, {}));
    CHECK_FALSE(engine_client::click_chooses(pickup_test_pos, {}));
}

namespace {
/// Puts a horse on `at` with an NPC on it.
auto place_rider(const tripoint_bub_ms& at) -> npc& {
    auto& person = spawn_npc(at + tripoint_south, "test_talker");
    auto& horse = spawn_test_monster("mon_horse", at);
    horse.friendly = -1;
    person.mount_creature(horse);
    REQUIRE(person.is_mounted());
    REQUIRE(person.bub_pos() == at);
    REQUIRE(get_avatar().sees(horse));
    return person;
}
} // namespace

/// The parts of the description call a square unseen, so its actions must not name what is there.
/// A blind avatar compares each square beside it with an empty one.
TEST_CASE(
    "a blind avatar gets the same actions for every square beside it",
    "[client][interaction][mcp][engine_client_contract][tile_action]") {
    const auto guard = screen_guard{};
    const auto fixture = pickup_fixture_guard(false);
    auto& here = get_map();
    auto& you = get_avatar();
    set_time(calendar::turn_zero + 12_hours);
    const auto empty = pickup_test_pos + tripoint_west;
    const auto door = pickup_test_pos + tripoint_east;
    const auto items = pickup_test_pos + tripoint_north;
    const auto car = pickup_test_pos + tripoint_south;
    REQUIRE(here.ter_set(door, ter_id("t_door_c")));
    here.add_item(items, item::spawn("test_1kg_cube"));
    here.add_item(pickup_test_pos, item::spawn("test_1kg_cube"));
    place_vehicle(car, {.controls = true});
    look_again();
    REQUIRE(default_of(door) == "open");
    REQUIRE(offers(items, "pickup"));
    REQUIRE(offers(car, "control_vehicle"));
    you.add_effect(efftype_id("blind"), 1_hours);
    look_again();
    const auto unknown = tile_ids(empty);
    for (const auto& square : {door, items, car}) {
        CAPTURE(square);
        const auto parts = engine_client::tile_parts(square);
        REQUIRE(parts.front().kind == "visibility");
        CHECK(tile_ids(square) == unknown);
        CHECK(default_of(square) == default_of(empty));
    }
    // The avatar still feels the ground under it and a creature beside it.
    CHECK(offers(pickup_test_pos, "pickup"));
    const auto& zombie = spawn_test_monster("mon_zombie", empty);
    REQUIRE(you.sees(zombie));
    CHECK(offers(empty, "attack"));
    CHECK(offers(empty, "examine"));
}

/// A sealed container hides its contents even from beside it. The test looks at one that has
/// nothing else to examine, empty and then full.
TEST_CASE(
    "a sealed container beside the avatar does not tell that something is inside",
    "[client][interaction][mcp][engine_client_contract][tile_action]") {
    const auto guard = screen_guard{};
    const auto fixture = pickup_fixture_guard(false);
    auto& here = get_map();
    set_time(calendar::turn_zero + 12_hours);
    const auto& all = furn_t::get_all();
    const auto sealed = std::ranges::find_if(all, [](const auto& furniture) {
        return furniture.has_flag("SEALED") && furniture.has_flag("CONTAINER")
            && furniture.examine == &iexamine::none;
    });
    REQUIRE(sealed != all.end());
    const auto beside = pickup_test_pos + tripoint_east;
    here.furn_set(beside, sealed->id);
    look_again();
    const auto when_empty = tile_ids(beside);
    here.add_item(beside, item::spawn("test_1kg_cube"));
    REQUIRE(here.has_items(beside));
    CHECK(tile_ids(beside) == when_empty);
}

/// A mount and its rider share a square, and either can be the hostile or the unseen one.
TEST_CASE(
    "a description tells a mount and its rider apart",
    "[client][interaction][mcp][engine_client_contract][tile_action]") {
    const auto guard = screen_guard{};
    const auto fixture = pickup_fixture_guard(false);
    const auto restore_terrain = restore_on_out_of_scope<catacurses::window>(g->w_terrain);
    const auto restore_view = restore_on_out_of_scope<tripoint_bub_ms>(g->ter_view_p);
    g->w_terrain = catacurses::newwin(21, 21, point_zero);
    g->ter_view_p = pickup_test_pos;
    set_time(calendar::turn_zero + 12_hours);
    look_again();
    const auto square = pickup_test_pos + tripoint(5, 0, 0);
    auto& person = place_rider(square);
    const auto names_rider = [&] {
        return std::ranges::
            contains(describe(square).parts, "rider", &engine_client::tile_part::kind);
    };
    SECTION("a hostile rider on a friendly horse makes a click ask") {
        person.set_attitude(NPCATT_NULL);
        CHECK_FALSE(describe(square).click_chooses);
        person.set_attitude(NPCATT_KILL);
        REQUIRE(get_avatar().sees(person));
        CHECK(describe(square).click_chooses);
    }
    // Moving there runs into the horse, which is in the way of any blow.
    SECTION("a hostile rider beside the avatar is not attacked by moving, and a click asks") {
        const auto beside = pickup_test_pos + tripoint_west;
        place_rider(beside).set_attitude(NPCATT_KILL);
        CHECK_FALSE(offers(beside, "attack"));
        CHECK(describe(beside).click_chooses);
    }
    SECTION("a cloaked rider is not named") {
        CHECK(names_rider());
        person.set_mutation(trait_id("DEBUG_CLOAK"));
        REQUIRE_FALSE(get_avatar().sees(person));
        CHECK_FALSE(names_rider());
    }
}

/// The avatar takes a hallucination for the real thing, so no answer may tell them apart.
TEST_CASE(
    "a hallucination is described as the creature it looks like",
    "[client][interaction][mcp][engine_client_contract][tile_action]") {
    const auto guard = screen_guard{};
    const auto fixture = pickup_fixture_guard(false);
    const auto restore_terrain = restore_on_out_of_scope<catacurses::window>(g->w_terrain);
    const auto restore_view = restore_on_out_of_scope<tripoint_bub_ms>(g->ter_view_p);
    g->w_terrain = catacurses::newwin(21, 21, point_zero);
    g->ter_view_p = pickup_test_pos;
    set_time(calendar::turn_zero + 12_hours);
    look_again();
    get_avatar().wield(item::spawn("glock_19", calendar::start_of_cataclysm, 0));
    const auto square = pickup_test_pos + GENERATE(tripoint(1, 0, 0), tripoint(5, 0, 0));
    auto& zombie = spawn_test_monster("mon_zombie", square);
    const auto real = describe(square);
    zombie.hallucination = true;
    const auto imagined = describe(square);
    CHECK(imagined.click_chooses);
    CHECK(imagined.click_chooses == real.click_chooses);
    // The native examine finds nothing there, so it alone is not offered.
    CHECK(imagined.blocked.empty());
    const auto expected =
        real.actions | std::views::filter([](const auto& action) { return action.id != "examine"; })
        | std::ranges::to<std::vector>();
    REQUIRE(imagined.actions.size() == expected.size());
    for (const auto& [mine, theirs] : std::views::zip(imagined.actions, expected)) {
        CHECK(mine.id == theirs.id);
        CHECK(mine.primary == theirs.primary);
    }
}

/// `INATTENTIVE` hides what a monster means to do. The test compares a hostile with a neutral one.
TEST_CASE(
    "an inattentive avatar learns nothing of a monster's intent from a click",
    "[client][interaction][mcp][engine_client_contract][tile_action]") {
    const auto guard = screen_guard{};
    const auto fixture = pickup_fixture_guard(false);
    auto& you = get_avatar();
    set_time(calendar::turn_zero + 12_hours);
    look_again();
    const auto here_is = [&](const std::string& type, const tripoint& at) {
        const auto square = pickup_test_pos + at;
        spawn_test_monster(type, square);
        return square;
    };
    const auto hostile = here_is("mon_zombie", tripoint(5, 0, 0));
    const auto neutral = here_is("mon_test_food_seeker", tripoint(0, 5, 0));
    const auto friendly = here_is("mon_zombie", tripoint(-5, 0, 0));
    g->critter_at<monster>(friendly)->friendly = -1;
    const auto asks = [](const tripoint_bub_ms& at) {
        return engine_client::click_chooses(at, engine_client::tile_actions(at));
    };
    REQUIRE(asks(hostile));
    REQUIRE_FALSE(asks(neutral));
    you.set_mutation(trait_id("INATTENTIVE"));
    CHECK(asks(hostile));
    CHECK(asks(neutral));
    CHECK_FALSE(asks(friendly));
}

/// In its shell the avatar opens, takes, examines and drives nothing, near or far.
TEST_CASE(
    "an avatar in its shell is offered nothing it needs its hands for",
    "[client][interaction][mcp][engine_client_contract][tile_action]") {
    const auto guard = screen_guard{};
    const auto fixture = pickup_fixture_guard(false);
    auto& here = get_map();
    auto& you = get_avatar();
    set_time(calendar::turn_zero + 12_hours);
    const auto near_car = pickup_test_pos + tripoint_east;
    const auto far_car = pickup_test_pos + tripoint(0, 3, 0);
    const auto door = pickup_test_pos + tripoint_north;
    place_vehicle(near_car, {.controls = true});
    place_vehicle(far_car, {.controls = true});
    REQUIRE(here.ter_set(door, ter_id("t_door_c")));
    look_again();
    REQUIRE(offers(near_car, "control_vehicle"));
    REQUIRE(blocks(far_car, "control_vehicle"));
    you.set_mutation(trait_id("SHELL2"));
    you.my_mutations[trait_id("SHELL2")].powered = true;
    CHECK_FALSE(offers(near_car, "control_vehicle"));
    CHECK_FALSE(offers(near_car, "examine"));
    CHECK_FALSE(offers(door, "open"));
    CHECK(engine_client::blocked_tile_actions(far_car).empty());
    // Nor does it walk or strike.
    const auto floor = pickup_test_pos + tripoint_west;
    const auto foe = pickup_test_pos + tripoint_south;
    spawn_test_monster("mon_zombie", foe);
    CHECK_FALSE(offers(floor, "travel"));
    CHECK(default_of(floor).empty());
    CHECK_FALSE(offers(foe, "attack"));
}

/// Sonar tells the avatar of a buried trap it never saw, and the native examine disarms it from
/// that alone. A blind avatar compares a trap it knows with one it does not.
TEST_CASE(
    "a blind avatar can examine a trap it knows of",
    "[client][interaction][mcp][engine_client_contract][tile_action]") {
    const auto guard = screen_guard{};
    const auto fixture = pickup_fixture_guard(false);
    auto& here = get_map();
    auto& you = get_avatar();
    const auto known = pickup_test_pos + tripoint_east;
    const auto unknown = pickup_test_pos + tripoint_west;
    const auto buried = trap_id(trap_str_id("tr_beartrap_buried"));
    here.trap_set(known, buried);
    here.trap_set(unknown, buried);
    you.add_known_trap(known, *buried);
    you.add_effect(efftype_id("blind"), 1_hours);
    look_again();
    CHECK(offers(known, "examine"));
    CHECK_FALSE(offers(unknown, "examine"));
}

/// Whoever sits in a vehicle knows its parts without seeing them. A blind avatar in the seat asks
/// for the parts beside it, which must not tell what lies on the ground below them.
TEST_CASE(
    "a blind avatar in a vehicle can use the parts beside it",
    "[client][interaction][mcp][engine_client_contract][tile_action]") {
    const auto guard = screen_guard{};
    const auto fixture = pickup_fixture_guard(false);
    auto& here = get_map();
    auto& you = get_avatar();
    auto* const car = here.add_vehicle(vproto_id("none"), pickup_test_pos, 0_degrees, 0, 0);
    REQUIRE(car != nullptr);
    const auto install = [&](const tripoint& at, const std::string& part) {
        const auto mount = tripoint_mnt_veh(at);
        if (car->part_with_feature(mount, "STRUCTURE", false) < 0) {
            REQUIRE(car->install_part(mount, vpart_id("frame_vertical"), true) >= 0);
        }
        REQUIRE(car->install_part(mount, vpart_id(part), true) >= 0);
    };
    install(tripoint_zero, "seat");
    install(tripoint_east, "controls");
    install(tripoint_south, "door");
    here.add_vehicle_to_cache(car);
    here.board_vehicle(pickup_test_pos, &you);
    REQUIRE(you.in_vehicle);
    const auto controls = pickup_test_pos + tripoint_east;
    const auto door = pickup_test_pos + tripoint_south;
    here.add_item(controls, item::spawn("test_1kg_cube"));
    you.add_effect(efftype_id("blind"), 1_hours);
    look_again();
    CHECK(offers(controls, "control_vehicle"));
    CHECK(offers(controls, "examine"));
    CHECK_FALSE(offers(controls, "pickup"));
    CHECK(offers(door, "open"));
    CHECK_FALSE(offers(door, "close"));
    here.unboard_vehicle(pickup_test_pos);
    CHECK_FALSE(offers(controls, "control_vehicle"));
    CHECK_FALSE(offers(door, "open"));
}

/// The view can be moved away from the avatar, and what it does not show takes no action either.
TEST_CASE(
    "a tile action on a square outside the terrain window is no input",
    "[client][interaction][mcp][engine_client_contract][tile_action]") {
    const auto guard = screen_guard{};
    const auto fixture = pickup_fixture_guard(false);
    auto& you = get_avatar();
    const auto open = engine_client::
        tile_operation{.action_id = "open", .target = absolute(pickup_test_pos + tripoint_east)};
    CHECK(engine_client::tile_operation_event(open));
    const auto restore = restore_on_out_of_scope(you.view_offset);
    you.view_offset = tripoint_rel_ms(tripoint_west * 40);
    CHECK_FALSE(engine_client::tile_operation_event(open));
}

/// The description colors a cookbook by whether the avatar knows its recipes. Skills teach some
/// recipes for good once the avatar asks for them, which a look at a book is not.
TEST_CASE(
    "looking at a cookbook teaches no recipe",
    "[client][mcp][engine_client_contract][tile_action]") {
    const auto fixture = pickup_fixture_guard(false);
    auto& you = get_avatar();
    auto taught = static_cast<const recipe*>(nullptr);
    auto book = static_cast<const itype*>(nullptr);
    for (const auto* const type : item_controller->all()) {
        if (!type->book) { continue; }
        const auto found = std::ranges::find_if(type->book->recipes, [&](const auto& entry) {
            return recipe_dict.all_autolearn().contains(entry.recipe)
                && std::ranges::any_of(entry.recipe->autolearn_requirements | std::views::values,
                                       [](const int level) { return level > 0; });
        });
        if (found == type->book->recipes.end()) { continue; }
        taught = found->recipe;
        book = type;
        break;
    }
    REQUIRE(taught != nullptr);
    you.forget_all_recipes();
    REQUIRE_FALSE(you.knows_recipe(taught));
    const auto train = [&](const int level) {
        for (const auto& skill : Skill::skills) { you.set_skill_level(skill.ident(), level); }
    };
    train(MAX_SKILL);
    CHECK(you.studied_all_recipes(*book)
          == std::ranges::all_of(book->book->recipes, [](const auto& entry) {
                 return recipe_dict.all_autolearn().contains(entry.recipe);
             }));
    train(0);
    CHECK_FALSE(you.knows_recipe(taught));
}

TEST_CASE(
    "a tile action the square does not offer is rejected before anything runs",
    "[client][interaction][mcp][engine_client_contract][tile_action]") {
    const auto guard = screen_guard{};
    const auto fixture = pickup_fixture_guard(false);
    const auto running = game_session::running();
    const auto cleanup = on_out_of_scope([&] { game_session::set_running(running); });
    game_session::set_running(true);
    engine_client::process_session().replace_world();
    const auto east = pickup_test_pos + tripoint_east;
    const auto moves = get_avatar().moves;
    const auto cleanup_input = on_out_of_scope([&] {
        game_client::memory::set_input_provider({});
    });
    // The native loop is what makes the map's input context active while it reads.
    auto errors = std::vector<engine_client::error>{};
    game_client::memory::set_input_provider([&](const int /*timeout*/) {
        for (const auto& at : {east, pickup_test_pos + tripoint(400, 0, 0)}) {
            const auto event = deliver(engine_client::tile_operation{
                .action_id = at == east ? "close" : "look", .target = absolute(at)});
            INFO(at.x() - pickup_test_pos.x());
            REQUIRE_FALSE(event);
            errors.push_back(event.error());
        }
        return input_event{};
    });
    handle_action();
    CHECK(errors == std::vector(2, engine_client::error::validation_failed));
    CHECK(get_avatar().moves == moves);
}

TEST_CASE(
    "talking on a square refuses an avatar without a face as the native chat does",
    "[client][interaction][mcp][engine_client_contract][tile_action]") {
    const auto guard = screen_guard{};
    const auto fixture = pickup_fixture_guard(false);
    set_time(calendar::turn_zero + 12_hours);
    const auto east = pickup_test_pos + tripoint_east;
    auto& talker = spawn_npc(east, "test_talker");
    get_avatar().set_mutation(trait_id("PROF_FOODP"));
    get_map().build_map_cache(0, true);
    REQUIRE(offers(east, "talk"));
    const auto moves = talker.moves;
    run_tile_action("talk", east, [](const int read) -> input_event {
        FAIL("a dialogue opened and read input " << read);
        return {};
    });
    CHECK(logged("You can't speak without your face!"));
    CHECK(talker.moves == moves);
}

/// A phone may end the app right after the save, so whatever a talk changed has to be in it. The
/// talk is no turn, which is what the game counts, and no key closes it but an answer.
TEST_CASE(
    "a client that looks away gets a talk saved but nothing twice",
    "[client][interaction][mcp][engine_client_contract][save]") {
    // Menu tests inherit both the save files and the list of characters in the active world.
    const auto world = format_world(save_format::V2_COMPRESSED_SQLITE3);
    const auto guard = screen_guard{};
    const auto fixture = pickup_fixture_guard(false);
    g->clear_failed_load_save_block();
    set_time(calendar::turn_zero + 12_hours);
    const auto east = pickup_test_pos + tripoint_east;
    spawn_npc(east, "test_talker");
    get_map().build_map_cache(0, true);
    const auto running = game_session::running();
    const auto cleanup = on_out_of_scope([&] {
        game_client::memory::set_input_provider({});
        game_session::set_running(running);
    });
    game_session::set_running(true);
    const auto at_the_map = [](const std::function<auto()->void>& act) {
        game_client::memory::set_input_provider([&](const int /*timeout*/) {
            act();
            return input_event(KEY_ESCAPE, input_event_t::keyboard);
        });
        auto context = get_default_mode_input_context();
        context.handle_input(0);
    };
    const auto look_away = [&] {
        auto saves = false;
        at_the_map([&] {
            saves = bn::mcp::ask_save(false);
            CHECK_FALSE(bn::mcp::serve_save());
        });
        return saves;
    };
    const auto answer = input_event('a', input_event_t::keyboard);
    save_progress::mark_changed();
    REQUIRE(look_away());
    REQUIRE_FALSE(save_progress::unsaved());
    CHECK_FALSE(look_away());

    SECTION("after the talk") {
        run_tile_action("talk", east, [&](const int /*read*/) { return answer; });
        CHECK(look_away());
    }
    SECTION("during the talk, which is saved once it is over") {
        auto asked = false;
        auto cancels = 0;
        run_tile_action("talk", east, [&](const int read) {
            if (read == 1) { asked = bn::mcp::ask_save(true); }
            const auto cancel = bn::mcp::serve_save();
            if (cancel) { ++cancels; }
            return cancel.value_or(answer);
        });
        CHECK(asked);
        CHECK(cancels > 0);
        at_the_map([] { CHECK_FALSE(bn::mcp::serve_save()); });
    }
    CHECK_FALSE(save_progress::unsaved());
    CHECK_FALSE(look_away());
}

/// A client asks for a save while the map waits for a key, and the master file cannot be written.
/// The error popup reads its input within that read of the map. The map after it must be a new
/// input boundary: with the popup's own, the command that closed the popup never completes.
TEST_CASE(
    "the map after a failed save is a new input boundary",
    "[client][interaction][mcp][engine_client_contract][save]") {
    namespace fs = std::filesystem;
    const auto guard = screen_guard{};
    const auto fixture = pickup_fixture_guard(false);
    g->clear_failed_load_save_block();
    const auto master = fs::path(g->get_active_world()->info->folder_path()) / "master.gsav";
    const auto kept = fs::path(master.string() + ".kept");
    const auto had_master = fs::exists(master);
    if (had_master) { fs::rename(master, kept); }
    fs::create_directories(master / "in_the_way");
    const auto running = game_session::running();
    const auto cleanup = on_out_of_scope([&] {
        game_client::memory::set_input_provider({});
        game_session::set_running(running);
        fs::remove_all(master);
        if (had_master) { fs::rename(kept, master); }
    });
    game_session::set_running(true);
    save_progress::mark_changed();

    auto popups = std::vector<std::uint64_t>{};
    auto map_after = std::uint64_t{0};
    auto saving = false;
    game_client::memory::set_input_provider([&](const int /*timeout*/) {
        if (saving) {
            popups.push_back(game_client::current_input_id());
        } else {
            saving = true;
            CHECK(bn::mcp::ask_save(false));
            CHECK_FALSE(bn::mcp::serve_save());
            map_after = game_client::current_input_id();
        }
        return input_event(KEY_ESCAPE, input_event_t::keyboard);
    });
    auto context = get_default_mode_input_context();
    context.handle_input(0);
    CHECK(save_progress::unsaved());
    REQUIRE_FALSE(popups.empty());
    CHECK(map_after > popups.back());
}

TEST_CASE(
    "firing on a square starts the aim on the creature there, not the closest one",
    "[client][interaction][mcp][engine_client_contract][tile_action]") {
    const auto guard = screen_guard{};
    const auto fixture = pickup_fixture_guard(false);
    // The aim starts on the chosen creature whatever the player set it to start on otherwise.
    const auto retarget = override_option("RETARGET_MODE", GENERATE("LAST", "CLOSEST"));
    const auto imagined = GENERATE(false, true);
    set_time(calendar::turn_zero + 12_hours);
    const auto chosen = pickup_test_pos + tripoint(3, 0, 0);
    auto& here = get_map();
    here.build_map_cache(0, true);
    spawn_test_monster("mon_zombie", pickup_test_pos + tripoint_east);
    spawn_test_monster("mon_zombie", chosen).hallucination = imagined;
    arm_character(get_avatar(), "glock_19");
    here.build_map_cache(0, true);
    REQUIRE(offers(chosen, "fire"));
    auto aimed = std::optional<tripoint_bub_ms>{};
    run_tile_action("fire", chosen, [&](const int read) {
        REQUIRE(read == 1);
        aimed = bubble_at(cursor_target()["current"]);
        return run_action("QUIT");
    });
    CHECK(aimed == chosen);
}

/// The aim would otherwise start on some creature in range that nobody chose.
TEST_CASE(
    "firing on a creature out of range aims at nothing",
    "[client][interaction][mcp][engine_client_contract][tile_action]") {
    const auto guard = screen_guard{};
    const auto fixture = pickup_fixture_guard(false);
    g->w_terrain = catacurses::newwin(121, 121, point_zero);
    set_time(calendar::turn_zero + 12_hours);
    auto& you = get_avatar();
    arm_character(you, "glock_19");
    const auto chosen = pickup_test_pos + tripoint(you.primary_weapon().gun_range(&you) + 1, 0, 0);
    spawn_test_monster("mon_zombie", pickup_test_pos + tripoint_east);
    spawn_test_monster("mon_zombie", chosen);
    look_again();
    REQUIRE(offers(chosen, "fire"));
    auto reads = 0;
    run_tile_action("fire", chosen, [&](const int read) {
        reads = read;
        return run_action("QUIT");
    });
    CHECK(reads == 0);
}

TEST_CASE(
    "vehicle controls on a square are used there without asking which controls",
    "[client][interaction][mcp][engine_client_contract][tile_action]") {
    const auto guard = screen_guard{};
    const auto fixture = pickup_fixture_guard(false);
    const auto east = pickup_test_pos + tripoint_east;
    place_vehicle(pickup_test_pos + tripoint_west, {.controls = true});
    place_vehicle(east, {.controls = true, .horn = true});
    get_map().build_map_cache(0, true);
    auto labels = std::vector<std::string>{};
    run_tile_action("control_vehicle", east, [&](const int read) {
        REQUIRE(read == 1);
        const auto snapshot = game_client::current_interaction();
        std::ranges::transform(
            snapshot.choices, std::back_inserter(labels), &game_client::interaction_choice::label);
        return run_action("QUIT");
    });
    INFO(labels.size());
    CHECK(std::ranges::any_of(labels, [](const auto& label) {
        return label.contains("Honk horn");
    }));
}

TEST_CASE(
    "a client sets a mode to a named value through the session, however often it sends it",
    "[client][interaction][mcp][engine_client_contract][engine_client_mode]") {
    const auto guard = screen_guard{};
    const auto fixture = pickup_fixture_guard(false);
    const auto running = game_session::running();
    const auto safe = g->safe_mode;
    const auto cleanup = on_out_of_scope([&] {
        game_client::memory::set_input_provider({});
        game_session::set_running(running);
        g->safe_mode = safe;
    });
    game_session::set_running(true);
    engine_client::process_session().replace_world();
    g->set_safe_mode(SAFE_MODE_ON);
    const auto set_mode = [](const std::string& mode, const std::string& value) {
        game_client::memory::set_input_provider([&](const int /*timeout*/) {
            const auto event = deliver(engine_client::mode_operation{.mode = mode, .value = value});
            REQUIRE(event);
            return *event;
        });
        handle_action();
    };
    for (const auto* target : {"off", "off", "on", "on"}) {
        INFO(target);
        set_mode("safe_mode", target);
        CHECK((g->safe_mode != SAFE_MODE_OFF) == (std::string{target} == "on"));
    }
    // An unknown mode or value is refused at validation, before the game reads anything.
    auto errors = std::vector<engine_client::error>{};
    game_client::memory::set_input_provider([&](const int /*timeout*/) {
        for (const auto& operation :
             {engine_client::mode_operation{.mode = "nope", .value = "on"},
              engine_client::mode_operation{.mode = "safe_mode", .value = "nope"}}) {
            const auto event = deliver(operation);
            REQUIRE_FALSE(event);
            errors.push_back(event.error());
        }
        return input_event{};
    });
    handle_action();
    CHECK(errors == std::vector(2, engine_client::error::validation_failed));
}

/// The game can refuse a command that it already carries out, for example when the profile cannot
/// be written. Runs two commands and refuses the first one. The first must end as interrupted,
/// after the events of the next boundary, because a client names that boundary in its next command.
/// The second must complete, so the refusal counts once.
TEST_CASE(
    "a refused command ends at the next boundary and leaves the command after it alone",
    "[client][interaction][mcp][engine_client_contract][engine_client_mode]") {
    const auto guard = screen_guard{};
    const auto fixture = pickup_fixture_guard(false);
    const auto running = game_session::running();
    const auto safe = g->safe_mode;
    const auto cleanup = on_out_of_scope([&] {
        game_client::memory::set_input_provider({});
        game_session::set_running(running);
        g->safe_mode = safe;
    });
    game_session::set_running(true);
    auto& session = engine_client::process_session();
    session.replace_world();
    auto reader = session.open_push();
    const auto set_safe_mode = [](const std::string& value) {
        game_client::memory::set_input_provider([&](const int /*timeout*/) {
            const auto event = deliver(
                engine_client::mode_operation{.mode = "safe_mode", .value = value});
            REQUIRE(event);
            return *event;
        });
        handle_action();
    };
    set_safe_mode("off");
    session.refuse();
    set_safe_mode("on");
    // The read after the second command is the boundary that ends it.
    game_client::memory::set_input_provider([&](const int /*timeout*/) {
        REQUIRE(session.publish_boundary());
        return input_event{};
    });
    handle_action();

    using engine_client::command_stage;
    auto ended = std::vector<engine_client::command_result>{};
    auto after_event = false;
    for (const auto& item : reader.take()) {
        const auto* const result = std::get_if<engine_client::command_result>(&item);
        if (result != nullptr
            && (result->stage == command_stage::interrupted
                || result->stage == command_stage::completed)) {
            CHECK(after_event);
            ended.push_back(*result);
        }
        after_event = std::holds_alternative<engine_client::event_push>(item);
    }
    REQUIRE(ended.size() == 2);
    CHECK(ended[0].stage == command_stage::interrupted);
    CHECK(ended[0].failure == engine_client::error::validation_failed);
    CHECK(ended[1].stage == command_stage::completed);
    CHECK_FALSE(ended[1].failure);
    CHECK(g->safe_mode != SAFE_MODE_OFF);
}

namespace {

auto filter_menu(uilist& menu) -> void {
    menu.entries.emplace_back(10, true, MENU_AUTOASSIGN, "Teleport");
    menu.entries.emplace_back(20, true, MENU_AUTOASSIGN, "Spawn monster");
    menu.entries.emplace_back(30, true, MENU_AUTOASSIGN, "Teleport to overmap");
    menu.filterlist();
}

auto list_filter_of(const nlohmann::json& screen) -> std::string {
    return screen.at("root").value("filter", "");
}

auto offers_filter_text(const nlohmann::json& screen) -> bool {
    return std::ranges::any_of(screen.at("affordances"), [](const nlohmann::json& offered) {
        return offered.at("id") == "bn:filter:list:choices" && offered.contains("args")
            && offered.at("args").contains("text");
    });
}

} // namespace

TEST_CASE(
    "a client sets and clears a uilist's filter by invoking its filter affordance",
    "[client][interaction][mcp]") {
    const auto guard = screen_guard{};
    auto menu = uilist{};
    filter_menu(menu);
    auto labels = std::vector<std::vector<std::string>>{};
    auto filters = std::vector<std::string>{};
    auto offered = true;
    game_client::memory::set_input_provider([&](const int /*timeout*/) {
        const auto snapshot = game_client::current_interaction();
        const auto screen = screen_wire();
        labels.push_back(
            snapshot.choices | std::views::transform(&game_client::interaction_choice::label)
            | std::ranges::to<std::vector>());
        filters.push_back(list_filter_of(screen));
        offered = offered && offers_filter_text(screen);
        switch (labels.size()) {
            case 1:
                return invoke("bn:filter:list:choices", {.text = "tele"});
            case 2:
                return invoke("bn:filter:list:choices", {.text = ""});
            default:
                return resolve({
                    .input_id = snapshot.input_id,
                    .operation = game_client::interaction_operation::cancel,
                });
        }
    });
    menu.query();
    CHECK(offered);
    REQUIRE(labels.size() == 3);
    CHECK(labels[0].size() == 3);
    CHECK(filters[0].empty());
    CHECK(labels[1] == std::vector<std::string>{"Teleport", "Teleport to overmap"});
    CHECK(filters[1] == "tele");
    CHECK(labels[2].size() == 3);
    CHECK(filters[2].empty());
}

TEST_CASE(
    "an invoke with text for another affordance leaves a uilist's filter alone",
    "[client][interaction][mcp]") {
    const auto guard = screen_guard{};
    auto menu = uilist{};
    filter_menu(menu);
    auto reads = 0;
    game_client::memory::set_input_provider([&](const int /*timeout*/) {
        if (reads++ == 0) { return invoke("bn:other:list:choices", {.text = "tele"}); }
        return resolve({
            .input_id = game_client::current_interaction().input_id,
            .operation = game_client::interaction_operation::cancel,
        });
    });
    menu.query();
    CHECK(menu.as_interaction().choices.size() == 3);
    CHECK(menu.as_interaction().filter.empty());
}

TEST_CASE("what a menu draws over an entry reaches the client", "[client][interaction][mcp]") {
    const auto guard = screen_guard{};
    auto menu = uilist{};
    menu.entries.emplace_back(0, false, -1, "");
    menu.entries.back().extratxt = mvwzstr{.color = c_yellow, .txt = "Generic techniques"};
    menu.entries.emplace_back(1, true, 'a', "bone plating");
    menu.entries.back().extratxt = mvwzstr{.left = 1, .color = c_white, .sym = LINE_OXOX};
    menu.filterlist();
    const auto choices = menu.as_interaction().choices;
    REQUIRE(choices.size() == 2);
    CHECK(choices[0].label == "Generic techniques");
    CHECK(choices[0].columns.empty());
    CHECK(choices[1].label == "bone plating");
    REQUIRE(choices[1].columns.size() == 1);
    CHECK(choices[1].columns[0].value == LINE_OXOX_S);
    CHECK(choices[1].columns[0].color == string_from_color(c_white));
}

TEST_CASE("the colors of a menu entry reach the client", "[client][interaction][mcp]") {
    const auto guard = screen_guard{};
    auto menu = uilist{};
    menu.entries.emplace_back(
        0, true, 'a', "<color_red>TORSO</color> <color_green>|||||</color>",
        "<color_red>Bleeding</color>");
    menu.filterlist();
    const auto choices = menu.as_interaction().choices;
    REQUIRE(choices.size() == 1);
    CHECK(choices[0].label == "TORSO |||||");
    CHECK(choices[0].markup == "<color_red>TORSO</color> <color_green>|||||</color>");
    CHECK(choices[0].description == "<color_red>Bleeding</color>");
}

TEST_CASE(
    "a menu entry's second column reaches the client as a column of its row",
    "[client][interaction][mcp]") {
    const auto guard = screen_guard{};
    auto menu = uilist{};
    menu.entries.emplace_back(0, true, 'a', "Drop item", "", "<color_light_red>25 moves</color>");
    menu.entries.emplace_back(1, true, 'b', "Wear item", "", "");
    menu.filterlist();
    const auto choices = menu.as_interaction().choices;
    REQUIRE(choices.size() == 2);
    REQUIRE(choices[0].columns.size() == 1);
    CHECK(choices[0].columns[0].key == "ctxt");
    CHECK(choices[0].columns[0].value == "25 moves");
    CHECK(choices[0].columns[0].color == string_from_color(c_light_red));
    CHECK(choices[1].columns.empty());
}

namespace {

/// Answers each read of a native dialog with the next of `keys`, then backs out of what is left.
struct dialog_script {
    std::vector<int> keys = {};
    /// Runs while a dialog waits for its answer.
    std::function<auto()->void> look = {};
    int reads = 0;
};

class scripted_dialogs {
public:
    explicit scripted_dialogs(dialog_script& script) {
        game_client::memory::set_input_provider([&script](const int /*timeout*/) {
            if (script.look) { script.look(); }
            const auto at = static_cast<std::size_t>(script.reads++);
            const auto key = at < script.keys.size() ? script.keys[at] : KEY_ESCAPE;
            return input_event(key, input_event_t::keyboard);
        });
    }
    scripted_dialogs(const scripted_dialogs&) = delete;
    auto operator=(const scripted_dialogs&) -> scripted_dialogs& = delete;
    ~scripted_dialogs() { game_client::memory::set_input_provider({}); }
};

/// The inventory rows and then the ground rows of the items of type `id`.
auto rows_of(const std::string& id) -> std::vector<engine_client::inventory_entry> {
    auto stacks = engine_client::world::item_stacks(get_map(), get_avatar());
    std::ranges::copy(stacks.ground, std::back_inserter(stacks.inventory));
    auto result = std::vector<engine_client::inventory_entry>{};
    for (const auto& stack : stacks.inventory) {
        if (stack.row.appearance.id == id) { result.push_back(stack.row); }
    }
    return result;
}

} // namespace

TEST_CASE(
    "an item operation drops part of a wielded charges item",
    "[client][interaction][mcp][engine_client_contract]") {
    const auto guard = pickup_fixture_guard{};
    auto& you = get_avatar();
    const auto bits = itype_id("test_platinum_bit");
    REQUIRE_FALSE(you.wield(item::spawn(bits, calendar::turn, 30)));

    REQUIRE(engine_client::run_item_operation(
        {.verb = engine_client::item_verb::drop,
         .item_id = rows_of(bits.str()).front().id,
         .count = 10}));
    REQUIRE(you.activity);
    process_activity(you);

    CHECK(ground_charges(bits) == 10);
    CHECK(you.primary_weapon().charges == 20);
}

/// A native use changes an item where it lies in its inventory stack.
TEST_CASE(
    "a carried item that changed in place has a row of its own",
    "[client][interaction][mcp][engine_client_contract]") {
    const auto guard = pickup_fixture_guard{};
    auto& you = get_avatar();
    you.i_add(item::spawn("grenade"));
    you.i_add(item::spawn("grenade"));
    REQUIRE(you.inv_const_slice().size() == 1);
    REQUIRE(you.inv_const_slice().front()->size() == 2);
    you.inv_const_slice().front()->back()->convert(itype_id("grenade_act"));

    CHECK(rows_of("grenade").size() == 1);
    const auto live = rows_of("grenade_act");
    REQUIRE(live.size() == 1);
    CHECK(live.front().count == 1);
    REQUIRE(engine_client::run_item_operation(
        {.verb = engine_client::item_verb::wield, .item_id = live.front().id}));
    CHECK(you.primary_weapon().typeId() == itype_id("grenade_act"));
}

TEST_CASE(
    "an item operation leaves the weapon in hand for an item that cannot be wielded",
    "[client][interaction][mcp][engine_client_contract]") {
    const auto screen = screen_guard{};
    const auto guard = pickup_fixture_guard{};
    auto& you = get_avatar();
    REQUIRE_FALSE(you.wield(item::spawn("test_pipe")));
    you.set_part_hp_cur(bodypart_id("arm_l"), 0);
    auto& polearm = add_ground_item(itype_id("test_lucern_hammer"));
    REQUIRE_FALSE(you.can_wield(polearm).success());
    auto script = dialog_script{};
    const auto dialogs = scripted_dialogs{script};

    REQUIRE(engine_client::run_item_operation(
        {.verb = engine_client::item_verb::wield,
         .item_id = rows_of("test_lucern_hammer").front().id}));

    CHECK(script.reads == 0);
    CHECK(you.primary_weapon().typeId() == itype_id("test_pipe"));
    CHECK(ground_item_count(itype_id("test_lucern_hammer")) == 1);
}

/// Without storage there is no room for the old weapon, so the player is asked where it goes, and
/// one refusal keeps it in hand.
TEST_CASE("a cancelled unwield asks once", "[client][interaction][mcp][engine_client_contract]") {
    const auto screen = screen_guard{};
    const auto guard = pickup_fixture_guard{false};
    auto& you = get_avatar();
    REQUIRE_FALSE(you.wield(item::spawn("test_pipe")));
    add_ground_item(itype_id("hammer"));
    auto script = dialog_script{};
    const auto dialogs = scripted_dialogs{script};

    REQUIRE(engine_client::run_item_operation(
        {.verb = engine_client::item_verb::wield, .item_id = rows_of("hammer").front().id}));

    CHECK(script.reads == 1);
    CHECK(you.primary_weapon().typeId() == itype_id("test_pipe"));
}

/// The game is saved from under a dialog when a client's connection ends. The
/// question comes only when the inventory has no room.
TEST_CASE(
    "a charges item keeps its charges while the game asks where to put it",
    "[client][interaction][mcp][engine_client_contract]") {
    const auto screen = screen_guard{};
    const auto guard = pickup_fixture_guard{false};
    auto& you = get_avatar();
    const auto bits = itype_id("test_platinum_bit");
    REQUIRE_FALSE(you.wield(item::spawn(bits, calendar::turn, 30)));
    auto asked = 0;
    auto script = dialog_script{.look = [&] { asked = you.primary_weapon().charges; }};
    const auto dialogs = scripted_dialogs{script};

    REQUIRE(engine_client::run_item_operation(
        {.verb = engine_client::item_verb::unwield, .item_id = rows_of(bits.str()).front().id}));

    CHECK(script.reads == 1);
    CHECK(asked == 30);
    CHECK(you.primary_weapon().charges == 30);
}

/// Dragging the weapon onto the carried items already says where it goes. With room for it the game
/// asks nothing, although a worn holster would take it too, and the move costs what the menu's
/// "Store in inventory" does.
TEST_CASE(
    "a weapon that fits goes into the inventory without a question",
    "[client][interaction][mcp][engine_client_contract]") {
    const auto screen = screen_guard{};
    const auto guard = pickup_fixture_guard{};
    auto& you = get_avatar();
    you.worn.push_back(item::spawn("test_multi_holster"));
    REQUIRE_FALSE(you.wield(item::spawn("glock_19")));
    you.set_moves(1000);
    const auto cost = you.item_handling_cost(you.primary_weapon());
    auto script = dialog_script{};
    const auto dialogs = scripted_dialogs{script};

    REQUIRE(engine_client::run_item_operation(
        {.verb = engine_client::item_verb::unwield, .item_id = rows_of("glock_19").front().id}));

    CHECK(script.reads == 0);
    CHECK_FALSE(you.is_armed());
    const auto rows = rows_of("glock_19");
    REQUIRE(rows.size() == 1);
    CHECK(rows.front().slot == "carried");
    CHECK(you.moves == 1000 - cost);
}

/// A new weapon puts the old one away first; with room for the old one that is no question either.
TEST_CASE(
    "wielding another item stores the old weapon without a question",
    "[client][interaction][mcp][engine_client_contract]") {
    const auto screen = screen_guard{};
    const auto guard = pickup_fixture_guard{};
    auto& you = get_avatar();
    REQUIRE_FALSE(you.wield(item::spawn("test_pipe")));
    you.i_add(item::spawn("hammer"));
    auto script = dialog_script{};
    const auto dialogs = scripted_dialogs{script};

    REQUIRE(engine_client::run_item_operation(
        {.verb = engine_client::item_verb::wield, .item_id = rows_of("hammer").front().id}));

    CHECK(script.reads == 0);
    CHECK(you.primary_weapon().typeId() == itype_id("hammer"));
    const auto rows = rows_of("test_pipe");
    REQUIRE(rows.size() == 1);
    CHECK(rows.front().slot == "carried");
}

/// The water of a filled bucket would be spilled, which only the player may decide.
TEST_CASE(
    "putting away a weapon that would spill asks",
    "[client][interaction][mcp][engine_client_contract]") {
    const auto screen = screen_guard{};
    const auto guard = pickup_fixture_guard{};
    auto& you = get_avatar();
    auto bucket = item::spawn("test_bucket");
    bucket->put_in(item::spawn("water_clean", calendar::turn, 2));
    REQUIRE_FALSE(you.wield(std::move(bucket)));
    auto script = dialog_script{};
    const auto dialogs = scripted_dialogs{script};

    REQUIRE(engine_client::run_item_operation(
        {.verb = engine_client::item_verb::unwield, .item_id = rows_of("test_bucket").front().id}));

    CHECK(script.reads == 1);
    CHECK(you.primary_weapon().is_bucket_nonempty());
}

TEST_CASE(
    "stowing into a holster of several items draws none of them",
    "[client][interaction][mcp][engine_client_contract]") {
    const auto screen = screen_guard{};
    const auto guard = pickup_fixture_guard{};
    auto& you = get_avatar();
    auto vest = item::spawn("test_multi_holster");
    vest->put_in(item::spawn("glock_19"));
    you.i_add(std::move(vest));
    // Yes to drawing from the holster, then its first entry, which stows.
    auto script = dialog_script{.keys = {'Y', '\n'}};
    const auto dialogs = scripted_dialogs{script};

    REQUIRE(engine_client::run_item_operation(
        {.verb = engine_client::item_verb::wield,
         .item_id = rows_of("test_multi_holster").front().id}));

    CHECK_FALSE(you.is_armed());
    CHECK(rows_of("test_multi_holster").size() == 1);
    CHECK(you.inv_const_slice().front()->front()->contents.all_items_top().size() == 1);
}

TEST_CASE(
    "drawing from a holster of several items can stow a second one",
    "[client][interaction][mcp][engine_client_contract]") {
    const auto screen = screen_guard{};
    const auto guard = pickup_fixture_guard{};
    auto& you = get_avatar();
    auto vest = item::spawn("test_multi_holster");
    vest->put_in(item::spawn("glock_19"));
    you.i_add(std::move(vest));
    you.i_add(item::spawn("glock_19"));
    // Yes to drawing from the holster, then its first entry, which stows, then the first item.
    auto script = dialog_script{.keys = {'Y', '\n', '\n'}};
    const auto dialogs = scripted_dialogs{script};

    REQUIRE(engine_client::run_item_operation(
        {.verb = engine_client::item_verb::wield,
         .item_id = rows_of("test_multi_holster").front().id}));

    CHECK_FALSE(you.is_armed());
    CHECK(rows_of("glock_19").empty());
    const auto holsters = rows_of("test_multi_holster");
    REQUIRE(holsters.size() == 1);
    CHECK(holsters.front().facts.contents.front().count == 2);
}

/// The direction chooser reads input as the map view does, and ignores what is not a direction.
TEST_CASE(
    "an item operation is refused while the game asks for a direction",
    "[client][interaction][mcp][engine_client_contract]") {
    const auto screen = screen_guard{};
    const auto guard = pickup_fixture_guard{};
    add_ground_item(itype_id("test_longshirt"));
    const auto shirt = rows_of("test_longshirt").front().id;
    const auto running = game_session::running();
    const auto cleanup = on_out_of_scope([&] {
        game_client::memory::set_input_provider({});
        game_session::set_running(running);
    });
    game_session::set_running(true);
    engine_client::process_session().replace_world();
    auto asked = false;
    game_client::memory::set_input_provider([&](const int /*timeout*/) {
        const auto event = deliver(
            engine_client::item_operation{.verb = engine_client::item_verb::wear, .item_id = shirt});
        REQUIRE_FALSE(event);
        CHECK(event.error() == engine_client::error::not_ready);
        asked = true;
        return input_event(KEY_ESCAPE, input_event_t::keyboard);
    });

    choose_direction("Where?");

    CHECK(asked);
}

TEST_CASE(
    "a square's items are not offered to an avatar in its shell",
    "[client][interaction][mcp][engine_client_contract]") {
    const auto guard = pickup_fixture_guard{};
    auto& you = get_avatar();
    add_ground_item(itype_id("test_longshirt"));
    const auto shell = trait_id("SHELL2");
    you.set_mutation(shell);
    you.my_mutations[shell].powered = true;
    REQUIRE(you.has_active_mutation(shell));

    const auto row = rows_of("test_longshirt").front();

    CHECK_FALSE(std::ranges::contains(row.actions, "pickup"));
    CHECK_FALSE(engine_client::item_operation_stack({.item_id = row.id, .count = 1}));
}

TEST_CASE(
    "ground items in different condition make different rows",
    "[client][interaction][mcp][engine_client_contract]") {
    const auto guard = pickup_fixture_guard{};
    add_ground_item(itype_id("test_longshirt")).set_damage(1);
    add_ground_item(itype_id("test_longshirt")).set_damage(2);

    const auto rows = rows_of("test_longshirt");

    REQUIRE(rows.size() == 2);
    CHECK(rows[0].facts.damage->current != rows[1].facts.damage->current);
}

TEST_CASE(
    "the facts of a row of several items describe all of them",
    "[client][interaction][mcp][engine_client_contract]") {
    const auto guard = pickup_fixture_guard(false);
    for (const auto _ : std::views::iota(0, 2)) {
        auto& bottle = add_ground_item(itype_id("bottle_plastic"));
        bottle.put_in(item::spawn("water_clean", calendar::turn, 1));
        add_ground_item(itype_id("test_backpack"));
    }
    const auto one_bottle = item::spawn_temporary("bottle_plastic");
    const auto one_pack = item::spawn_temporary("test_backpack");

    const auto bottles = rows_of("bottle_plastic");
    REQUIRE(bottles.size() == 1);
    const auto& water = bottles.front().facts;
    CHECK(water.capacity_ml
          == std::optional<std::int64_t>{
              2 * units::to_milliliter(one_bottle->get_container_capacity())});
    REQUIRE(water.contents.size() == 1);
    CHECK(water.contents.front().count == 2);
    const auto packs = rows_of("test_backpack");
    REQUIRE(packs.size() == 1);
    CHECK(packs.front().facts.storage_ml
          == std::optional<std::int64_t>{2 * units::to_milliliter(one_pack->get_storage())});
}

TEST_CASE(
    "unlimited storage is worded as more than nothing",
    "[client][interaction][mcp][engine_client_contract]") {
    const auto guard = pickup_fixture_guard{};
    auto& you = get_avatar();
    const auto metric = override_option("VOLUME_UNITS", "l");
    you.set_mutation(trait_id("DEBUG_STORAGE"));

    const auto load = engine_client::carry_load_of(you);

    CAPTURE(load.volume_text);
    CHECK(load.volume_capacity_ml > 0);
    CHECK(load.volume_capacity_ml == units::to_milliliter(you.volume_capacity()));
    CHECK(load.volume_text.contains(
        string_format("%.2f", static_cast<double>(load.volume_capacity_ml) / 1000.0)));
}

TEST_CASE(
    "reading skills of the character adds none",
    "[client][interaction][mcp][engine_client_contract]") {
    const auto fresh = avatar{};
    const auto before = fresh.get_all_skills().size();

    fresh.get_skill_level_object(skill_id("melee"));

    CHECK(fresh.get_all_skills().size() == before);
}

TEST_CASE(
    "the skills tab of the character panel opens at a skill",
    "[client][interaction][mcp][engine_client_contract]") {
    const auto guard = screen_guard{};

    const auto tab = engine_client::panel_view({.panel = "character", .row = "skills"});

    REQUIRE(tab);
    CHECK(tab->focus_row.starts_with("skill:"));
}

namespace {

struct recording_mode final: special_game {
    std::vector<action_id> seen = {};
    auto post_action(const action_id act) -> void override { seen.push_back(act); }
};

struct tutorial_lessons_member {
    using type = std::map<tut_lesson, bool> tutorial_game::*;
    friend auto native_member(tutorial_lessons_member) -> type;
};
template struct native_test_member<tutorial_lessons_member, &tutorial_game::tutorials_seen>;

} // namespace

/// The pickup action schedules a transfer. The tutorial must wait for the actual item to move.
TEST_CASE("tutorial_pickup_waits_for_items_to_move", "[tutorial_pickup][client][mcp]") {
    const auto fixture = pickup_fixture_guard{};
    auto& you = get_avatar();
    auto& mode = g.get()->*native_member(mode_member{});
    auto tutorial = std::make_unique<tutorial_game>();
    auto& lessons = tutorial.get()->*native_member(tutorial_lessons_member{});
    auto previous = std::exchange(mode, std::move(tutorial));
    const auto cleanup = on_out_of_scope([&] { mode = std::move(previous); });
    const auto gun = itype_id("test_shotgun");
    const auto shirt = itype_id("test_longshirt");
    const auto picked = [&](const tut_lesson lesson) { return lessons[lesson]; };
    const auto start = [&](const itype_id& id, const std::uint64_t count) {
        const auto rows = rows_of(id.str());
        REQUIRE(rows.size() == 1);
        REQUIRE(engine_client::run_item_operation({.item_id = rows.front().id, .count = count}));
        REQUIRE(you.activity);
        mode->post_action(ACTION_PICKUP);
        CHECK_FALSE(picked(tut_lesson::LESSON_GOT_GUN));
        CHECK_FALSE(picked(tut_lesson::LESSON_GOT_ARMOR));
    };

    SECTION("a stale item is ignored when scheduling or examining") {
        you.last_item = shirt;
        mode->post_action(ACTION_EXAMINE);
        CHECK(picked(tut_lesson::LESSON_INTERACT));
        add_ground_item(gun);
        start(gun, 1);
        finish_pickup_activity(you);
        REQUIRE(ground_item_count(gun) == 0);
        CHECK(picked(tut_lesson::LESSON_GOT_GUN));
        CHECK_FALSE(picked(tut_lesson::LESSON_GOT_ARMOR));
    }
    SECTION("a transfer succeeds even when there was no last item") {
        you.last_item = itype_id::NULL_ID();
        add_ground_item(shirt);
        start(shirt, 1);
        // Constructing or destroying another mode must not disconnect the running tutorial.
        { const auto inactive = tutorial_game{}; }
        const auto unused = tutorial_game{};
        finish_pickup_activity(you);
        REQUIRE(ground_item_count(shirt) == 0);
        CHECK(picked(tut_lesson::LESSON_GOT_ARMOR));
    }
    SECTION("moving away cancels the transfer") {
        add_ground_item(gun);
        start(gun, 1);
        you.setpos(map_local_to_abs(get_map(), pickup_test_pos + point_rel_ms(1, 0)));
        finish_pickup_activity(you);
        CHECK(ground_item_count(gun) == 1);
        CHECK_FALSE(picked(tut_lesson::LESSON_GOT_GUN));
    }
    SECTION("declining a swap leaves the lesson unearned") {
        const auto screen = screen_guard{};
        auto answers = dialog_script{};
        const auto dialogs = scripted_dialogs(answers);
        you.worn.clear();
        add_ground_item(gun);
        start(gun, 1);
        finish_pickup_activity(you);
        CHECK(answers.reads > 0);
        CHECK(ground_item_count(gun) == 1);
        CHECK_FALSE(picked(tut_lesson::LESSON_GOT_GUN));
    }
    SECTION("a tutorial left before the transfer cannot earn a lesson") {
        add_ground_item(gun);
        start(gun, 1);
        auto held = std::exchange(mode, std::make_unique<special_game>());
        finish_pickup_activity(you);
        CHECK(ground_item_count(gun) == 0);
        CHECK_FALSE(picked(tut_lesson::LESSON_GOT_GUN));
    }
    SECTION("a vanished target has no lesson") {
        add_ground_item(shirt);
        start(shirt, 1);
        get_map().i_clear(pickup_test_pos);
        finish_pickup_activity(you);
        CHECK_FALSE(picked(tut_lesson::LESSON_GOT_ARMOR));
    }
    SECTION("a partial stack earns its lesson when the first item moves") {
        add_ground_item(shirt);
        add_ground_item(shirt);
        start(shirt, 2);
        you.set_moves(1);
        you.activity->do_turn(you);
        REQUIRE(ground_item_count(shirt) == 1);
        CHECK(picked(tut_lesson::LESSON_GOT_ARMOR));
        you.cancel_activity();
    }
}

/// The tutorial gives its lessons after the action that earns them.
TEST_CASE(
    "an item operation ends as the key's action does",
    "[client][interaction][mcp][engine_client_contract]") {
    const auto guard = screen_guard{};
    const auto fixture = pickup_fixture_guard(false);
    add_ground_item(itype_id("test_longshirt"));
    const auto shirt = rows_of("test_longshirt").front().id;
    auto& mode = g.get()->*native_member(mode_member{});
    auto held = std::make_unique<recording_mode>();
    auto& recorded = *held;
    auto previous = std::exchange(mode, std::move(held));
    const auto running = game_session::running();
    const auto cleanup = on_out_of_scope([&] {
        game_client::memory::set_input_provider({});
        game_session::set_running(running);
        mode = std::move(previous);
    });
    game_session::set_running(true);
    engine_client::process_session().replace_world();
    game_client::memory::set_input_provider([&](const int /*timeout*/) {
        const auto event = deliver(
            engine_client::item_operation{.verb = engine_client::item_verb::wear, .item_id = shirt});
        REQUIRE(event);
        return *event;
    });

    handle_action();

    CHECK(recorded.seen == std::vector<action_id>{ACTION_WEAR});
}

/// No other request reads the rows of a panel, so a list in one goes whole.
TEST_CASE(
    "a panel sends every row of a long list",
    "[client][interaction][mcp][engine_client_contract]") {
    auto list = engine_client::list_body{};
    for (const auto i : std::views::iota(0, 250)) {
        list.rows.push_back({.id = "row:" + std::to_string(i)});
    }
    list.total = list.rows.size();
    const auto view = engine_client::screen_view{
        .screen_id = "panel:test",
        .root = engine_client::component{.id = "rows", .body = std::move(list)}};

    CHECK(engine_client::serialize_screen_view(view).contains("row:249"));
}

TEST_CASE(
    "taking off a row costs what taking off by the key costs",
    "[client][interaction][mcp][engine_client_contract]") {
    const auto guard = pickup_fixture_guard{};
    auto& you = get_avatar();
    // As the take off key: the item is obtained, then taken off.
    you.worn.push_back(item::spawn("test_longshirt"));
    auto& first = *you.worn.back();
    you.set_moves(1000);
    first.obtain(you);
    you.takeoff(first);
    const auto native = 1000 - you.moves;
    you.worn.push_back(item::spawn("test_longshirt"));
    const auto rows = rows_of("test_longshirt");
    const auto worn = std::ranges::
        find(rows, std::optional<std::string>{"worn"}, &engine_client::inventory_entry::slot);
    REQUIRE(worn != rows.end());
    you.set_moves(1000);

    REQUIRE(engine_client::run_item_operation(
        {.verb = engine_client::item_verb::take_off, .item_id = worn->id}));

    CHECK(1000 - you.moves == native);
}

TEST_CASE(
    "a drop of part of a row takes only items of that row",
    "[client][interaction][mcp][engine_client_contract]") {
    const auto guard = pickup_fixture_guard{};
    auto& you = get_avatar();
    for (const auto _ : std::views::iota(0, 3)) { you.i_add(item::spawn("grenade")); }
    REQUIRE(you.inv_const_slice().front()->size() == 3);
    you.inv_const_slice().front()->front()->convert(itype_id("grenade_act"));
    const auto idle = rows_of("grenade");
    REQUIRE(idle.size() == 1);
    REQUIRE(idle.front().count == 2);

    REQUIRE(engine_client::run_item_operation(
        {.verb = engine_client::item_verb::drop, .item_id = idle.front().id, .count = 2}));
    REQUIRE(you.activity);
    process_activity(you);

    CHECK(ground_item_count(itype_id("grenade")) == 2);
    CHECK(ground_item_count(itype_id("grenade_act")) == 0);
    CHECK(rows_of("grenade_act").size() == 1);
}

TEST_CASE(
    "a weapon is put away only for one that can be taken up",
    "[client][interaction][mcp][engine_client_contract]") {
    const auto screen = screen_guard{};
    const auto guard = pickup_fixture_guard{};
    auto& you = get_avatar();
    auto script = dialog_script{};
    const auto dialogs = scripted_dialogs{script};

    SECTION("the new item cannot be wielded") {
        REQUIRE_FALSE(you.wield(item::spawn("test_pipe")));
        you.set_part_hp_cur(bodypart_id("arm_l"), 0);
        auto& polearm = add_ground_item(itype_id("test_lucern_hammer"));

        avatar_action::wield(polearm);

        CHECK(script.reads == 0);
        CHECK(you.primary_weapon().typeId() == itype_id("test_pipe"));
    }
    SECTION("the weapon in hand cannot be put away") {
        REQUIRE_FALSE(you.wield(item::spawn("test_no_unwield")));
        auto& hammer = add_ground_item(itype_id("hammer"));
        const auto before = Messages::size();

        avatar_action::wield(hammer);

        CHECK(script.reads == 0);
        CHECK(you.primary_weapon().typeId() == itype_id("test_no_unwield"));
        CHECK(Messages::size() > before);
    }
}

TEST_CASE(
    "an item that cannot be taken off costs nothing",
    "[client][interaction][mcp][engine_client_contract]") {
    const auto guard = pickup_fixture_guard{};
    auto& you = get_avatar();
    you.worn.push_back(item::spawn("test_no_takeoff"));
    const auto rows = rows_of("test_no_takeoff");
    REQUIRE(rows.size() == 1);
    you.set_moves(1000);

    engine_client::run_item_operation(
        {.verb = engine_client::item_verb::take_off, .item_id = rows.front().id});

    CHECK(you.moves == 1000);
}

/// The game of a client that fell behind is saved once the map reads, and not from under a prompt.
TEST_CASE(
    "a parting save waits for the map to read input",
    "[client][interaction][mcp][engine_client_contract]") {
    const auto screen = screen_guard{};
    const auto guard = pickup_fixture_guard{};
    auto saves = 0;
    auto parting = bn::mcp::parting_save{[&] { ++saves; }};

    SECTION("a prompt that stays open is cancelled a bounded number of times") {
        auto cancels = 0;
        while (cancels < 1000 && parting.cancels_prompt()) { ++cancels; }
        CHECK(cancels == 32);
        CHECK(saves == 0);
    }
    SECTION("the map saves at once") {
        const auto cleanup = on_out_of_scope([] { game_client::memory::set_input_provider({}); });
        auto cancelled = true;
        game_client::memory::set_input_provider([&](const int /*timeout*/) {
            cancelled = parting.cancels_prompt();
            return input_event(KEY_ESCAPE, input_event_t::keyboard);
        });
        auto context = get_default_mode_input_context();
        context.handle_input(0);
        CHECK_FALSE(cancelled);
        CHECK(saves == 1);
    }
}

TEST_CASE(
    "charges beyond 32 bits are counted in full",
    "[client][interaction][mcp][engine_client_contract]") {
    const auto guard = pickup_fixture_guard{};
    auto capacity = std::int64_t{0};
    for (const auto _ : std::views::iota(0, 11)) {
        // An empty card stacks apart from the others, and a new one holds a random amount.
        capacity += add_ground_item(itype_id("cash_card"), 1).ammo_capacity();
    }
    REQUIRE(capacity > std::numeric_limits<std::int32_t>::max());

    const auto rows = rows_of("cash_card");

    REQUIRE(rows.size() == 1);
    REQUIRE(rows.front().facts.charge);
    CHECK(rows.front().facts.charge->max == capacity);
}

TEST_CASE(
    "a square of very many items still makes a snapshot",
    "[client][interaction][mcp][engine_client_contract]") {
    const auto guard = pickup_fixture_guard{};
    const auto wire = [] {
        auto value = engine_client::snapshot{};
        auto character = engine_client::avatar_value{};
        character.ground = rows_of("bottle_plastic");
        auto rows = character.ground;
        value.value.world.avatar = std::move(character);
        return std::pair{std::move(rows), engine_client::serialize_snapshot(value)};
    };

    SECTION("equal contents make one entry") {
        for (const auto _ : std::views::iota(0, 1800)) {
            add_ground_item(itype_id("bottle_plastic"))
                .put_in(item::spawn("water_clean", calendar::turn, 1));
        }
        const auto [rows, snapshot] = wire();
        REQUIRE(rows.size() == 1);
        REQUIRE(rows.front().facts.contents.size() == 1);
        CHECK(rows.front().facts.contents.front().count == 1800);
        REQUIRE(snapshot);
        CHECK(snapshot->header.size() <= engine_client::maximum_inline_bytes);
    }
    SECTION("rows too many for a frame lose their facts, last first") {
        for (const auto i : std::views::iota(0, 600)) {
            add_ground_item(itype_id("bottle_plastic"))
                .set_var("item_label", "bottle " + std::to_string(i));
        }
        const auto [rows, snapshot] = wire();
        REQUIRE(rows.size() == 600);
        REQUIRE(snapshot);
        CHECK(snapshot->header.size() <= engine_client::maximum_inline_bytes);
        const auto sent = nlohmann::json::parse(snapshot->header).at("avatar").at("ground");
        REQUIRE(!sent.empty());
        CHECK(sent.front().contains("item"));
        CHECK_FALSE(sent.back().contains("item"));
    }
}
