#include "utils/json_values.h"

#include "json.h"

#include <cstdint>
#include <nlohmann/json.hpp>
#include <sstream>

auto read_json(JsonIn& in) -> nlohmann::json {
    if (in.test_object()) {
        auto result = nlohmann::json::object();
        in.start_object();
        while (!in.end_object()) {
            const auto name = in.get_member_name();
            // A comment, which may have a tab or a backslash that a value must not.
            if (name.starts_with("//")) {
                in.skip_value();
                continue;
            }
            result[name] = read_json(in);
        }
        return result;
    }
    if (in.test_array()) {
        auto result = nlohmann::json::array();
        in.start_array();
        while (!in.end_array()) { result.push_back(read_json(in)); }
        return result;
    }
    if (in.test_string()) { return in.get_string(); }
    if (in.test_bool()) { return in.get_bool(); }
    if (in.test_null()) {
        in.skip_null();
        return nullptr;
    }
    const auto number = in.get_float();
    const auto whole = static_cast<std::int64_t>(number);
    return static_cast<double>(whole) == number ? nlohmann::json(whole) : nlohmann::json(number);
}

auto read_json(const JsonObject& record) -> nlohmann::json {
    auto text = std::istringstream(record.str());
    auto reader = JsonIn(text);
    try {
        return read_json(reader);
    } catch (const JsonError& err) { record.throw_error(err.what()); }
}
