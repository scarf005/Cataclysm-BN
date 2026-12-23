#pragma once

#include <string>

class JsonObject;
class avatar;
struct points_left;

/// Making a character by the rules of exp-server.
///
/// exp-server gets the records of the data files once. Every request brings the whole character as
/// in a template, and the answer is the changed template, so the server keeps no character. If
/// there is no answer, the player reads why, the character stays as it was and the functions return
/// false.
namespace creation {

/// Keep a record of the data files, if a character can be made of it.
auto keep_definition(const JsonObject& record) -> void;
auto reset_definitions() -> void;

/// Do an act by its name in `crates/core/src/creation/session.rs`: custom, looks or person.
auto change(avatar& who, points_left& points, const std::string& act) -> bool;

struct roll_options {
    /// Any scenario, not only the one of the game.
    bool any_scenario = false;
    /// Do not take the name of the options.
    bool any_name = false;
};
/// Put another character in the place of `who`. Chance decides everything but the kind of points.
auto roll(avatar& who, points_left& points, const roll_options& how) -> bool;

/// Whether `action` is one of the keys that roll. The character is then a new one or has a new
/// look.
auto reroll(avatar& who, points_left& points, const std::string& action) -> bool;

} // namespace creation
