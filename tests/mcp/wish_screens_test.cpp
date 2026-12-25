#include "avatar.h"
#include "calendar.h"
#include "catch/catch.hpp"
#include "client_screen_support.h"
#include "debug.h"
#include "debug_menu.h"
#include "effect.h"
#include "game.h"
#include "inventory.h"
#include "item.h"
#include "map/map.h"
#include "map_helpers.h"
#include "monster.h"
#include "mtype.h"
#include "mutation.h"
#include "player_helpers.h"
#include "replay/replay.h"
#include "replay_scope.h"
#include "skill.h"
#include "state_helpers.h"
#include "type_id.h"
#include "uistate.h"

#include <algorithm>
#include <functional>
#include <map>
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

/// Every row of the menu, on all pages of the list.
auto all_choices() -> std::vector<game_client::interaction_choice> {
    constexpr auto page = std::size_t{200};
    auto all = std::vector<game_client::interaction_choice>{};
    for (;;) {
        const auto part = game_client::current_interaction({.offset = all.size(), .limit = page});
        if (part.choices.empty()) { return all; }
        all.insert(all.end(), part.choices.begin(), part.choices.end());
    }
}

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
            [&](const snapshot_t& snapshot, const screen_view&) { return fill(snapshot, "FIT"); },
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

/// The keys of the effect menu that work on a row came as plain actions, so a client could not say
/// which effect it means: they took the row that the native cursor was on, the first one.
TEST_CASE("the effect menu takes the row that a client names", "[wish][screens][mcp]") {
    auto& you = get_avatar();
    const auto grabbed = efftype_id("grabbed");
    const auto downed = efftype_id("downed");
    const auto global = [](const efftype_id& id) { return "effect:global:" + id.str(); };
    const auto key_of = [](const screen_view& top, const std::string& name) {
        const auto named = std::ranges::count(top.affordances, name, &ec::affordance::label);
        CAPTURE(name);
        // The plain action is not offered beside it.
        REQUIRE(named == 1);
        const auto found = std::ranges::find(top.affordances, name, &ec::affordance::label);
        REQUIRE(found->args.row);
        return found->id;
    };
    play(
        [&] {
            you.add_effect(grabbed, 5_minutes);
            you.add_effect(downed, 5_minutes);
            debug_menu::effect_edit_menu(you);
        },
        {
            [&](const snapshot_t&, const screen_view& top) {
                CHECK(affordance_of(top, "ADD_NEW_EFFECT").label == "Add new effect");
                return invoke_event(top, key_of(top, "Change intensity"), {.row = global(grabbed)});
            },
            [](const snapshot_t& snapshot, const screen_view&) { return fill(snapshot, "2"); },
            [&](const snapshot_t&, const screen_view& top) {
                // Only the row that was named changes. The new list starts at its top, as in BN.
                CHECK(you.get_effect(grabbed).get_intensity() == 2);
                CHECK(you.get_effect(downed).get_intensity() == 1);
                CHECK(you.has_effect(downed));
                return invoke_event(
                    top, key_of(top, "Remove effect(s) at cursor"), {.row = global(downed)});
            },
            [&](const snapshot_t&, const screen_view&) {
                CHECK_FALSE(you.has_effect(downed));
                CHECK(you.has_effect(grabbed));
                const auto rows = all_choices();
                CHECK_FALSE(std::ranges::contains(
                    rows, global(downed), &game_client::interaction_choice::identity));
                return run_action("ADD_NEW_EFFECT");
            },
            [&](const snapshot_t&, const screen_view& top) {
                return invoke_event(top, select_row, {.row = "effect:downed"});
            },
            [&](const snapshot_t&, const screen_view&) {
                const auto text = highlighted().description;
                CHECK(text.contains("ID: downed"));
                CHECK(text.contains("Body part: Global"));
                CHECK(text.contains("Force: No"));
                CHECK(text.contains("Permanent: "));
                return run_action("TOGGLE_FORCE");
            },
            [&](const snapshot_t&, const screen_view& top) {
                CHECK(highlighted().description.contains("Force: Yes"));
                return invoke_event(top, choose_row, {.row = "effect:downed"});
            },
            [&](const snapshot_t& snapshot, const screen_view&) {
                CHECK(you.has_effect(downed));
                return cancel(snapshot);
            },
        });
}

