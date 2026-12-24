#include "catalua/lua_options.h"

#include "catalua_sol.h"
#include "json.h"
#include "utils/string_formatter.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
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

auto cata::json_value_to_lua(sol::state_view lua, JsonIn& jsin) -> sol::object {
    if (jsin.test_object()) {
        auto out = lua.create_table();
        jsin.start_object();
        while (!jsin.end_object()) {
            const auto key = jsin.get_member_name();
            out[key] = json_value_to_lua(lua, jsin);
        }
        return out;
    }
    if (jsin.test_array()) {
        auto out = lua.create_table();
        jsin.start_array();
        while (!jsin.end_array()) { out.add(json_value_to_lua(lua, jsin)); }
        return out;
    }
    if (jsin.test_string()) { return sol::make_object(lua, jsin.get_string()); }
    if (jsin.test_bool()) { return sol::make_object(lua, jsin.get_bool()); }
    if (jsin.test_null()) {
        jsin.skip_null();
        return sol::make_object(lua, sol::lua_nil);
    }
    const auto number = jsin.get_float();
    const auto whole = static_cast<int64_t>(number);
    return static_cast<double>(whole) == number
             ? sol::make_object(lua, whole)
             : sol::make_object(lua, number);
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
