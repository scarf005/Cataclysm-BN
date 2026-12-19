#include "avatar.h"
#include "cata_utility.h"
#include "catch/catch.hpp"
#include "client_screen_support.h"
#include "game.h"
#include "game_client/client_interaction.h"
#include "game_client/client_memory.h"
#include "input.h"
#include "inventory_ui.h"
#include "item.h"
#include "name.h"
#include "options_helpers.h"
#include "output.h"
#include "player_helpers.h"
#include "state_helpers.h"
#include "ui.h"
#include "utils/path_info.h"
#include "worldfactory.h"

#include <filesystem>
#include <fstream>
#include <functional>
#include <string>
#include <vector>

namespace {

using client_screen_test::cancel;
using client_screen_test::choose;
using client_screen_test::event_of;
using client_screen_test::run_action;
using client_screen_test::screen_guard;
using client_screen_test::snapshot_t;
using game_client::interaction_operation;

/// What a client sends at one input read of a screen.
using step = std::function<auto(const snapshot_t&)->input_event>;

/// Answers the input reads of `open` with `steps`, one each, and checks that all of them were read.
auto run_steps(const std::function<auto()->void>& open, const std::vector<step>& steps) -> void {
    auto reads = std::size_t{0};
    game_client::memory::set_input_provider([&](const int /*timeout*/) {
        CAPTURE(reads);
        REQUIRE(reads < steps.size());
        return steps[reads++](game_client::current_interaction());
    });
    open();
    CHECK(reads == steps.size());
}

/// Types `value` into the text field without confirming it.
auto type(const snapshot_t& snapshot, const std::string& value) -> input_event {
    REQUIRE(snapshot.field);
    return event_of(
        {.interaction = game_client::interaction_command{
             .input_id = snapshot.input_id,
             .operation = interaction_operation::fill,
             .target_id = snapshot.field->id,
             .value = value,
             .submit = false}});
}

struct key_binding {
    std::string action;
    std::string category;
    /// The key's name; empty leaves the action without a key.
    std::string key;
};

/// Binds an action to one key or to none until the guard ends.
class binding_guard {
public:
    explicit binding_guard(const key_binding& bound) {
        const auto keys =
            bound.key.empty()
                ? std::string{}
                : R"({"input_method": "keyboard", "key": ")" + bound.key + R"("})";
        std::ofstream(PATH_INFO::user_keybindings(), std::ios::binary)
            << R"([{"type": "keybinding", "id": ")" << bound.action << R"(", "category": ")"
            << bound.category << R"(", "bindings": [)" << keys << "]}]\n";
        inp_mngr.init();
    }
    binding_guard(const binding_guard&) = delete;
    auto operator=(const binding_guard&) -> binding_guard& = delete;
    ~binding_guard() {
        std::filesystem::remove(PATH_INFO::user_keybindings());
        inp_mngr.init();
    }
};

/// Opens world generation, goes to its last tab and answers that tab and its question with `steps`.
auto run_worldgen_confirm(const std::vector<step>& steps) -> WORLDINFO* {
    const auto next_tab = [](const std::string& context) {
        return [context](const snapshot_t& snapshot) {
            REQUIRE(snapshot.context == context);
            return run_action("NEXT_TAB");
        };
    };
    auto all = std::vector<step>{next_tab("MODMANAGER_DIALOG"), next_tab("OPTIONS")};
    all.insert(all.end(), steps.begin(), steps.end());
    auto factory = worldfactory{};
    auto* made = static_cast<WORLDINFO*>(nullptr);
    run_steps([&] { made = factory.make_new_world(); }, all);
    return made;
}

/// Answers the question whether to leave world generation with the row `id`.
auto answer_abort(const std::string& id) -> step {
    return [id](const snapshot_t& snapshot) {
        REQUIRE(snapshot.context == "YESNO");
        CHECK(snapshot.message.contains("abort World Generation"));
        return choose(snapshot, id);
    };
}

constexpr auto yes_row = "option:0";
constexpr auto no_row = "option:1";

} // namespace