/// The arrow keys that change a level, and the line that tells the new one, were only drawn.
TEST_CASE("the skill menu tells and offers what BN does", "[wish][screens][mcp]") {
    auto& you = get_avatar();
    const auto cooking = skill_id("cooking");
    const auto row = std::string("skill:cooking");
    const auto message = [&](const int level) {
        return cooking->name() + " set to " + std::to_string(level);
    };
    play(
        [&] {
            you.set_skill_level(cooking, 0);
            debug_menu::wishskill(&you);
        },
        {
            [&](const snapshot_t& snapshot, const screen_view& top) {
                CHECK(snapshot.message == "Select a skill to modify");
                return invoke_event(top, key_id(KEY_RIGHT), {.row = row});
            },
            [&](const snapshot_t& snapshot, const screen_view& top) {
                CHECK(you.get_skill_level(cooking) == 1);
                CHECK(snapshot.message.ends_with(message(1)));
                CHECK(highlighted().identity == row);
                CHECK(highlighted().label.contains("@ 1: "));
                return invoke_event(top, key_id(KEY_LEFT), {.row = row});
            },
            [&](const snapshot_t& snapshot, const screen_view& top) {
                CHECK(you.get_skill_level(cooking) == 0);
                CHECK(snapshot.message.ends_with(message(0)));
                // No level is below 0.
                return invoke_event(top, key_id(KEY_LEFT), {.row = row});
            },
            [&](const snapshot_t&, const screen_view& top) {
                CHECK(you.get_skill_level(cooking) == 0);
                return invoke_event(top, choose_row, {.row = row});
            },
            [](const snapshot_t& snapshot, const screen_view&) {
                return choose(snapshot, "entry:7");
            },
            [&](const snapshot_t& snapshot, const screen_view& top) {
                CHECK(you.get_skill_level(cooking) == 7);
                CHECK(snapshot.message.ends_with(message(7)));
                // The first row is no skill.
                return invoke_event(top, key_id(KEY_RIGHT), {.row = "entry:0"});
            },
            [&](const snapshot_t& snapshot, const screen_view&) {
                CHECK(you.get_skill_level(cooking) == 7);
                return cancel(snapshot);
            },
        });
}

/// The filter leaves no row, and the key t read the trait before the first one.
TEST_CASE("the key of a wish menu without rows does nothing", "[wish][screens][mcp]") {
    auto& you = get_avatar();
    const auto none = [](const snapshot_t&, const screen_view& top) {
        return invoke_event(top, "bn:filter:list:choices", {.text = "no such name"});
    };
    SECTION("mutations") {
        const auto messages = capture_debugmsg_during([&] {
            play([&] { debug_menu::wishmutate(&you); },
                 {none,
                  [](const snapshot_t& snapshot, const screen_view&) {
                      CHECK(snapshot.choice_total == 0);
                      return press('t');
                  },
                  leave});
        });
        CHECK(messages.empty());
    }
    SECTION("effects") {
        play([&] { debug_menu::effect_edit_menu(you); },
             {none,
              [](const snapshot_t& snapshot, const screen_view&) {
                  CHECK(snapshot.choice_total == 0);
                  return run_action("REMOVE");
              },
              leave});
    }
}

/// Many items share a name. The client says which row it means by the id of the item.
TEST_CASE("a wish key takes the row it was pressed on, not its namesake", "[wish][screens][mcp]") {
    auto twin = std::string{};
    play([] { debug_menu::wishitem(&get_avatar()); },
         {
             [&](const snapshot_t&, const screen_view& top) {
                 auto first_of = std::map<std::string, std::string>{};
                 for (const auto& choice : all_choices()) {
                     if (!first_of.emplace(choice.label, choice.identity).second) {
                         twin = choice.identity;
                         break;
                     }
                 }
                 REQUIRE_FALSE(twin.empty());
                 return invoke_event(top, key_id('f'), {.row = twin});
             },
             [&](const snapshot_t& snapshot, const screen_view&) {
                 CHECK(snapshot.message == "Select a container");
                 return cancel(snapshot);
             },
             [&](const snapshot_t& snapshot, const screen_view&) {
                 CHECK(highlighted().identity == twin);
                 return cancel(snapshot);
             },
         });
}

TEST_CASE("a cancelled container question changes no wish", "[wish][screens][mcp]") {
    const auto ask = [](const std::string& id) -> step {
        return [id](const snapshot_t&, const screen_view& top) {
            return invoke_event(top, key_id('f'), {.row = id});
        };
    };
    play([] { debug_menu::wishitem(&get_avatar()); },
         {
             ask("item:rock"),
             leave,
             [&](const snapshot_t& snapshot, const screen_view& top) {
                 CHECK(highlighted().identity == "item:rock");
                 CHECK_FALSE(highlighted().description.contains("rock (in "));
                 return ask("item:rock")(snapshot, top);
             },
             [](const snapshot_t& snapshot, const screen_view&) {
                 return choose(snapshot, "entry:1");
             },
             ask("item:rock"),
             leave,
             [](const snapshot_t& snapshot, const screen_view&) {
                 CHECK(highlighted().description.contains("rock (in "));
                 return cancel(snapshot);
             },
         });
}

