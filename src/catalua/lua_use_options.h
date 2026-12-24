#pragma once

#include "catalua_sol_fwd.h"

#include <string>
#include <vector>

class JsonObject;
struct iteminfo;
struct itype;

namespace cata {

/// The members of a use in JSON, without those that every use has and without comments.
auto use_options_from_json(sol::state_view lua, const JsonObject& obj) -> sol::table;

/// Adds what `info` of a use returned: a line of text, or a list of `ItemInfoLine`.
auto add_info_lines(const sol::object& lines, std::vector<iteminfo>& dump) -> void;

struct use_option_query {
    const itype& type;
    /// The name of the use, as in `itype::get_use`.
    std::string action;
    std::string option;
};

/// The text of an option of a Lua use, or each text of a list. Empty if the use is not a Lua use or
/// has no such option.
auto use_option_texts(const use_option_query& query) -> std::vector<std::string>;

/// Adds methods to types that are registered already.
auto reg_use_options(sol::state& lua) -> void;

} // namespace cata
