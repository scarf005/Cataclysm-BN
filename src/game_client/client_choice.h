#pragma once

#include "game_client/client_interaction.h"
#include "input.h"

#include <optional>
#include <string>

namespace game_client {

/// What a client chose in the input read that just returned on `ctxt`: a row id, or a cancel.
struct chosen_row {
    std::string id;
    bool cancelled = false;
};

/// The choice of the input read that just returned on `ctxt`; none when the client sent another
/// input.
auto chosen_in(input_context& ctxt) -> std::optional<chosen_row>;

/// The native action of the input read that just returned: `native` unless a client chose a row. A
/// cancel is `QUIT`, an `action:<NAME>` row is that action and any other row is applied by
/// `on_row`, which returns the action it stands for.
template <typename OnRow>
auto action_of(input_context& ctxt, const std::string& native, OnRow&& on_row) -> std::string {
    const auto chosen = chosen_in(ctxt);
    if (!chosen) { return native; }
    if (chosen->cancelled) { return "QUIT"; }
    if (chosen->id.starts_with("action:")) { return chosen->id.substr(7); }
    return on_row(chosen->id);
}

} // namespace game_client
