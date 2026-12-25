#include "avatar.h"
#include "cata_utility.h"
#include "catch/catch.hpp"
#include "client_screen_support.h"
#include "computer.h"
#include "computer_session.h"
#include "engine_client/engine_client_component.h"
#include "engine_client/engine_client_contract.h"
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
#include "string_input_popup.h"
#include "ui.h"
#include "utils/path_info.h"
#include "worldfactory.h"

#include <expected>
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

namespace ec = engine_client;

/// The boundary a client reads while the screen waits for input.
auto boundary_now() -> ec::boundary_state {
    const auto state = ec::capture_boundary(
        {.epoch = "epoch:test",
         .ready = {.phase = "waiting_for_input",
                   .accepts_interaction_commands = true,
                   .accepts_registered_actions = true}});
    REQUIRE(state.has_value());
    return *state;
}

/// Sends an operation as a client does, and gives its receipt to `read` if there is one.
auto submit_operation(
    const ec::command_operation& operation,
    const std::function<auto(const ec::command_result&)->void>& read = {})
    -> std::expected<input_event, ec::error> {
    class authority final: public ec::command_authority {
    public:
        auto current_permissions() const -> ec::command_permissions override {
            return {.accepts_interaction_commands = true, .accepts_registered_actions = true};
        }
    };
    const auto state = boundary_now();
    const auto owner = authority{};
    auto lifecycle = ec::command_lifecycle{"epoch:test", owner};
    const auto receipt = lifecycle.submit(
        {.epoch = "epoch:test",
         .expect = {.revision = 1, .boundary_id = state.id},
         .operation = operation});
    REQUIRE(receipt.has_value());
    auto event = lifecycle.validate(
        {.epoch = "epoch:test", .sequence = 1, .revision = 1}, state, point{80, 24});
    if (read) { read(lifecycle.result(receipt->command_id).value()); }
    return event;
}

/// Sends the protocol's `choose` with the row id `id`, as a client does, unlike `choose`, which
/// hands the screen its own native id.
auto submit_choose(const std::string& id) -> std::expected<input_event, ec::error> {
    return submit_operation(ec::semantic_operation{
        .command = {.operation = interaction_operation::choose, .target_id = id}});
}

/// The id the screen shows for the only row of its list with the text `label`.
auto shown_id(const std::string& label) -> std::string {
    const auto top = ec::top_screen(boundary_now());
    REQUIRE(top.root);
    const auto* const list = ec::find_component(*top.root, "list:choices");
    REQUIRE(list != nullptr);
    const auto& rows = std::get<ec::list_body>(list->body).rows;
    REQUIRE(std::ranges::count(rows, label, &ec::row::label) == 1);
    return std::ranges::find(rows, label, &ec::row::label)->id;
}

