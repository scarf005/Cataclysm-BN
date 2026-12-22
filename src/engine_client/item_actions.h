#pragma once

#include "engine_client_world.h"

#include <optional>
#include <string>
#include <vector>

/// What the avatar can do with a row of `avatar.inventory` or `avatar.ground`: the menu a client
/// shows for it.
namespace engine_client {

/// One entry of the menu of a row.
struct item_action {
    /// An `item_operation` verb, or the native item menu's action for `item_verb::act`.
    std::string id = {};
    std::string label = {};
    std::vector<std::string> keys = {};
    /// What kind of thing it does, so a menu can set the kinds apart: `take`, `use`, `equip`,
    /// `load`, `work`, `info` or `drop`.
    std::string group = {};
    /// Why the native lists refuse it now; none when it can be done.
    std::optional<std::string> reason = std::nullopt;
};

/// The actions of `stack`, the main one first and dropping last. What can never be done with such
/// an item is left out.
auto item_actions(const world::item_stack& stack) -> std::vector<item_action>;

/// Whether `item_actions` offers `id` for `stack` and nothing speaks against it now. A verb of
/// `item_operation` has its own way to run.
auto can_run_item_action(const world::item_stack& stack, const std::string& id) -> bool;

/// Runs the native function of the entry `id` of `stack`, which `can_run_item_action`.
auto run_item_action(const world::item_stack& stack, const std::string& id) -> void;

} // namespace engine_client
