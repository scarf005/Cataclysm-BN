#include "avatar.h"
#include "cata_utility.h"
#include "catch/catch.hpp"
#include "client_screen_support.h"
#include "cursesdef.h"
#include "engine_client/engine_client_component.h"
#include "engine_client/engine_client_contract.h"
#include "game_client/client_command.h"
#include "game_client/client_input.h"
#include "game_client/client_interaction.h"
#include "game_client/client_memory.h"
#include "game_client/client_memory_scope.h"
#include "input.h"
#include "magic/magic.h"
#include "output.h"
#include "state_helpers.h"

#include <algorithm>
#include <nlohmann/json.hpp>
#include <ranges>
#include <string>
#include <variant>
#include <vector>

namespace {
namespace ec = engine_client;
using json = nlohmann::json;

using client_screen_test::screen_guard;

auto captured() -> ec::boundary_state {
    const auto state = ec::capture_boundary(
        {.epoch = "epoch:spells",
         .ready =
             {.phase = "waiting_for_input",
              .game_ready = true,
              .accepts_interaction_commands = true,
              .accepts_registered_actions = true}});
    REQUIRE(state.has_value());
    return *state;
}

using client_screen_test::run_action;

/// The input a client's invoke of `affordance` becomes.
auto invoke(const ec::boundary_state& state, const ec::invoke_operation& request) -> input_event {
    const auto operation = ec::resolve_invoke(state, request);
    REQUIRE(operation.has_value());
    REQUIRE(std::holds_alternative<ec::semantic_operation>(*operation));
    auto input = game_client::input_command{};
    input.interaction = std::get<ec::semantic_operation>(*operation).command;
    input.interaction->input_id = game_client::current_interaction().input_id;
    const auto result =
        game_client::resolve_input_command(input, game_client::memory::screen_size());
    REQUIRE(result.has_value());
    return *result;
}

auto rows(const ec::screen_view& screen) -> const std::vector<ec::row>& {
    REQUIRE(screen.root);
    const auto* const found = ec::find_component(*screen.root, "list:choices");
    REQUIRE(found != nullptr);
    REQUIRE(std::holds_alternative<ec::list_body>(found->body));
    return std::get<ec::list_body>(found->body).rows;
}
auto spell_rows(const ec::screen_view& screen) -> std::vector<ec::row> {
    return rows(screen)
         | std::views::filter([](const auto& row) { return row.id.starts_with("spell:"); })
         | std::ranges::to<std::vector>();
}
auto column_of(const ec::row& row, const std::string& key) -> std::string {
    const auto found = std::ranges::find(row.columns, key, &game_client::interaction_column::key);
    return found == row.columns.end() ? std::string{} : found->value;
}

struct knowing_guard {
    avatar& you = get_avatar();
    ~knowing_guard() { you.magic = pimpl<known_magic>(); }
};

} // namespace

TEST_CASE(
    "the spell menu lists a spell by its identity with its figures and keys",
    "[spell_menu][engine_client_component]") {
    clear_all_state();
    const auto guard = screen_guard{};
    const auto knowing = knowing_guard{};
    auto& you = get_avatar();
    you.magic->learn_spell(spell_id("test_spell_pew"), you, true);
    auto step = 0;
    game_client::memory::set_input_provider([&](const int /*timeout*/) {
        const auto state = captured();
        const auto screen = ec::top_screen(state);
        const auto spells = spell_rows(screen);
        REQUIRE(spells.size() == 1);
        const auto& pew = spells.front();
        switch (step++) {
            case 0:
                CHECK(pew.id == "spell:test_spell_pew");
                CHECK(column_of(pew, "spell_level")
                      == std::to_string(
                          you.magic->get_spell(spell_id("test_spell_pew")).get_level()));
                CHECK_FALSE(column_of(pew, "failure_chance").empty());
                CHECK_FALSE(column_of(pew, "casting_cost").empty());
                CHECK_FALSE(column_of(pew, "casting_time").empty());
                CHECK_FALSE(column_of(pew, "range").empty());
                CHECK(pew.description.find("Casting Time") != std::string::npos);
                CHECK_FALSE(pew.favorite);
                CHECK(std::ranges::none_of(rows(screen), [](const auto& row) {
                    return row.id.starts_with("action:key:") || row.id.starts_with("bn:key:");
                }));
                CHECK(std::ranges::any_of(screen.affordances, [](const auto& offered) {
                    return offered.label == "Assign spell hotkey"
                        && offered.id.starts_with("bn:key:");
                }));
                // A row is named by what it is: its place in the list names nothing.
                CHECK(
                    ec::resolve_invoke(
                        state,
                        {.affordance_id = "bn:choose:list:choices", .args = {.row = "entry:0"}})
                        .error()
                    == ec::error::invalid_arguments);
                return run_action("TOGGLE_FAVORITE");
            case 1:
                CHECK(pew.id == "spell:test_spell_pew");
                CHECK(pew.favorite);
                return invoke(
                    state, {.affordance_id = "bn:choose:list:choices", .args = {.row = pew.id}});
            default:
                FAIL("the spell menu outlived its choice");
                return run_action("QUIT");
        }
    });
    const auto selected = you.magic->select_spell(you);
    CHECK(step == 2);
    CHECK(selected == 0);
}