/// The keys a client reads for the registered action `id`, on the action and on its button.
auto offered_keys(const std::string& id) -> std::vector<std::string> {
    const auto state = boundary_now();
    const auto entry = std::ranges::find(state.actions, id, &ec::action::id);
    REQUIRE(entry != state.actions.end());
    const auto top = ec::top_screen(state);
    const auto button = std::ranges::find(top.affordances, id, &ec::affordance::id);
    REQUIRE(button != top.affordances.end());
    CHECK(button->keys == entry->keys);
    return entry->keys;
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

/// A client sends the keys a button lists. A case-sensitive prompt refuses `y` and `n`, so it must
/// not list them; any other prompt takes and lists both cases.
TEST_CASE("a case-sensitive prompt offers no lower-case keys", "[client][popup][mcp]") {
    using keys = std::vector<std::string>;
    const auto guard = screen_guard{};
    const auto forced = GENERATE(true, false);
    CAPTURE(forced);
    const auto force = override_option("FORCE_CAPITAL_YN", forced ? "true" : "false");
    run_steps([] { query_yn("Continue?"); }, {[&](const auto&) {
                  CHECK(offered_keys("YES") == (forced ? keys{"Y"} : keys{"Y", "y"}));
                  CHECK(offered_keys("NO") == (forced ? keys{"N", "ESC"} : keys{"N", "n", "ESC"}));
                  return run_action("NO");
              }});
    // The filter ends with its prompt.
    auto ctxt = input_context("YESNO");
    ctxt.register_action("YES");
    run_steps([&] { ctxt.handle_input(); }, {[](const auto&) {
                  const auto state = boundary_now();
                  const auto yes = std::ranges::find(state.actions, "YES", &ec::action::id);
                  REQUIRE(yes != state.actions.end());
                  CHECK(yes->keys == keys{"Y", "y"});
                  return run_action("YES");
              }});
}

/// The terminal of a computer asks with its own loop instead of a popup, and refuses the same keys.
/// A locked computer asks before the hack; naming an action still answers it.
TEST_CASE("a computer offers no lower-case keys on a case-sensitive prompt", "[client][mcp]") {
    using keys = std::vector<std::string>;
    const auto guard = screen_guard{};
    const auto forced = GENERATE(true, false);
    CAPTURE(forced);
    const auto force = override_option("FORCE_CAPITAL_YN", forced ? "true" : "false");
    auto locked = computer{"Test", 3};
    auto terminal = computer_session{locked};
    run_steps([&] { terminal.use(); }, {[&](const auto&) {
                  CHECK(offered_keys("YES") == (forced ? keys{"Y"} : keys{"Y", "y"}));
                  CHECK(offered_keys("NO") == (forced ? keys{"N"} : keys{"N", "n"}));
                  return run_action("QUIT");
              }});
}

/// A popup shows its answers as `option:YES` and `option:NO` while its loop counts them. Choosing
/// the shown id must give that answer.
TEST_CASE("a prompt takes the answer id it shows", "[client][popup][mcp]") {
    const auto guard = screen_guard{};
    const auto yes = GENERATE(true, false);
    auto answer = !yes;
    run_steps([&] { answer = query_yn("Continue?"); }, {[&](const auto&) {
                  const auto id = std::string{yes ? "option:YES" : "option:NO"};
                  // The count is never shown, so it names no row.
                  CHECK(submit_choose("option:1").error() == ec::error::validation_failed);
                  const auto event = submit_choose(id);
                  REQUIRE(event.has_value());
                  return *event;
              }});
    CHECK(answer == yes);
}

/// A list shows a row by its entry's return value, while its loop counts the entries. Where a
/// heading or a filter makes the two differ, the shown id of one row is the count of another:
/// choosing "Talk" used to run "Yell". Every shown row must run itself.
TEST_CASE("a list runs the row whose shown id is chosen", "[client][uilist][mcp]") {
    const auto guard = screen_guard{};
    const auto filtered = GENERATE(false, true);
    const auto label = GENERATE(as<std::string>{}, "Talk", "Yell", "Order");
    CAPTURE(filtered, label);
    auto menu = uilist{};
    menu.text = "List";
    menu.addentry(-1, false, -1, "Heading");
    menu.addentry(2, true, 't', "Talk");
    menu.addentry(1, true, 'y', "Yell");
    menu.addentry(4, false, 'b', "Blocked");
    menu.addentry(3, true, 'o', "Order");
    if (filtered) {
        menu.filtering = true;
        menu.set_filter(label);
        REQUIRE(menu.get_filtered().size() == 1);
    }
    run_steps([&] { menu.query(); }, {[&](const auto&) {
                  if (!filtered) {
                      const auto blocked = submit_choose(shown_id("Blocked"));
                      CHECK(blocked.error() == ec::error::validation_failed);
                  }
                  // No row shows this id.
                  CHECK(submit_choose("entry:0").error() == ec::error::validation_failed);
                  const auto event = submit_choose(shown_id(label));
                  REQUIRE(event.has_value());
                  return *event;
              }});
    CHECK(menu.ret == (label == "Talk" ? 2 : label == "Yell" ? 1 : 3));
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

/// The player was told "Not possible here", as if the thing could have no name at all. A letter of
/// Korean fills two columns, so the message counts columns.
TEST_CASE("a text that is too long for a prompt is refused with its limit", "[client][mcp]") {
    const auto guard = screen_guard{};
    auto reads = 0;
    auto name = std::string{};
    game_client::memory::set_input_provider([&](const int /*timeout*/) {
        REQUIRE(++reads == 1);
        const auto field = game_client::current_interaction().field;
        REQUIRE(field);
        const auto submit = [&](const std::string& text, const auto& read) {
            // By the button of the form, and as the older protocol has it.
            CHECK_FALSE(submit_operation(
                ec::semantic_operation{
                    .command =
                        {.operation = interaction_operation::fill,
                         .target_id = field->id,
                         .value = text,
                         .submit = true}},
                read));
            return submit_operation(
                ec::invoke_operation{
                    .affordance_id = "bn:submit:form:field", .args = {.text = text}},
                read);
        };
        CHECK_FALSE(submit("우리 집에 가는 작은 딱정벌레", [](const ec::command_result& result) {
            CHECK(result.failure == ec::error::validation_failed);
            CHECK(result.message.contains("28 columns"));
            CHECK(result.message.contains("20 fit"));
        }));
        // Another fault keeps the general words.
        CHECK_FALSE(submit("a\tb", [](const ec::command_result& result) {
            CHECK(result.failure == ec::error::validation_failed);
            CHECK(result.message.empty());
        }));
        const auto taken = submit_operation(ec::invoke_operation{
            .affordance_id = "bn:submit:form:field", .args = {.text = "우리집 가는 작은 차"}});
        REQUIRE(taken);
        return *taken;
    });
    // As a vehicle is renamed.
    name = string_input_popup().title("Enter new vehicle name:").width(20).query_string();
    CHECK(name == "우리집 가는 작은 차");
}
