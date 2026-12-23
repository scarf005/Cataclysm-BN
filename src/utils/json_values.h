#pragma once

#include <nlohmann/json_fwd.hpp>

class JsonIn;

/// The next value of the game's own reader, which takes comments and line breaks in strings. A
/// strict one refuses them.
auto read_json(JsonIn& in) -> nlohmann::json;
