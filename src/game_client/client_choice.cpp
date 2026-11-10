#include "game_client/client_choice.h"

auto game_client::chosen_in(input_context& ctxt) -> std::optional<chosen_row> {
    const auto event = ctxt.get_raw_input();
    if (!event.interaction) { return std::nullopt; }
    if (event.interaction->operation == interaction_operation::cancel) {
        return chosen_row{.cancelled = true};
    }
    if (event.interaction->operation == interaction_operation::choose) {
        return chosen_row{.id = event.interaction->target_id};
    }
    return std::nullopt;
}
