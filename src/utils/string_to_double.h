#pragma once

#include <optional>
#include <string>

namespace string_utils {

/// Reads a decimal number that takes the whole text, whatever the locale.
auto string_to_double(const std::string& value) -> std::optional<double>;

} // namespace string_utils
