#pragma once

#include <cstdint>
#include <initializer_list>
#include <nlohmann/json.hpp>

/// The readers the wire decoders use, for other readers of client JSON. Each throws
/// `decode_error::invalid_params` when the value breaks its rule.
namespace engine_client {

auto require(bool condition) -> void;
using member_names = std::initializer_list<const char*>;
/// The value must be an object whose members are all listed; `required` ones must be present.
auto members(const nlohmann::json& value, member_names required, member_names optional = {})
    -> void;
/// The lowest and the highest value an integer may have.
struct integer_range {
    std::int64_t low;
    std::int64_t high;
};
/// An integer, or an integral float such as 1.0 (JSON Schema `integer`), within `range`.
auto integer(const nlohmann::json& object, const char* name, integer_range range) -> std::int64_t;

} // namespace engine_client
