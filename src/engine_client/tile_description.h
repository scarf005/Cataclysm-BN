#pragma once

#include "coordinates.h"
#include "engine_client/boundary.h"
#include "engine_client/map_position.h"
#include "engine_client/tile_parts.h"

#include <expected>
#include <string>
#include <vector>

namespace engine_client {

struct describe_request {
    std::string epoch = {};
    std::string boundary_id = {};
    position target;
};
/// Something the avatar can do with a square now. The id is the native action's, or `travel`,
/// `attack` or `talk`; the label and keys are the native action's own where it has one.
struct tile_action {
    std::string id = {};
    std::string label = {};
    std::vector<std::string> keys = {};
    /// What kind of thing it does, so a menu can set the kinds apart: `combat`, `talk`, `use`,
    /// `move` or `look`.
    std::string group = {};
    /// What one click on the square does. At most one action has it, never an attack or a shot.
    bool primary = false;
};
/// Something the square holds that the avatar cannot do from where they stand.
struct blocked_action {
    std::string label = {};
    std::vector<std::string> keys = {};
    std::string reason = {};
};
/// What the native mouse view prints for a square, as the facts it prints, and what the avatar can
/// do there.
struct tile_description {
    std::vector<tile_part> parts = {};
    std::vector<tile_action> actions = {};
    std::vector<blocked_action> blocked = {};
    /// A click on the square opens the menu of its actions instead of travelling there.
    bool click_chooses = false;
};
/// The actions of `tile_action` the avatar can take on `at` now, in the order a menu lists them,
/// the primary one first.
auto tile_actions(const tripoint_bub_ms& at) -> std::vector<tile_action>;
/// What the avatar sees on `at` and could do there from beside it.
auto blocked_tile_actions(const tripoint_bub_ms& at) -> std::vector<blocked_action>;
/// Whether a click on `at`, which offers `actions`, has to ask which one is meant: none is primary
/// and the avatar sees a hostile creature there.
auto click_chooses(const tripoint_bub_ms& at, const std::vector<tile_action>& actions) -> bool;
/// Passive read of the hovered square's native description; nothing is selected or planned.
/// Rejected with `validation_failed` outside the terrain window or on another level.
auto describe_tile(const describe_request& request, const std::string& epoch)
    -> std::expected<tile_description, error>;

} // namespace engine_client