TEST_CASE("the keys for the tabs turn the pages of the item wish menu", "[wish][screens][mcp]") {
    const auto turn = [](const std::string& action, const std::size_t expected) -> step {
        return [=](const snapshot_t&, const screen_view& top) {
            const auto pages = pages_of(top);
            const auto shown = std::ranges::find(pages, true, &ec::tab_entry::selected);
            REQUIRE(shown != pages.end());
            CHECK(shown - pages.begin() == static_cast<std::ptrdiff_t>(expected % pages.size()));
            // They navigate, so a client draws no buttons for them beside the tabs.
            CHECK(affordance_of(top, action).role == "navigate");
            return invoke_event(top, action);
        };
    };
    play([] { debug_menu::wishitem(&get_avatar()); },
         {
             turn("NEXT_TAB", 0),
             turn("NEXT_TAB", 1),
             turn("PREV_TAB", 2),
             turn("PREV_TAB", 1),
             turn("PREV_TAB", 0),
             [](const snapshot_t& snapshot, const screen_view& top) {
                 CHECK(pages_of(top).back().selected);
                 return cancel(snapshot);
             },
         });
}

/// The recorded inputs name rows and pages. Playback asks no client, so they alone must do the
/// same to a new game.
TEST_CASE("replays wishes with their rows, pages and keys", "[wish][screens][mcp][replay]") {
    const auto scope = replay_scope{};
    const auto dir = scope.root / "replay";
    auto& you = get_avatar();
    const auto hearing = trait_id("GOODHEARING");
    const auto rock = std::string("item:rock");
    const auto steps = std::vector<step>{
        [&](const snapshot_t&, const screen_view& top) {
            return invoke_event(top, key_id('t'), {.row = "mutation:GOODHEARING"});
        },
        leave,
        [](const snapshot_t&, const screen_view& top) {
            return invoke_event(top, show_page, {.row = "category:1"});
        },
        [](const snapshot_t&, const screen_view& top) {
            return invoke_event(top, show_page, {.row = "category:0"});
        },
        [&](const snapshot_t&, const screen_view& top) {
            return invoke_event(top, select_row, {.row = rock});
        },
        [&](const snapshot_t&, const screen_view& top) {
            return invoke_event(top, key_id('f'), {.row = rock});
        },
        [](const snapshot_t& snapshot, const screen_view&) { return choose(snapshot, "entry:1"); },
        [&](const snapshot_t&, const screen_view& top) {
            return invoke_event(top, choose_row, {.row = rock});
        },
        [](const snapshot_t& snapshot, const screen_view&) { return fill(snapshot, "3"); },
        leave,
    };
    struct result {
        bool is_base_trait = false;
        std::vector<std::string> items;
        auto operator==(const result&) const -> bool = default;
    };
    const auto run = [&](const bool is_recording) {
        clear_all_state();
        clear_map();
        clear_character(you, false);
        you.set_mutation(hearing);
        const auto state = restore_on_out_of_scope<uistatedata>(uistate);
        uistate = uistatedata{};
        const auto guard = screen_guard{};
        auto at = std::size_t{0};
        game_client::memory::set_input_provider([&](const int /*timeout*/) {
            // Playback reads the client only to wait as long as the player did.
            if (!is_recording) { return input_event(0, input_event_t::timeout); }
            CAPTURE(at);
            REQUIRE(at < steps.size());
            return steps[at++](game_client::current_interaction(), top_screen_now());
        });
        replay::start();
        debug_menu::wishmutate(&you);
        debug_menu::wishitem(&you);
        CHECK(replay::active());
        replay::stop();
        CHECK(at == (is_recording ? steps.size() : 0));
        auto done = result{.is_base_trait = you.has_base_trait(hearing)};
        // A character without pockets drops them.
        for (const auto* const carried : you.inv_dump()) { done.items.push_back(carried->tname()); }
        for (const auto* const dropped : get_map().i_at(you.bub_pos())) {
            done.items.push_back(dropped->tname());
        }
        return done;
    };
    REQUIRE(replay::record_to(dir, "w"));
    const auto recorded = run(true);
    CHECK(recorded.is_base_trait);
    CHECK(recorded.items.size() >= 3);
    REQUIRE(replay::play_from(dir));
    CHECK(run(false) == recorded);
}
