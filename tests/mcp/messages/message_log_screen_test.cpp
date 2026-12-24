#include "catch/catch.hpp"
#include "engine_client/engine_client_component.h"
#include "mcp/client_screen_support.h"
#include "messages.h"
#include "state_helpers.h"

#include <algorithm>
#include <ranges>
#include <string>
#include <variant>
#include <vector>

namespace {
namespace ec = engine_client;
using namespace client_screen_test;

auto log_of(const ec::screen_view& screen) -> const ec::list_body& {
    REQUIRE(screen.root);
    const auto* const found = ec::find_component(*screen.root, "messages:rows");
    REQUIRE(found != nullptr);
    REQUIRE(std::holds_alternative<ec::list_body>(found->body));
    return std::get<ec::list_body>(found->body);
}
auto labels_of(const ec::list_body& list) -> std::vector<std::string> {
    return list.rows | std::views::transform(&ec::row::label) | std::ranges::to<std::vector>();
}

} // namespace

/// The message log lists each message once with its age, and a client sets its filter text
/// without the native prompt, which narrows the rows as the typed filter does.
TEST_CASE(
    "the message log publishes its messages and takes a filter text from a client",
    "[messages_screen][engine_client_component]") {
    clear_all_state();
    Messages::clear_messages();
    add_msg(m_good, "You find a shiny apple.");
    add_msg(m_bad, "A zombie bites you.");
    const auto guard = screen_guard{};
    auto stage = 0;
    open_stack(
        [] { Messages::display_messages(); },
        [&](const snapshot_t& snapshot, const ec::screen_view& screen) {
            switch (stage++) {
                case 0: {
                    CHECK(screen.kind == "messages");
                    const auto& log = log_of(screen);
                    CHECK(log.filterable);
                    const auto labels = labels_of(log);
                    CHECK(labels.size() == 2);
                    CHECK(std::ranges::contains(labels, "You find a shiny apple."));
                    CHECK(std::ranges::contains(labels, "A zombie bites you."));
                    // A row is named by the message it shows, not by its text.
                    CHECK(log.rows[0].id.starts_with("message:"));
                    CHECK(log.rows[0].columns.size() == 1);
                    // The drawn prompt listed the types a filter may name.
                    const auto filter = std::ranges::
                        find(screen.affordances, "messages:filter", &ec::affordance::id);
                    REQUIRE(filter != screen.affordances.end());
                    CHECK(filter->description.contains("Valid message-type values are: good, bad"));
                    return invoke_event(screen, "messages:filter", {.text = "bad:"});
                }
                case 1: {
                    const auto& log = log_of(screen);
                    CHECK(log.filter == "bad:");
                    CHECK(labels_of(log) == std::vector<std::string>{"A zombie bites you."});
                    return invoke_event(screen, "messages:filter", {.text = ""});
                }
                case 2:
                    CHECK(log_of(screen).rows.size() == 2);
                    return run_action("FILTER");
                case 3:
                    // The prompt says what a filter may name, as the drawn one did.
                    REQUIRE(snapshot.field);
                    CHECK_FALSE(snapshot.title.empty());
                    CHECK(snapshot.field->description.contains(
                        "Valid message-type values are: good, bad"));
                    return cancel(snapshot);
                case 4:
                    CHECK(log_of(screen).rows.size() == 2);
                    return run_action("QUIT");
                default:
                    FAIL("the message log outlived its quit");
                    return run_action("QUIT");
            }
        });
    CHECK(stage == 5);
    Messages::clear_messages();
}
