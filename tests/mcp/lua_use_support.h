#pragma once

#include "mcp/client_screen_support.h"

#include <functional>
#include <string>
#include <vector>

class avatar;
class Character;
class item;
class player;

/// What the tests of item uses in Lua share.
namespace lua_use_test {

/// Clears the world and the messages.
auto start_state() -> avatar&;

/// Gives a character one item with its default charges.
auto give(Character& who, const std::string& id) -> item&;

/// What the player does at one prompt, from what the client sees of it.
using answer = std::function<auto(const client_screen_test::snapshot_t&)->input_event>;

/// Runs the registered action of the screen that has this name, such as a direction.
auto act(const std::string& id) -> answer;
/// Chooses yes or no.
auto yes() -> answer;
auto no() -> answer;
/// Chooses the first entry whose text contains this and that is not refused.
auto pick(const std::string& text) -> answer;
/// Checks that the entry whose text contains this is refused, and leaves the menu.
auto see_refused(const std::string& text) -> answer;
/// Enters the text in the field of the prompt.
auto type_in(const std::string& text) -> answer;

struct listed_item {
    std::string id;
    /// The heading that it is under, such as `WEAPON_HELD`. Any if empty.
    std::string category = {};
};
/// Moves the cursor of an item menu to an item, and then takes it.
auto take(const listed_item& wanted, std::vector<answer> then = {}) -> std::vector<answer>;
/// Checks that an item menu refuses an item for this reason, and leaves it.
auto see_denied(const listed_item& wanted, const std::string& reason) -> answer;

struct use_options {
    player& who;
    item& it;
    std::string name;
    std::vector<answer> answers = {};
};

/// Runs one use of the item, giving `answers` at its prompts and then cancelling. Fails if there
/// are fewer prompts than answers, or if an NPC gets one.
auto use(const use_options& opts) -> int;

/// Whether a message contains this text.
auto said(const std::string& part) -> bool;

/// Loads a use from JSON as a mod would, on a copy, so that no item changes.
auto load_use(const std::string& id, const std::string& name, const std::string& json) -> void;

/// Loads options into a copy of a use of an item type and checks them. Returns what is reported.
auto check_use(const std::string& id, const std::string& name, const std::string& json)
    -> std::string;

} // namespace lua_use_test
