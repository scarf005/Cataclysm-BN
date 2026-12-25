#include "avatar.h"
#include "calendar.h"
#include "catch/catch.hpp"
#include "client_screen_support.h"
#include "debug.h"
#include "debug_menu.h"
#include "game.h"
#include "inventory.h"
#include "map/map.h"
#include "map_helpers.h"
#include "monster.h"
#include "mtype.h"
#include "mutation.h"
#include "player_helpers.h"
#include "state_helpers.h"
#include "type_id.h"
#include "uistate.h"

#include <algorithm>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace {

namespace ec = engine_client;
using namespace client_screen_test;

constexpr auto choose_row = "bn:choose:list:choices";
constexpr auto select_row = "bn:select:list:choices";
constexpr auto show_page = "bn:category:tabs:categories";

/// The highlighted choice of the menu, on whatever page of the list it is.
auto highlighted() -> game_client::interaction_choice {
    constexpr auto page = std::size_t{200};
    for (auto offset = std::size_t{0};; offset += page) {
        const auto part = game_client::current_interaction({.offset = offset, .limit = page});
        REQUIRE_FALSE(part.choices.empty());
        const auto found =
            std::ranges::find(part.choices, true, &game_client::interaction_choice::highlighted);
        if (found != part.choices.end()) { return *found; }
    }
}

auto affordance_of(const screen_view& top, const std::string& id) -> ec::affordance {
    CAPTURE(id);
    const auto found = std::ranges::find(top.affordances, id, &ec::affordance::id);
    REQUIRE(found != top.affordances.end());
    return *found;
}

auto offers(const screen_view& top, const int key) -> bool {
    return std::ranges::contains(top.affordances, key_id(key), &ec::affordance::id);
}

auto pages_of(const screen_view& top) -> std::vector<ec::tab_entry> {
    REQUIRE(top.root);
    const auto* const found = ec::find_component(*top.root, "tabs:categories");
    REQUIRE(found != nullptr);
    return std::get<ec::tabs_body>(found->body).tabs;
}

/// Answers the prompt for a text as a client does.
auto fill(const snapshot_t& snapshot, std::string text) -> input_event {
    REQUIRE(snapshot.field);
    return operate(
        snapshot,
        {.operation = game_client::interaction_operation::fill,
         .target = snapshot.field->id,
         .value = std::move(text)});
}

using step = std::function<auto(const snapshot_t&, const screen_view&)->input_event>;

/// Opens a menu and answers its inputs with `steps`, one after the other.
auto play(const std::function<auto()->void>& open, const std::vector<step>& steps) -> void {
    clear_all_state();
    clear_map();
    clear_character(get_avatar(), false);
    const auto state = restore_on_out_of_scope<uistatedata>(uistate);
    uistate = uistatedata{};
    const auto guard = screen_guard{};
    auto at = std::size_t{0};
    open_stack(open, [&](const snapshot_t& snapshot, const screen_view& top) {
        CAPTURE(at);
        REQUIRE(at < steps.size());
        return steps[at++](snapshot, top);
    });
    CHECK(at == steps.size());
}

auto leave(const snapshot_t& snapshot, const screen_view&) -> input_event {
    return cancel(snapshot);
}

} // namespace

/// A client was told nothing about a wish. It saw no word that the item was granted, nothing about
/// the item, and none of the keys that BN lists below it.
TEST_CASE("the item wish menu tells and offers what BN does", "[wish][screens][mcp]") {
    const auto rock = std::string("item:rock");
    const auto says = [](const std::string& text) {
        CAPTURE(text);
        CHECK(highlighted().description.contains(text));
    };
    play(
        [] { debug_menu::wishitem(&get_avatar()); },
        {
            [&](const snapshot_t& snapshot, const screen_view& top) {
                // The menu keeps only a line free for its tabs.
                CHECK(snapshot.message.empty());
                const auto container = affordance_of(top, key_id('f'));
                REQUIRE(container.args.row);
                CHECK(container.args.row->component_id == "list:choices");
                CHECK_FALSE(affordance_of(top, key_id('F')).args.row);
                CHECK_FALSE(affordance_of(top, key_id('E')).args.row);
                CHECK(affordance_of(top, select_row).role == "select");
                const auto pages = pages_of(top);
                REQUIRE(pages.size() > 1);
                CHECK(pages.front().label == "ALL");
                CHECK(pages.front().selected);
                return invoke_event(top, select_row, {.row = "item:water"});
            },
            [&](const snapshot_t&, const screen_view& top) {
                CHECK(top.focus_row == "item:water");
                CHECK(highlighted().identity == "item:water");
                // BN puts a liquid in its container.
                says("water (in default container)");
                says("Volume");
                return invoke_event(top, key_id('f'), {.row = rock});
            },
            [&](const snapshot_t& snapshot, const screen_view&) {
                CHECK(snapshot.message == "Select a container");
                return choose(snapshot, "entry:1");
            },
            [&](const snapshot_t&, const screen_view& top) {
                CHECK(top.focus_row == rock);
                says("rock (in ");
                return invoke_event(top, key_id('f'), {.row = rock});
            },
            [&](const snapshot_t& snapshot, const screen_view&) {
                return choose(snapshot, "entry:0");
            },
            [&](const snapshot_t&, const screen_view& top) {
                CHECK_FALSE(highlighted().description.contains("rock (in "));
                return invoke_event(top, key_id('F'));
            },
            [&](const snapshot_t& snapshot, const screen_view&) {
                return fill(snapshot, "FILTHY");
            },
            [&](const snapshot_t&, const screen_view& top) {
                says("rock (flagged)");
                return invoke_event(top, key_id('E'));
            },
            [&](const snapshot_t& snapshot, const screen_view& top) {
                CHECK(snapshot.message.contains("Select any item to spawn everything"));
                return invoke_event(top, key_id('E'));
            },
            [&](const snapshot_t& snapshot, const screen_view& top) {
                CHECK(snapshot.message.empty());
                return invoke_event(top, choose_row, {.row = rock});
            },
            [&](const snapshot_t& snapshot, const screen_view&) {
                CHECK(snapshot.title == "How many?");
                return fill(snapshot, "2");
            },
            [&](const snapshot_t& snapshot, const screen_view& top) {
                CHECK(snapshot.message.starts_with("Wish granted."));
                return invoke_event(top, select_row, {.row = "item:water"});
            },
            [&](const snapshot_t& snapshot, const screen_view& top) {
                // It stays until the next choice, also for a client that moves its cursor.
                CHECK(snapshot.message.starts_with("Wish granted."));
                return invoke_event(top, show_page, {.row = "category:1"});
            },
            [&](const snapshot_t& snapshot, const screen_view& top) {
                CHECK(pages_of(top)[1].selected);
                CHECK_FALSE(pages_of(top)[0].selected);
                CHECK(snapshot.choice_total > 0);
                return invoke_event(top, choose_row, {.row = highlighted().identity});
            },
            leave,
            [&](const snapshot_t& snapshot, const screen_view&) {
                CHECK(snapshot.message.empty());
                return cancel(snapshot);
            },
        });
    auto& you = get_avatar();
    you.invalidate_crafting_inventory();
    CHECK(you.crafting_inventory().charges_of(itype_id("rock")) == 2);
}

