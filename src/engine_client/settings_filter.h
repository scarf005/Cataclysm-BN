#pragma once

#include "engine_client/engine_client_component.h"

#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace engine_client {

/// A Settings search keeps the native indices so the cursor, editor and row ids still
/// refer to the same entries when the list skips non-matches.
class settings_filter {
public:
    explicit settings_filter(std::string id): id_(std::move(id)) {}

    auto offer() const -> affordance;
    auto list(list_options options) const -> component;
    auto read(const std::optional<invoked_affordance>& call) -> bool;
    auto clear() -> void;
    auto active() const -> bool;
    auto no_matches() const -> bool;
    auto visible(int index) const -> bool;
    auto refresh(const std::vector<std::string>& labels, int& cursor) -> void;
    auto navigate(const std::string& action, int& cursor) const -> bool;

private:
    std::string id_;
    std::string text_;
    std::vector<int> matches_;
};

} // namespace engine_client
