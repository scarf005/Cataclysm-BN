#include "catalua/lua_use_options.h"

#include "calendar.h"
#include "catalua/lua_options.h"
#include "catalua_bindings_utils.h"
#include "catalua_luna_doc.h"
#include "item.h"
#include "json.h"
#include "units.h"
#include "units_serde.h"
#include "utils/string_formatter.h"

#include <array>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace {

/// Reads text such as "150 kg" with the units that JSON takes.
template <typename T>
auto parse_quantity(
    const std::string& text, const std::vector<std::pair<std::string, T>>& quantity_units) -> T {
    auto quoted = std::ostringstream();
    JsonOut(quoted).write(text);
    auto stream = std::istringstream(quoted.str());
    auto jsin = JsonIn(stream);
    try {
        return read_from_json_string<T>(jsin, quantity_units);
    } catch (const JsonError&) {
        throw std::invalid_argument(string_format(
            "\"%s\" is not a quantity such as \"5 %s\"", text, quantity_units.back().first));
    }
}

auto add_info_line(const sol::table& line, std::vector<iteminfo>& dump) -> void {
    static constexpr auto known = std::to_array<std::string_view>(
        {"text", "category", "value", "format", "decimal", "newline", "lower_is_better"});
    cata::reject_unknown_options("info of an item use", line, known);
    const auto text = line.get<sol::optional<std::string>>("text");
    if (!text) { throw std::invalid_argument("info of an item use: a line needs `text`"); }
    const auto category = line.get_or("category", std::string("DESCRIPTION"));
    const auto format = line.get_or("format", std::string());
    auto flags = iteminfo::no_flags;
    if (line.get_or("decimal", false)) { flags = flags | iteminfo::is_decimal; }
    if (!line.get_or("newline", true)) { flags = flags | iteminfo::no_newline; }
    if (line.get_or("lower_is_better", false)) { flags = flags | iteminfo::lower_is_better; }
    if (const auto value = line.get<sol::optional<double>>("value")) {
        dump.emplace_back(category, *text, format, flags, *value);
    } else {
        dump.emplace_back(category, *text, format, flags);
    }
}

} // namespace

auto cata::use_options_from_json(sol::state_view lua, const JsonObject& obj) -> sol::table {
    auto stream = std::istringstream(obj.str());
    auto jsin = JsonIn(stream);
    auto options = lua.create_table();
    for (const auto& [key, value] : json_value_to_lua(lua, jsin).as<sol::table>()) {
        const auto name = key.as<std::string>();
        if (name != "type" && name != "menu_text" && name != "internal_name"
            && !name.starts_with("//")) {
            options[name] = value;
        }
    }
    return options;
}

auto cata::add_info_lines(const sol::object& lines, std::vector<iteminfo>& dump) -> void {
    if (lines.get_type() == sol::type::string) {
        dump.emplace_back("DESCRIPTION", lines.as<std::string>());
        return;
    }
    if (lines.get_type() != sol::type::table) {
        throw std::invalid_argument("info of an item use must return text or a list of lines");
    }
    const auto list = lines.as<sol::table>();
    for (auto i = std::size_t{1}; i <= list.size(); ++i) {
        const auto line = list.get<sol::optional<sol::table>>(i);
        if (!line) { throw std::invalid_argument("info of an item use: a line must be a table"); }
        add_info_line(*line, dump);
    }
}

auto cata::reg_use_options(sol::state& lua) -> void {
    auto duration = lua.get<sol::usertype<time_duration>>("TimeDuration");
    DOC("Reads text such as `5 minutes` or `1 h 30 m`, with the units that JSON takes.");
    luna::set_fx(duration, "parse", [](const std::string& text) -> time_duration {
        return parse_quantity(text, time_duration::units);
    });

    auto mass = lua.get<sol::usertype<units::mass>>("Mass");
    DOC("Reads text such as `150 kg`, with the units that JSON takes.");
    luna::set_fx(mass, "parse", [](const std::string& text) -> units::mass {
        return parse_quantity(text, units::mass_units);
    });
}