/// A client can name an action or cancel instead of pressing a key. Screens that look the input up
/// again after a text field read it must get the same action as from the key, and nothing for an
/// action the screen does not have.
TEST_CASE("input_to_action resolves named actions and cancel", "[client][input][mcp]") {
    auto ctxt = input_context("YESNOQUIT");
    ctxt.register_action("YES");

    auto named = input_event{};
    named.type = input_event_t::keyboard;
    named.action = "YES";
    CHECK(ctxt.input_to_action(named) == "YES");
    // The name wins over the key that comes with it, which another action may share.
    named.sequence = {'n'};
    ctxt.register_action("NO");
    CHECK(ctxt.input_to_action(named) == "YES");
    named.action = "QUIT";
    CHECK(ctxt.input_to_action(named) == "ERROR");

    auto semantic = input_event{};
    semantic.type = input_event_t::interaction;
    semantic.interaction.emplace().operation = interaction_operation::cancel;
    CHECK(ctxt.input_to_action(semantic) == "ERROR");
    ctxt.register_action("QUIT");
    CHECK(ctxt.input_to_action(semantic) == "QUIT");
    semantic.interaction->operation = interaction_operation::fill;
    CHECK(ctxt.input_to_action(semantic) == "ERROR");

    CHECK(ctxt.input_to_action(input_event('y', input_event_t::keyboard)) == "YES");
}

/// Cancel on the last tab of world generation asks whether to leave. "No" must come back to the tab
/// with the name still typed, and "Yes" must leave without a world. The real tabs run, from the
/// first one on.
TEST_CASE("cancel on the world name asks to abort and keeps the name", "[client][worldgen][mcp]") {
    const auto guard = screen_guard{};
    auto* const made = run_worldgen_confirm({
        [](const auto& snapshot) { return type(snapshot, "Kept name"); },
        [](const auto& snapshot) {
            REQUIRE(snapshot.field);
            CHECK(snapshot.field->value == "Kept name");
            return cancel(snapshot);
        },
        answer_abort(no_row),
        [](const auto& snapshot) {
            REQUIRE(snapshot.field);
            CHECK(snapshot.field->value == "Kept name");
            return cancel(snapshot);
        },
        answer_abort(yes_row),
    });
    CHECK(made == nullptr);
}

/// The other commands of the last tab of world generation reach it by name. The random name must
/// replace the typed one, and QUIT must ask to leave like its key.
TEST_CASE("the world name tab runs actions a client names", "[client][worldgen][mcp]") {
    Name::load_from_file("tests/data/name.jsonc");
    const auto clear_names = on_out_of_scope([] { Name::clear(); });
    const auto guard = screen_guard{};
    auto* const made = run_worldgen_confirm({
        [](const auto& snapshot) { return type(snapshot, "Typed name"); },
        [](const auto&) { return run_action("PICK_RANDOM_WORLDNAME"); },
        [](const auto& snapshot) {
            REQUIRE(snapshot.field);
            CHECK_FALSE(snapshot.field->value.empty());
            CHECK(snapshot.field->value != "Typed name");
            return run_action("QUIT");
        },
        answer_abort(yes_row),
    });
    CHECK(made == nullptr);
}

/// With "Force Y/N in prompts" a typed `y` does not answer, so that it is not answered by accident.
/// An answer a client names is no typed key: it must count whichever key the player bound to it,
/// and also when the player bound none.
TEST_CASE("a case-sensitive prompt takes an answer by name", "[client][popup][mcp]") {
    const auto guard = screen_guard{};
    const auto force = override_option("FORCE_CAPITAL_YN", "true");
    auto answer = false;
    const auto ask = [&] { answer = query_yn("Continue?"); };
    const auto press = [](const int key) {
        return [key](const snapshot_t&) { return input_event(key, input_event_t::keyboard); };
    };
    SECTION("typed keys") {
        run_steps(ask, {press('y'), press('n'), press('Y')});
        CHECK(answer);
    }
    SECTION("a chosen row") {
        run_steps(ask, {[](const auto& snapshot) {
                      CHECK_FALSE(snapshot.allow_cancel);
                      return choose(snapshot, yes_row);
                  }});
        CHECK(answer);
    }
    SECTION("the action bound to a lower-case key") {
        const auto bound = binding_guard{{.action = "YES", .category = "YESNO", .key = "y"}};
        run_steps(ask, {[](const auto&) { return run_action("YES"); }});
        CHECK(answer);
    }
    SECTION("the action without a key") {
        const auto unbound = binding_guard{{.action = "YES", .category = "YESNO", .key = ""}};
        run_steps(ask, {[](const auto&) { return run_action("YES"); }});
        CHECK(answer);
    }
}