TEST_CASE(
    "the spell menu details do not change between reads for any known spell",
    "[spell_menu][engine_client_component]") {
    clear_all_state();
    const auto guard = screen_guard{};
    const auto knowing = knowing_guard{};
    auto& you = get_avatar();
    std::ranges::for_each(spell_type::get_all(), [&](const auto& type) {
        you.magic->learn_spell(type.id, you, true);
    });
    auto reads = 0;
    game_client::memory::set_input_provider([&](const int /*timeout*/) {
        ++reads;
        const auto first = spell_rows(ec::top_screen(captured()));
        const auto second = spell_rows(ec::top_screen(captured()));
        REQUIRE(first.size() == second.size());
        CHECK(first.size() > 1);
        for (const auto i : std::views::iota(std::size_t{}, first.size())) {
            INFO(first[i].id);
            CHECK(first[i].id.starts_with("spell:"));
            CHECK(first[i].description == second[i].description);
        }
        return run_action("QUIT");
    });
    you.magic->select_spell(you);
    CHECK(reads == 1);
}

/// The pages of the spell menu come and go with the favorites. A client sees the page that BN
/// names above the list, and turns to another.
TEST_CASE("the spell menu shows its categories as tabs", "[spell_menu][engine_client_component]") {
    clear_all_state();
    const auto guard = screen_guard{};
    const auto knowing = knowing_guard{};
    auto& you = get_avatar();
    for (const auto* const id : {"test_spell_pew", "test_spell_pew_melee"}) {
        you.magic->learn_spell(spell_id(id), you, true);
    }
    const auto tabs = [](const ec::screen_view& screen) {
        const auto* const found = ec::find_component(*screen.root, "tabs:categories");
        return found == nullptr
                 ? std::vector<ec::tab_entry>{}
                 : std::get<ec::tabs_body>(found->body).tabs;
    };
    auto step = 0;
    client_screen_test::open_stack(
        [&] { you.magic->select_spell(you); },
        [&](const auto& snapshot, const ec::screen_view& screen) {
            switch (step++) {
                case 0:
                    CHECK(tabs(screen).empty());
                    CHECK(spell_rows(screen).size() == 2);
                    return run_action("TOGGLE_FAVORITE");
                case 1: {
                    const auto pages = tabs(screen);
                    REQUIRE(pages.size() == 2);
                    CHECK(pages[0].label == "All");
                    CHECK(pages[0].selected);
                    CHECK(pages[1].label == "Favorites");
                    return client_screen_test::
                        invoke_event(screen, "bn:category:tabs:categories", {.row = pages[1].id});
                }
                case 2:
                    CHECK(tabs(screen)[1].selected);
                    REQUIRE(spell_rows(screen).size() == 1);
                    CHECK(spell_rows(screen).front().favorite);
                    // The last favorite takes its page along.
                    return run_action("TOGGLE_FAVORITE");
                case 3:
                    CHECK(tabs(screen).empty());
                    CHECK(spell_rows(screen).size() == 2);
                    return client_screen_test::cancel(snapshot);
                default:
                    FAIL("the spell menu outlived its cancel");
                    return client_screen_test::cancel(snapshot);
            }
        });
    CHECK(step == 4);
}
