#pragma once

#include "engine_client/engine_client_component.h"

#include <memory>
#include <string_view>
#include <variant>

namespace engine_client {

/// The screen input goes to: the one published with `state` while the input boundary it was
/// captured at is the live one, so what is checked is what the client saw; else read now.
auto shown_top(const boundary_state& state) -> std::shared_ptr<const screen_view>;
/// The component `id` of `view`; nullptr when it has none.
auto part_of(const screen_view& view, std::string_view id) -> const component*;
/// The body of the component `id` of `view` when it is a `Body`; nullptr otherwise.
template <typename Body>
auto body_in(const screen_view& view, const std::string_view id) -> const Body* {
    const auto* const found = part_of(view, id);
    return found ? std::get_if<Body>(&found->body) : nullptr;
}

} // namespace engine_client
