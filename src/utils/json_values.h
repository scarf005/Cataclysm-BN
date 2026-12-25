#pragma once

#include <nlohmann/json_fwd.hpp>

class JsonIn;
class JsonObject;

/// The next value of the game's own reader, which takes comments. A strict one refuses them. It
/// leaves out the members that are comments, whose names start with "//".
auto read_json(JsonIn& in) -> nlohmann::json;
/// The same for a record of a data file. An error names that file.
auto read_json(const JsonObject& record) -> nlohmann::json;
