#pragma once

#include "coordinates.h"
#include "type_id.h"

#include <memory>
#include <optional>
#include <string>
#include <string_view>

class activity_data_common;
class activity_data_furn;
class activity_data_ter;
class avatar;
class Character;
class item;
class player_activity;
struct furn_t;
struct ter_t;

/// Starts the activities that work one tile with a tool. Lua ends them, see
/// data/json/lua/activities.lua.
namespace tile_work {

/// What the tool `kind` ("hacksaw", "boltcut" or "oxytorch") does to a tile, or null if nothing.
auto cut_data(const ter_t& ter, std::string_view kind) -> const activity_data_ter*;
auto cut_data(const furn_t& furn, std::string_view kind) -> const activity_data_furn*;
/// The same for the furniture on a tile, or its terrain if it has none.
auto cut_data_at(const tripoint_bub_ms& pos, std::string_view kind) -> const activity_data_common*;

struct work {
    activity_id type;
    int moves = 0;
    /// What the progress window says is worked on.
    std::string name;
    tripoint_bub_ms pos;
    item* tool = nullptr;
};
/// The activity that does `opts`, for Character::assign_activity.
auto make(const work& opts) -> std::unique_ptr<player_activity>;

struct cut {
    activity_id type;
    std::string_view kind;
    tripoint_bub_ms pos;
    item& tool;
};
/// Starts to cut a tile. Does nothing if the tool cannot cut it.
auto start_cut(Character& who, const cut& opts) -> void;

/// Whether there is a closed lock on the tile.
auto is_pickable(const tripoint_bub_ms& pos) -> bool;
/// Asks which lock to pick.
auto select_lock(avatar& you) -> std::optional<tripoint_bub_ms>;

struct lockpick {
    tripoint_bub_ms pos;
    int moves = 0;
    item* tool = nullptr;
    /// Stands in for `tool` if a bionic does the work.
    itype_id fake_tool = itype_id::NULL_ID();
};
/// Starts to pick a lock.
auto start_lockpick(Character& who, const lockpick& opts) -> void;

} // namespace tile_work
