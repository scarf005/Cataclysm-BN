#include "client_screen_support.h"

namespace client_screen_test {

auto event_of(game_client::input_command input) -> input_event {
    const auto result =
        game_client::resolve_input_command(input, game_client::memory::screen_size());
    REQUIRE(result.has_value());
    return *result;
}

auto operate(const snapshot_t& snapshot, operation_options options) -> input_event {
    const auto fills = options.operation == game_client::interaction_operation::fill;
    return event_of({
        .interaction =
            game_client::interaction_command{
                .input_id = snapshot.input_id,
                .operation = options.operation,
                .target_id = std::move(options.target),
                .value = std::move(options.value),
                .submit = fills ? std::optional<bool>{true} : std::nullopt,
            },
    });
}

auto choose(const snapshot_t& snapshot, const std::string& id) -> input_event {
    return operate(
        snapshot, {.operation = game_client::interaction_operation::choose, .target = id});
}

auto cancel(const snapshot_t& snapshot) -> input_event {
    return operate(snapshot, {.operation = game_client::interaction_operation::cancel});
}

auto row(const snapshot_t& snapshot, const std::string& id)
    -> std::vector<game_client::interaction_choice>::const_iterator {
    return std::ranges::find(snapshot.choices, id, &game_client::interaction_choice::id);
}

auto key_id(const int key) -> std::string { return "bn:key:" + std::to_string(key); }

auto has_key(const snapshot_t& snapshot, const int key) -> bool {
    return std::ranges::contains(snapshot.keys, key_id(key), &game_client::interaction_key::id);
}

auto press(const int key) -> input_event {
    auto event = input_event{};
    event.type = input_event_t::interaction;
    event.interaction = game_client::interaction_event{
        .operation = game_client::interaction_operation::invoke,
        .target_id = key_id(key),
        .arguments = game_client::interaction_arguments{},
    };
    return event;
}

auto rows_with(const snapshot_t& snapshot, const std::string& prefix) -> std::vector<std::string> {
    auto ids = std::vector<std::string>{};
    for (const auto& choice : snapshot.choices) {
        if (choice.id.starts_with(prefix)) { ids.push_back(choice.id); }
    }
    return ids;
}

auto open_screen(
    const std::function<auto()->void>& open,
    const std::function<auto(const snapshot_t&)->input_event>& script) -> void {
    auto reads = 0;
    game_client::memory::set_input_provider([&](const int /*timeout*/) {
        REQUIRE(++reads <= max_screen_reads);
        const auto snapshot = game_client::current_interaction();
        REQUIRE(snapshot.structured);
        return script(snapshot);
    });
    open();
}

auto run_action(const std::string& id) -> input_event { return event_of({.action = id}); }

auto top_screen_now() -> engine_client::screen_view {
    const auto state = engine_client::capture_boundary(
        {.epoch = "epoch:test",
         .ready = {.phase = "waiting_for_input",
                   .accepts_interaction_commands = true,
                   .accepts_registered_actions = true}});
    REQUIRE(state.has_value());
    return engine_client::top_screen(*state);
}

auto open_stack(
    const std::function<auto()->void>& open,
    const std::function<auto(const snapshot_t&, const engine_client::screen_view&)->input_event>&
        script) -> void {
    auto reads = 0;
    game_client::memory::set_input_provider([&](const int /*timeout*/) {
        REQUIRE(++reads <= max_screen_reads);
        return script(game_client::current_interaction(), top_screen_now());
    });
    open();
}

auto top_json() -> nlohmann::json {
    const auto state = engine_client::capture_boundary(
        {.epoch = "epoch:test",
         .ready = {.phase = "waiting_for_input",
                   .accepts_interaction_commands = true,
                   .accepts_registered_actions = true}});
    REQUIRE(state.has_value());
    auto top = nlohmann::json::parse(engine_client::serialize_boundary(*state))["stack"].back();
    top.erase("screen_id");
    return top;
}

auto without_words(nlohmann::json value) -> nlohmann::json {
    if (value.is_string()) { return ""; }
    if (!value.is_structured()) { return value; }
    for (auto& member : value) { member = without_words(std::move(member)); }
    return value;
}

auto at_both_sizes() -> std::pair<nlohmann::json, nlohmann::json> {
    const auto saved_x = TERMX;
    const auto saved_y = TERMY;
    TERMX = 80;
    TERMY = 24;
    auto narrow = top_json();
    TERMX = 200;
    TERMY = 60;
    auto wide = top_json();
    TERMX = saved_x;
    TERMY = saved_y;
    return {std::move(narrow), std::move(wide)};
}

auto invoke_event(
    const engine_client::screen_view& top, const std::string& affordance,
    engine_client::invoke_args args) -> input_event {
    namespace ec = engine_client;
    class authority final: public ec::command_authority {
    public:
        auto current_permissions() const -> ec::command_permissions override {
            return {.accepts_interaction_commands = true, .accepts_registered_actions = true};
        }
    };
    const auto state = ec::capture_boundary(
        {.epoch = "epoch:test",
         .ready = {.phase = "waiting_for_input",
                   .accepts_interaction_commands = true,
                   .accepts_registered_actions = true}});
    REQUIRE(state.has_value());
    const auto found = std::ranges::find(top.affordances, affordance, &ec::affordance::id);
    REQUIRE(found != top.affordances.end());
    const auto owner = authority{};
    auto lifecycle = ec::command_lifecycle{"epoch:test", owner};
    const auto submitted = lifecycle.submit(
        {.epoch = "epoch:test",
         .expect = ec::scope_of(*found) == ec::expect_scope::screen
                     ? ec::expectation{.screen_id = top.screen_id}
                     : ec::expectation{.revision = 1, .boundary_id = state->id},
         .operation = ec::invoke_operation{.affordance_id = affordance, .args = std::move(args)}});
    REQUIRE(submitted.has_value());
    const auto event = lifecycle.validate(
        {.epoch = "epoch:test", .sequence = 1, .revision = 1}, *state, point{80, 24});
    REQUIRE(event.has_value());
    return *event;
}

} // namespace client_screen_test
