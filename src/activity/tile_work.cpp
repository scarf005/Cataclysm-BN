#include "activity/tile_work.h"

#include "action.h"
#include "avatar.h"
#include "calendar.h"
#include "game.h"
#include "item.h"
#include "map/map.h"
#include "map/mapdata.h"
#include "npc.h"
#include "player_activity.h"
#include "translations.h"
#include "vehicle/vehicle.h"
#include "vehicle/vehicle_part.h"
#include "vehicle/vpart_position.h"

#include <algorithm>
#include <array>
#include <memory>

namespace {

const auto act_lockpick = activity_id("ACT_LOCKPICK");

struct cut_kind {
    std::string_view name;
    cata::value_ptr<activity_data_ter> ter_t::* ter;
    cata::value_ptr<activity_data_furn> furn_t::* furn;
};

constexpr auto cut_kinds = std::to_array<cut_kind>({
    {"hacksaw", &ter_t::hacksaw, &furn_t::hacksaw},
    {"boltcut", &ter_t::boltcut, &furn_t::boltcut},
    {"oxytorch", &ter_t::oxytorch, &furn_t::oxytorch},
});

template <typename Data, typename Tile>
auto find_cut_data(
    const Tile& tile, const std::string_view kind,
    cata::value_ptr<Data> Tile::* cut_kind::* const member) -> const Data* {
    const auto found = std::ranges::find(cut_kinds, kind, &cut_kind::name);
    if (found == cut_kinds.end()) { return nullptr; }
    const auto& data = tile.*(found->*member);
    return data && data->valid() ? &*data : nullptr;
}

auto door_lock_at(const tripoint_bub_ms& pos) -> std::optional<vpart_reference> {
    return get_map().veh_at(pos).part_with_feature("DOOR_LOCKING", true);
}

auto tile_name(const tripoint_bub_ms& pos) -> std::string {
    const auto& here = get_map();
    return here.has_furn(pos) ? here.furn(pos)->name() : here.ter(pos)->name();
}

} // namespace

namespace tile_work {

auto cut_data(const ter_t& ter, const std::string_view kind) -> const activity_data_ter* {
    return find_cut_data(ter, kind, &cut_kind::ter);
}

auto cut_data(const furn_t& furn, const std::string_view kind) -> const activity_data_furn* {
    return find_cut_data(furn, kind, &cut_kind::furn);
}

auto cut_data_at(const tripoint_bub_ms& pos, const std::string_view kind)
    -> const activity_data_common* {
    const auto& here = get_map();
    if (here.has_furn(pos)) { return cut_data(here.furn(pos).obj(), kind); }
    return cut_data(here.ter(pos).obj(), kind);
}

auto make(const work& opts) -> std::unique_ptr<player_activity> {
    auto act = std::make_unique<player_activity>(opts.type, opts.moves, -1, INT_MIN, opts.name);
    act->placement = bub_to_abs(opts.pos);
    // Not add_tool, which skips tools that are part of the body.
    if (opts.tool) { act->get_tools_mut().emplace_back(opts.tool); }
    return act;
}

auto start_cut(Character& who, const cut& opts) -> void {
    const auto* const data = cut_data_at(opts.pos, opts.kind);
    if (!data) { return; }
    who.assign_activity(make({
        .type = opts.type,
        .moves = to_moves<int>(data->duration()),
        .name = tile_name(opts.pos),
        .pos = opts.pos,
        .tool = &opts.tool,
    }));
}

auto is_pickable(const tripoint_bub_ms& pos) -> bool {
    const auto& here = get_map();
    if (here.has_furn(pos)) { return !here.furn(pos)->lockpick_result.is_null(); }
    if (const auto lock = door_lock_at(pos)) { return lock->part().enabled; }
    return !here.ter(pos)->lockpick_result.is_null();
}

auto select_lock(avatar& you) -> std::optional<tripoint_bub_ms> {
    if (you.is_mounted()) {
        you.add_msg_if_player(m_info, _("You cannot do that while mounted."));
        return std::nullopt;
    }

    const auto target = choose_adjacent_highlight(
        _("Use your lockpick where?"), _("There is nothing to lockpick nearby."), is_pickable,
        false);
    if (!target || is_pickable(*target)) { return target; }

    if (*target == you.bub_pos()) {
        you.add_msg_if_player(m_info, _("You pick your nose and your sinuses swing open."));
    } else if (g->critter_at<npc>(*target)) {
        you.add_msg_if_player(
            m_info,
            _("You can pick your friends, and you can pick your nose, but you can't pick your friend's nose."));
    } else if (!get_map().ter(*target)->open.is_null()) {
        you.add_msg_if_player(m_info, _("That door isn't locked."));
    } else {
        you.add_msg_if_player(m_info, _("That cannot be picked."));
    }
    return std::nullopt;
}

auto start_lockpick(Character& who, const lockpick& opts) -> void {
    const auto lock = get_map().has_furn(opts.pos) ? std::nullopt : door_lock_at(opts.pos);
    auto act = make({
        .type = act_lockpick,
        .moves = opts.moves,
        .name = lock ? lock->vehicle().name : tile_name(opts.pos),
        .pos = opts.pos,
        .tool = opts.tool,
    });
    if (!opts.fake_tool.is_null()) { act->str_values = {opts.fake_tool.str()}; }
    who.assign_activity(std::move(act));
}

} // namespace tile_work
