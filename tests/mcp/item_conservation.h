#pragma once

#include "coordinates.h"

#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

class item;

/// Runs every command of a family in every state, branching over the answers of each prompt, and
/// reports each branch that creates, loses or moves what it must not.
namespace item_conservation {

/// What the character owns and has around, built again before each branch.
struct state {
    std::string name;
    std::function<auto()->void> setup;
};

struct command {
    std::string label;
    /// The types (`census` keys without damage) this command may move from one place to another.
    std::set<std::string> movable;
    /// The native action takes moves even when the player then backs out of it.
    bool costs_when_refused = false;
    std::function<auto()->void> run;
};

/// Commands of one kind; `offered` lists those of the state as it now is, in a stable order.
struct family {
    std::string name;
    std::function<auto()->std::vector<command>> offered;
};

struct limits {
    /// Prompts answered in a row before the branch is left to cancels.
    int depth = 3;
    /// Keys tried at each prompt, beside the cancel.
    std::string answers = "YN\n1234ab";
    /// Branches of one command.
    int runs = 400;
};

struct report {
    int runs = 0;
    int behind_runs = 0;
    /// Branches left out for the limits.
    int cut = 0;
    /// One line for each command and broken rule, with the first answers that show it.
    std::vector<std::string> failures;
};

auto explore(const std::vector<state>& states, const family& commands, const limits& bounds = {})
    -> report;

/// The ids of `thing` and of everything in it.
auto types_of(const item& thing) -> std::set<std::string>;

/// The amounts by type and damage of what the avatar holds and what lies on and around `at`, also
/// in vehicles and in unfinished constructions.
auto amounts_around(const tripoint_bub_ms& at) -> std::map<std::string, std::int64_t>;

} // namespace item_conservation
