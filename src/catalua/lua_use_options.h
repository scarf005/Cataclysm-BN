#pragma once

#include "catalua_sol_fwd.h"

#include <vector>

class JsonObject;
struct iteminfo;

namespace cata {

/// The members of a use in JSON, without those that every use has and without comments.
auto use_options_from_json(sol::state_view lua, const JsonObject& obj) -> sol::table;

/// Adds what `info` of a use returned: a line of text, or a list of `ItemInfoLine`.
auto add_info_lines(const sol::object& lines, std::vector<iteminfo>& dump) -> void;

/// Adds methods to types that are registered already.
auto reg_use_options(sol::state& lua) -> void;

} // namespace cata
