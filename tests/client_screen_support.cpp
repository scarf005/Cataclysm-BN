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

} // namespace client_screen_test
