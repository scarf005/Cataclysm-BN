#include "catalua/lua_use_options.h"

#include "calendar.h"
#include "catalua/catalua_icallback_actor.h"
#include "catalua/lua_options.h"
#include "catalua_bindings_utils.h"
#include "catalua_luna_doc.h"
#include "item.h"
#include "itype.h"
#include "iuse.h"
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

/// The use of an item, or what it does when its countdown ends or when it falls.
auto find_use(const itype& type, const std::string& action) -> const iuse_actor* {
    if (const auto* const use = type.get_use(action)) { return use->get_actor_ptr(); }
    for (const auto* const use : {&type.countdown_action, &type.drop_action}) {
        if (*use && use->get_type() == action) { return use->get_actor_ptr(); }
    }
    return nullptr;
}

auto find_options(const itype& type, const std::string& action) -> sol::optional<sol::table> {
    const auto* const use = dynamic_cast<const lua_iuse_actor*>(find_use(type, action));
    return use ? sol::make_optional(use->get_options()) : sol::nullopt;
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

auto info_line_to_lua(sol::state_view lua, const iteminfo& line) -> sol::table {
    auto out = lua.create_table_with("text", line.sName, "category", line.sType);
    // How `iteminfo` marks a line without a value.
    if (line.sValue != "-999") { out["value"] = line.dValue; }
    if (!line.sFmt.empty()) { out["format"] = line.sFmt; }
    if (!line.is_int) { out["decimal"] = true; }
    if (!line.bNewLine) { out["newline"] = false; }
    if (line.bLowerIsBetter) { out["lower_is_better"] = true; }
    return out;
}

auto use_info(const item& it, const std::string& action, sol::this_state state) -> sol::table {
    auto lua = sol::state_view(state);
    auto out = lua.create_table();
    auto lines = std::vector<iteminfo>{};
    if (const auto* const use = find_use(*it.type, action)) { use->info(it, lines); }
    for (const auto& line : lines) { out.add(info_line_to_lua(lua, line)); }
    return out;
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

auto cata::use_option_texts(const use_option_query& query) -> std::vector<std::string> {
    const auto options = find_options(query.type, query.action);
    if (!options) { return {}; }
    const auto value = options->get<sol::object>(query.option);
    if (value.get_type() == sol::type::string) { return {value.as<std::string>()}; }
    auto texts = std::vector<std::string>{};
    if (value.get_type() != sol::type::table) { return texts; }
    const auto list = value.as<sol::table>();
    for (auto i = std::size_t{1}; i <= list.size(); ++i) {
        if (const auto text = list.get<sol::optional<std::string>>(i)) { texts.push_back(*text); }
    }
    return texts;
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

    auto type = lua.get<sol::usertype<itype>>("ItypeRaw");
    DOC("The options that a use of this item type has in JSON, as its `read` returned them. Do not "
        "change them. Nil if the item has no such use, or if C++ runs it.");
    DOC_PARAMS("action: string");
    DOC_RETURNS("table<string, any>?");
    luna::set_fx(
        type, "get_use_options",
        [](const itype& of, const std::string& action) -> sol::optional<sol::table> {
            return find_options(of, action);
        });

    auto it = lua.get<sol::usertype<item>>("Item");
    DOC("The lines that a use adds to the description of this item, also for its countdown action "
        "and drop action. `info` of another use can return them. Empty if there is no such use.");
    DOC_PARAMS("action: string");
    DOC_RETURNS("ItemInfoLine[]");
    luna::set_fx(it, "get_use_info", &use_info);
}
