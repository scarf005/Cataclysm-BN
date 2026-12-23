#include "catalua/lua_options.h"

#include "catalua_sol.h"
#include "utils/string_formatter.h"

#include <algorithm>
#include <stdexcept>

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
