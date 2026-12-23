#include "utils/json_values.h"

#include "json.h"

#include <cstdint>
#include <nlohmann/json.hpp>

auto read_json(JsonIn& in) -> nlohmann::json {
    if (in.test_object()) {
        auto result = nlohmann::json::object();
        in.start_object();
        while (!in.end_object()) {
            const auto name = in.get_member_name();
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
