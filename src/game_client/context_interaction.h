#pragma once

#include "game_client/client_interaction.h"

#include <optional>

class input_context;

namespace game_client {

/// What the screen that reads `context` describes now, paged as the active interaction is; nullopt
/// while that screen registers no interaction. A screen covered by a prompt it opened reads this to
/// keep showing what it holds while the prompt changes it.
auto interaction_of(const input_context& context, interaction_page page = {})
    -> std::optional<interaction_snapshot>;

} // namespace game_client
