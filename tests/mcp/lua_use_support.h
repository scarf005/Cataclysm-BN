#pragma once

#include <string>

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

struct use_options {
    player& who;
    item& it;
    std::string name;
    std::string keys = {};
};

/// Runs one use of the item, pressing `keys` at its prompts and then cancelling.
auto use(const use_options& opts) -> int;

/// Whether a message contains this text.
auto said(const std::string& part) -> bool;

/// Loads a use from JSON as a mod would, on a copy, so that no item changes.
auto load_use(const std::string& id, const std::string& name, const std::string& json) -> void;

/// Loads options into a copy of a use of an item type and checks them. Returns what is reported.
auto check_use(const std::string& id, const std::string& name, const std::string& json)
    -> std::string;

} // namespace lua_use_test