TEST_CASE("the mutation wish menu tells and offers what BN does", "[wish][screens][mcp]") {
    auto& you = get_avatar();
    const auto hearing = trait_id("GOODHEARING");
    const auto pretty = trait_id("PRETTY");
    const auto messages = capture_debugmsg_during([&] {
        play(
            [&] {
                // Not a base trait.
                you.set_mutation(hearing);
                debug_menu::wishmutate(&you);
            },
            {
                [&](const snapshot_t&, const screen_view& top) {
                    REQUIRE(affordance_of(top, key_id('t')).args.row);
                    CHECK(pages_of(top).front().label == "ALL");
                    return invoke_event(top, key_id('t'), {.row = "mutation:GOODHEARING"});
                },
                [&](const snapshot_t&, const screen_view& top) {
                    CHECK(you.has_trait(hearing));
                    CHECK(you.has_base_trait(hearing));
                    CHECK(highlighted().identity == "mutation:GOODHEARING");
                    CHECK(highlighted().description.contains("Id: GOODHEARING"));
                    CHECK(highlighted().description.contains("pts: "));
                    CHECK(highlighted().description.contains(hearing->desc()));
                    return invoke_event(top, "bn:filter:list:choices", {.text = pretty->name()});
                },
                [&](const snapshot_t&, const screen_view&) {
                    // The row went away while the client pressed the key on it.
                    CHECK(highlighted().identity != "mutation:GOODHEARING");
                    auto late = press('t');
                    late.interaction->arguments->row = "mutation:GOODHEARING";
                    return late;
                },
                [&](const snapshot_t&, const screen_view& top) {
                    CHECK(you.has_base_trait(hearing));
                    return invoke_event(top, choose_row, {.row = "mutation:PRETTY"});
                },
                [&](const snapshot_t& snapshot, const screen_view&) {
                    CHECK(snapshot.message.starts_with("PRETTY Mutation changes: "));
                    return cancel(snapshot);
                },
            });
    });
    CHECK(messages.empty());
}

TEST_CASE("the monster wish menu tells and offers what BN does", "[wish][screens][mcp]") {
    auto& you = get_avatar();
    const auto zombie = std::string("monster:mon_zombie");
    auto at = tripoint_bub_ms();
    play(
        [&] {
            at = you.bub_pos() + tripoint(5, 0, 0);
            debug_menu::wishmonster(at);
        },
        {
            [&](const snapshot_t&, const screen_view& top) {
                CHECK(offers(top, 'h'));
                // There is no group to make smaller.
                CHECK_FALSE(offers(top, 'd'));
                return invoke_event(top, select_row, {.row = zombie});
            },
            [&](const snapshot_t&, const screen_view& top) {
                CHECK(highlighted().description.contains("zombie (0)"));
                return invoke_event(top, key_id('f'));
            },
            [&](const snapshot_t&, const screen_view& top) {
                return invoke_event(top, key_id('i'));
            },
            [&](const snapshot_t&, const screen_view& top) {
                CHECK(highlighted().description.contains("zombie (1) (friendly)"));
                CHECK(
                    highlighted().description.contains(mtype_id("mon_zombie")->get_description()));
                CHECK(offers(top, 'd'));
                return invoke_event(top, choose_row, {.row = zombie});
            },
            [&](const snapshot_t& snapshot, const screen_view&) {
                CHECK(snapshot.message.starts_with("Spawned 9 monsters"));
                return cancel(snapshot);
            },
        });
    const auto* const spawned = g->critter_at<monster>(at);
    REQUIRE(spawned != nullptr);
    CHECK(spawned->type->id == mtype_id("mon_zombie"));
    CHECK(spawned->friendly == -1);
}
