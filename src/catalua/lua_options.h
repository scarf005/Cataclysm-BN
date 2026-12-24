#pragma once

#include "catalua_sol_fwd.h"

#include <optional>
#include <span>
#include <string>
#include <string_view>

class JsonIn;

namespace cata {

/// Fails on a key of `opts` that `function` does not take.
auto reject_unknown_options(
    const std::string& function, const sol::table& opts, std::span<const std::string_view> known)
    -> void;

/// A whole number that fits in an int, or nothing.
auto lua_integer(const sol::object& value) -> std::optional<int>;

/// Reads the next JSON value. An object becomes a table with text keys, and an array a list.
auto json_value_to_lua(sol::state_view lua, JsonIn& jsin) -> sol::object;

/// Decibels of a volume: text such as "60 dB", or a plain number from older scripts.
auto decibels_from_lua(const sol::object& value) -> short;

} // namespace cata
