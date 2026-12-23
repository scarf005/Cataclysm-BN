#pragma once

#include "catalua_sol_fwd.h"

#include <span>
#include <string>
#include <string_view>

namespace cata {

/// Fails on a key of `opts` that `function` does not take.
auto reject_unknown_options(
    const std::string& function, const sol::table& opts, std::span<const std::string_view> known)
    -> void;

} // namespace cata
