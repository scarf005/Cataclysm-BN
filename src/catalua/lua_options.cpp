#include "catalua/lua_options.h"

#include "catalua_sol.h"
#include "utils/string_formatter.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <utility>

auto cata::reject_unknown_options(
    const std::string& function, const sol::table& opts,
    const std::span<const std::string_view> known) -> void {
    for (const auto& [key, value] : opts) {
        const auto name = key.is<std::string>() ? key.as<std::string>() : std::string("?");
        if (!std::ranges::contains(known, name)) {
            throw std::invalid_argument(string_format("%s: unknown option '%s'", function, name));
        }
    }
}

auto cata::lua_integer(const sol::object& value) -> std::optional<int> {
    if (value.get_type() != sol::type::number) { return std::nullopt; }
    const auto number = value.as<double>();
    if (std::trunc(number) != number) { return std::nullopt; }
    // Casting an out-of-range value (which includes infinities) to int is
    // undefined behavior, so reject it instead of wrapping it around.
    if (number < static_cast<double>(std::numeric_limits<int>::min())
        || number > static_cast<double>(std::numeric_limits<int>::max())) {
        return std::nullopt;
    }
    return static_cast<int>(number);
}

auto cata::decibels_from_lua(const sol::object& value) -> short {
    auto decibels = std::optional<int>{};
    if (value.get_type() == sol::type::string) {
        const auto text = value.as<std::string>();
        const auto* const end = text.data() + text.size();
        auto number = 0;
        const auto parsed = std::from_chars(text.data(), end, number);
        if (parsed.ec == std::errc{} && std::string_view(parsed.ptr, end) == " dB") {
            decibels = number;
        }
    } else {
        decibels = lua_integer(value);
    }
    if (!decibels || !std::in_range<short>(*decibels)) {
        throw std::invalid_argument(
            "a volume must be text such as \"60 dB\", or a whole number of decibels");
    }
    return static_cast<short>(*decibels);
}