/// While the filter prompt of a list is open, the list still scrolls. DOWN named by a client must
/// move the selection to the second row, like the key.
TEST_CASE("a list scrolls by name while its filter is open", "[client][uilist][mcp]") {
    const auto guard = screen_guard{};
    auto menu = uilist{};
    menu.text = "List";
    menu.filtering = true;
    menu.addentry("first");
    menu.addentry("second");
    run_steps(
        [&] { menu.query(); },
        {
            [](const auto&) { return run_action("FILTER"); },
            [](const auto& snapshot) {
                REQUIRE(snapshot.field);
                REQUIRE(snapshot.choices.size() == 2);
                CHECK(snapshot.choices[0].selected);
                return run_action("DOWN");
            },
            [](const auto& snapshot) {
                REQUIRE(snapshot.field);
                REQUIRE(snapshot.choices.size() == 2);
                CHECK(snapshot.choices[1].selected);
                return cancel(snapshot);
            },
            [](const auto& snapshot) { return cancel(snapshot); },
        });
    CHECK(menu.ret == UILIST_CANCEL);
}

/// The keybindings screen reads its keys through a search field. QUIT named by a client must close
/// it and come back to the screen that opened it.
TEST_CASE("the keybindings screen closes by name", "[client][input][mcp]") {
    const auto guard = screen_guard{};
    auto ctxt = input_context("YESNOQUIT");
    ctxt.register_action("HELP_KEYBINDINGS");
    auto action = std::string{};
    run_steps(
        [&] { action = ctxt.handle_input(); },
        {
            [](const auto&) { return run_action("HELP_KEYBINDINGS"); },
            [](const auto& snapshot) {
                REQUIRE(snapshot.context == "HELP_KEYBINDINGS");
                return run_action("QUIT");
            },
        });
    CHECK(action == "HELP_KEYBINDINGS");
}

/// An item's inventory letter picks the item, and may be a key that an action of the list has too.
/// An action a client names carries that key, but must run the action: here the filter prompt opens
/// although an item has the filter's letter. The typed letter must still pick the item.
TEST_CASE("an inventory action by name is not an item's letter", "[client][inventory][mcp]") {
    clear_all_state();
    const auto cleanup = on_out_of_scope([] { clear_all_state(); });
    auto& you = get_avatar();
    // Before the guard turns the screens on: it feeds the avatar, which asks questions.
    clear_character(you);
    const auto guard = screen_guard{};
    auto& rock = you.i_add(item::spawn("rock"));
    rock.invlet = '/';
    REQUIRE(input_context("INVENTORY").key_bound_to("INVENTORY_FILTER") == "/");
    auto selector = inventory_pick_selector(you);
    selector.add_character_items(you);
    auto* picked = static_cast<item*>(nullptr);
    const auto open = [&] { picked = selector.execute(); };
    SECTION("by name") {
        run_steps(
            open,
            {
                [](const auto&) { return run_action("INVENTORY_FILTER"); },
                [](const auto& snapshot) {
                    REQUIRE(snapshot.field);
                    return cancel(snapshot);
                },
                [](const auto&) { return run_action("QUIT"); },
            });
        CHECK(picked == nullptr);
    }
    SECTION("by letter") {
        run_steps(open, {[](const auto&) { return input_event('/', input_event_t::keyboard); }});
        CHECK(picked == &rock);
    }
}

/// A digit typed in the drop list is a count. An action a client names may be bound to a digit, and
/// must run the action: here RIGHT marks the item to drop instead of asking for a count of it.
TEST_CASE("an inventory action by name is not a typed count", "[client][inventory][mcp]") {
    clear_all_state();
    const auto cleanup = on_out_of_scope([] { clear_all_state(); });
    auto& you = get_avatar();
    // Before the guard turns the screens on: it feeds the avatar, which asks questions.
    clear_character(you);
    const auto guard = screen_guard{};
    const auto bound = binding_guard{{.action = "RIGHT", .category = "INVENTORY", .key = "5"}};
    auto& rock = you.i_add(item::spawn("rock"));
    auto selector = inventory_drop_selector(you);
    selector.add_character_items(you);
    auto dropped = drop_locations{};
    run_steps(
        [&] { dropped = selector.execute(); },
        {
            [](const auto&) { return run_action("RIGHT"); },
            [](const auto&) { return run_action("CONFIRM"); },
        });
    REQUIRE(dropped.size() == 1);
    CHECK(&*dropped.front().loc == &rock);
}
