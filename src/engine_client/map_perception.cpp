#include "engine_client/map_perception.h"

#include "avatar.h"
#include "cached_options.h"
#include "cata_utility.h"
#include "engine_client/protocol_engine.h"
#include "enums.h"
#include "exp_grid.h"
#include "game.h"
#include "game_constants.h"
#include "map/field.h"
#include "map/map.h"
#include "map/mapbuffer.h"
#include "map/mapdata.h"
#include "map/submap.h"
#include "map_memory.h"
#include "math/tileray.h"
#include "output.h"
#include "profile.h"
#include "thread_pool.h"
#include "trap.h"
#include "vehicle/vehicle.h"
#include "vehicle/vehicle_part.h"
#include "vehicle/vpart_position.h"
#include "vehicle/vpart_range.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <exception>
#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <ranges>
#include <set>
#include <span>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace map_perception {
namespace {

const auto neighbors = std::array{point_south, point_east, point_west, point_north};

struct field_appearance {
    field_type_id field;
    ter_id terrain;
    furn_id furniture;
    auto operator==(const field_appearance&) const -> bool = default;
};

struct vehicle_appearance {
    memorized_terrain_tile tile;
    int symbol = 0;
    bool stationary = false;
    bool detailed = false;
    auto operator==(const vehicle_appearance&) const -> bool = default;
};

/// The effective traps of one submap by `trap_index`; `tr_null` where a square has none.
using submap_traps = std::array<trap_id, static_cast<size_t>(SEEX* SEEY)>;

auto trap_index(const point_sm_ms& p) -> size_t {
    return static_cast<size_t>(p.x() * SEEY + p.y());
}

auto no_traps() -> submap_traps {
    auto result = submap_traps{};
    result.fill(tr_null);
    return result;
}

/// This game-thread cache owns no submap/vehicle pointers or authoritative world work.
struct acquisition_state {
    const map* owner = nullptr;
    point_abs_sm origin{};
    dimension_id dimension{};
    tripoint_abs_ms position{};
    int size = 0;
    bool full_pending = true;
    bool committing = false;
    bool blind = false;
    float threshold = 0;
    visibility_variables vision{};
    // The last check of the map caches found the light of the avatar's level as it was.
    bool light_kept = false;
    // What the last full scan found clear, up to the avatar's level then, so the next scan can skip
    // the columns a visibility refresh left unchanged.
    std::shared_ptr<const clear_squares_t> clear;
    int clear_up_to = 0;
    std::set<tripoint_bub_ms> dirty;
    std::map<tripoint_bub_ms, field_appearance> fields;
    // By submap, only those with a trap: every square of open air is one, the ledge.
    std::map<tripoint_abs_sm, submap_traps> traps;
    std::map<tripoint_bub_ms, vehicle_appearance> vehicles;
};

auto state = acquisition_state{};

auto same_vision(const visibility_variables& a, const visibility_variables& b) -> bool {
    return a.variables_set == b.variables_set && a.u_sight_impaired == b.u_sight_impaired
        && a.u_is_boomered == b.u_is_boomered && a.g_light_level == b.g_light_level
        && a.u_clairvoyance == b.u_clairvoyance && a.u_unimpaired_range == b.u_unimpaired_range
        && a.vision_threshold == b.vision_threshold && a.visibility_range == b.visibility_range
        && a.detail_range == b.detail_range
        && a.visibility_scale_factor == b.visibility_scale_factor;
}

/// Compare sparse native field/vehicle inputs, not every loaded map cell. In particular,
/// direct field aging and vehicle control/appearance changes need no visibility invalidation.
template <typename Snapshot>
auto update_sparse(const map& here, Snapshot& previous, Snapshot current) -> void {
    for (const auto& [p, value] : current) {
        const auto old = previous.find(p);
        if (old == previous.end() || old->second != value) { invalidate_cell(here, p); }
    }
    for (const auto& [p, value] : previous) {
        if (!current.contains(p)) { invalidate_cell(here, p); }
    }
    previous = std::move(current);
}

/// Like `update_sparse`, for the traps of whole submaps.
auto update_traps(
    const map& here, decltype(acquisition_state::traps)& previous,
    decltype(acquisition_state::traps) current) -> void {
    const auto none = no_traps();
    const auto compare =
        [&](const tripoint_abs_sm& sm, const submap_traps& before, const submap_traps& after) {
            if (before == after) { return; }
            for (const auto& local : submap_tiles()) {
                if (before[trap_index(local)] != after[trap_index(local)]) {
                    invalidate_cell(here, abs_to_map_local(here, project_combine(sm, local)));
                }
            }
        };
    for (const auto& [sm, traps] : current) {
        const auto old = previous.find(sm);
        compare(sm, old == previous.end() ? none : old->second, traps);
    }
    for (const auto& [sm, traps] : previous) {
        if (!current.contains(sm)) { compare(sm, traps, none); }
    }
    previous = std::move(current);
}

struct cell_facts {
    tripoint_bub_ms position;
    ter_id terrain{};
    furn_id furniture{};
    trap_id trap{};
    int field_symbol = 0;
    bool field_overrides = false;
    bool vehicle_only = false;
    bool roof = false;
    bool stationary_vehicle = false;
    memorized_terrain_tile vehicle_tile{};
    int vehicle_symbol = 0;
};

auto normally_visible(const map& here, const tripoint_bub_ms& p, const sight& view) -> bool {
    if (!here.inbounds(p)) { return false; }
    if (view.blind
        && (view.clairvoyance == 0 || rl_dist(get_avatar().bub_pos(), p) > view.clairvoyance)) {
        return false;
    }
    const auto& cache = here.access_cache(p.z());
    return here.get_visibility(cache.visibility_cache[cache.idx(p.x(), p.y())],
                               here.get_visibility_variables_cache())
        == VIS_CLEAR;
}

auto normally_visible(const map& here, const tripoint_bub_ms& p) -> bool {
    return normally_visible(here, p, current_sight());
}

/// Only semantic historical knowledge can supply an invisible neighbor, never live terrain.
auto known_terrain(const map& here, const tripoint_bub_ms& p, const sight& view) -> ter_id {
    if (!here.inbounds(p)) { return ter_id(); }
    if (normally_visible(here, p, view)) { return here.ter(p); }
    const auto abs = map_local_to_abs(here, p);
    const auto& remembered = get_avatar().get_terrain_tile(abs);
    // Older Tiles memory stored an explicit terrain ID in the overlay slot.
    // This is a historical fact, unlike a glyph-only cell; do not rewrite it.
    const auto& tile =
        remembered.tile.empty() ? get_avatar().get_memorized_tile(abs).tile : remembered.tile;
    const auto id = ter_str_id(tile);
    return !tile.empty() && id.is_valid() ? id.id() : ter_id();
}

/// `known_terrain` of the neighbours of a square.
auto known_terrain_around(const map& here, const tripoint_bub_ms& p, const sight& view)
    -> std::array<ter_id, 4> {
    auto local = point_sm_ms{};
    // A bounded dimension shows its boundary terrain outside of it, whatever the submap there
    // holds.
    const auto* const sm =
        here.get_mapbuffer().has_dimension_bounds() ? nullptr : here.get_submap_at(p, local);
    auto around = std::array<ter_id, 4>{};
    for (const auto i : std::views::iota(0, 4)) {
        const auto at = p + neighbors[i];
        // Most neighbours lie in the submap of the square, which then is looked up once.
        const auto beside = local + neighbors[i];
        const auto inside =
            sm != nullptr && beside.x() >= 0 && beside.x() < SEEX && beside.y() >= 0
            && beside.y() < SEEY;
        const auto seen = inside && normally_visible(here, at, view);
        around[i] = seen ? sm->get_ter(beside) : known_terrain(here, at, view);
    }
    return around;
}

auto known_furniture(const map& here, const tripoint_bub_ms& p, const sight& view) -> furn_id {
    if (!here.inbounds(p)) { return furn_id(); }
    if (normally_visible(here, p, view)) { return here.furn(p); }
    const auto remembered = get_avatar().get_memorized_tile(map_local_to_abs(here, p));
    const auto id = furn_str_id(remembered.tile);
    return !remembered.tile.empty() && id.is_valid() ? id.id() : furn_id();
}

auto known_trap(const map& here, const tripoint_bub_ms& p, const sight& view) -> trap_id {
    if (!here.inbounds(p)) { return trap_id(); }
    if (normally_visible(here, p, view)) {
        const auto& tr = here.tr_at(p);
        return tr.can_see(p, get_avatar()) ? tr.loadid : trap_id();
    }
    const auto remembered = get_avatar().get_memorized_tile(map_local_to_abs(here, p));
    const auto id = trap_str_id(remembered.tile);
    return !remembered.tile.empty() && id.is_valid() ? id.id() : trap_id();
}

/// The ASCII wall mapping uses the same SEWN mask as the semantic tile channel.
auto wall_symbol(const uint8_t mask, const int fallback) -> int {
    const auto symbols = std::array{
        fallback,  LINE_XOXO, LINE_OXOX, LINE_OXXO, LINE_OXOX, LINE_OOXX, LINE_OXOX, LINE_OXXX,
        LINE_XOXO, LINE_XOXO, LINE_XXOO, LINE_XXXO, LINE_XOOX, LINE_XOXX, LINE_XXOX, LINE_XXXX};
    return symbols[mask];
}

template <typename Id>
auto connection_mask(const Id& id, const std::array<Id, 4>& adjacent) -> uint8_t {
    auto mask = uint8_t{0};
    auto group = 0;
    const auto grouped = id.obj().connects(group);
    for (const auto i : std::views::iota(0, 4)) {
        if (adjacent[i] && (grouped ? adjacent[i].obj().connects_to(group) : adjacent[i] == id)) {
            mask |= 1 << i;
        }
    }
    return mask;
}

struct cell_memory {
    tripoint_abs_ms position;
    int symbol = 0;
    memorized_terrain_tile terrain{};
    memorized_terrain_tile overlay{};
};

/// The native tile selection of a cell: connections to its known neighbours and, for unconnected
/// furniture, the alignment to walls or workbenches.
auto orientations(const map& here, const cell_facts& facts, const sight& view)
    -> cell_orientations {
    const auto& p = facts.position;
    const auto terrain_neighbors = known_terrain_around(here, p, view);
    auto result = cell_orientations{};
    result.terrain_mask = connection_mask(facts.terrain, terrain_neighbors);
    result.terrain = orient(result.terrain_mask);
    if (facts.furniture) {
        auto furniture_neighbors = std::array<furn_id, 4>{};
        for (const auto i : std::views::iota(0, 4)) {
            furniture_neighbors[i] = known_furniture(here, p + neighbors[i], view);
        }
        result.furniture = orient(connection_mask(facts.furniture, furniture_neighbors));
        if (result.furniture.subtile == unconnected) {
            auto walls = 0;
            auto workbenches = 0;
            for (const auto i : std::views::iota(0, 4)) {
                // Alignment mask is NESW, unlike connection masks.
                const auto bit = std::array{4, 2, 8, 1}[i];
                const auto& ter = terrain_neighbors[i].obj();
                if (ter.has_flag(TFLAG_WALL) || ter.has_flag("WINDOW") || ter.has_flag("DOOR")) {
                    walls |= bit;
                }
                if (furniture_neighbors[i] && furniture_neighbors[i]->workbench) {
                    workbenches |= bit;
                }
            }
            const auto use_workbench = facts.furniture->has_flag("ALIGN_WORKBENCH") && workbenches;
            const auto alignment = use_workbench ? workbenches : walls;
            const auto rotations = std::array{0, 0, 1, 0, 2, 1, 1, 1, 3, 0, 0, 0, 3, 3, 2, 0};
            result.furniture.rotation = (rotations[alignment] + (use_workbench ? 2 : 0)) % 4;
        }
    }
    if (facts.trap) {
        auto mask = uint8_t{0};
        for (const auto i : std::views::iota(0, 4)) {
            if (known_trap(here, p + neighbors[i], view) == facts.trap) { mask |= 1 << i; }
        }
        result.trap = orient(mask);
    }
    return result;
}

auto derive(const map& here, const cell_facts& facts, const sight& view) -> cell_memory {
    const auto& p = facts.position;
    if (facts.vehicle_only) {
        auto result = cell_memory{
            .position = map_local_to_abs(here, p),
            .symbol = get_avatar().get_memorized_symbol(map_local_to_abs(here, p)),
            .terrain = get_avatar().get_terrain_tile(map_local_to_abs(here, p)),
            .overlay = get_avatar().get_memorized_tile(map_local_to_abs(here, p))};
        if (facts.stationary_vehicle) {
            result.overlay = facts.vehicle_tile;
            result.symbol = facts.vehicle_symbol;
        } else if (result.overlay.tile.starts_with("vp_")) {
            // Actor-aware movement clears a vehicle ghost, without reading the
            // unseen current ground or deriving new connections beneath it.
            result.overlay = mm_submap::default_tile;
            const auto historical = ter_str_id(result.terrain.tile);
            result.symbol = 0;
            if (!result.terrain.tile.empty() && historical.is_valid()) {
                result.symbol =
                    historical->has_flag(TFLAG_AUTO_WALL_SYMBOL)
                        ? remembered_wall_symbol(result.terrain, historical->symbol())
                        : historical->symbol();
            }
        }
        return result;
    }
    const auto shapes = orientations(here, facts, view);
    auto result = cell_memory{.position = map_local_to_abs(here, p)};
    result.symbol =
        facts.terrain->has_flag(TFLAG_AUTO_WALL_SYMBOL)
            ? wall_symbol(shapes.terrain_mask, facts.terrain->symbol())
            : facts.terrain->symbol();
    if (!facts.terrain->has_flag(TFLAG_NO_MEMORY)
        && !facts.terrain->has_flag(TFLAG_Z_TRANSPARENT)) {
        result.terrain =
            {.tile = facts.terrain.id().str(),
             .subtile = shapes.terrain.subtile,
             .rotation = shapes.terrain.rotation};
    }
    if (facts.furniture) {
        result.symbol = facts.furniture->symbol();
        result.overlay =
            {.tile = facts.furniture.id().str(),
             .subtile = shapes.furniture.subtile,
             .rotation = shapes.furniture.rotation};
    }
    if (facts.trap) {
        result.symbol = facts.trap->sym == '%' ? '*' : facts.trap->sym;
        if (facts.trap.id().str() != "tr_ledge") {
            result.overlay =
                {.tile = facts.trap.id().str(),
                 .subtile = shapes.trap.subtile,
                 .rotation = shapes.trap.rotation};
        }
    }
    if (facts.field_symbol && (facts.field_overrides || result.symbol == '.')) {
        result.symbol = facts.field_symbol;
    }
    if (facts.stationary_vehicle) {
        result.overlay = facts.vehicle_tile;
        result.symbol = facts.vehicle_symbol;
    }
    return result;
}

auto observe(const map& here, const tripoint_bub_ms& p, const bool in_sight) -> cell_facts {
    auto facts = cell_facts{.position = p, .vehicle_only = !in_sight};
    const auto& you = get_avatar();
    if (!facts.vehicle_only) {
        facts.terrain = here.ter(p);
        facts.furniture = here.furn(p);
        const auto& tr = here.tr_at(p);
        if (tr.can_see(p, you)) { facts.trap = tr.loadid; }
        const auto& fields = here.field_at(p);
        if (fields.field_count()) {
            const auto& id = fields.displayed_field_type();
            const auto sym = id->get_symbol();
            if (fields.find_field(id) && sym != "&" && sym != "%" && !sym.empty()) {
                facts.field_symbol = sym == "*" ? '*' : sym[0];
                facts.field_overrides = sym == "*" || id->priority > 1;
            }
        }
    }
    const auto vp = here.veh_at(p);
    if (vp) {
        const auto& veh = vp->vehicle();
        facts.roof = p.z() < you.bub_pos().z();
        facts.stationary_vehicle = !veh.forward_velocity() && !veh.player_in_control(you);
        auto modifier = char{0};
        const auto& id = veh.part_id_string(vp->part_index(), facts.roof, modifier);
        const auto direction = veh.part_display_direction(vp->part_index(), facts.roof);
        facts.vehicle_tile =
            {.tile = "vp_" + id.str(),
             .subtile = modifier == 1 ? open_
                      : modifier == 2 ? broken
                                      : 0,
             .rotation = static_cast<int>(std::round(to_degrees(direction)))};
        facts.vehicle_symbol = special_symbol(
            tileray(direction).dir_symbol(veh.part_sym(vp->part_index(), facts.roof)));
    }
    return facts;
}

} // namespace

auto current_sight() -> sight {
    const auto& you = get_avatar();
    const auto blind = you.is_blind();
    return {.blind = blind, .clairvoyance = blind ? you.clairvoyance() : 0};
}

auto visible_orientations(const map& here, const tripoint_bub_ms& p, const sight& view)
    -> cell_orientations {
    auto facts = cell_facts{.position = p, .terrain = here.ter(p), .furniture = here.furn(p)};
    if (const auto& tr = here.tr_at(p); tr.can_see(p, get_avatar())) { facts.trap = tr.loadid; }
    return orientations(here, facts, view);
}

auto terrain_orientation(const map& here, const tripoint_bub_ms& p, const sight& view)
    -> orientation {
    return orient(connection_mask(here.ter(p), known_terrain_around(here, p, view)));
}

auto multitile_key(const int subtile) -> std::string {
    const auto keys = std::array<const char*, num_multitile_types>{
        "center", "corner", "edge", "t_connection", "end_piece", "unconnected", "open", "broken"};
    return subtile >= 0 && subtile < num_multitile_types ? keys[subtile] : "";
}

auto orient(const uint8_t connections) -> orientation {
    const auto subtiles = std::array{
        unconnected, end_piece,    end_piece,    corner, end_piece, corner,
        edge,        t_connection, end_piece,    edge,   corner,    t_connection,
        corner,      t_connection, t_connection, center};
    const auto rotations = std::array{0, 0, 1, 0, 3, 3, 1, 0, 2, 0, 1, 1, 2, 3, 2, 0};
    return {.subtile = subtiles[connections & 15], .rotation = rotations[connections & 15]};
}

auto remembered_wall_symbol(const memorized_terrain_tile& tile, const int fallback) -> int {
    const auto masks = std::views::iota(0, 16);
    const auto found = std::ranges::find_if(masks, [&](const int mask) {
        const auto shape = orient(mask);
        return shape.subtile == tile.subtile && shape.rotation == tile.rotation;
    });
    return found == masks.end() ? fallback : wall_symbol(*found, fallback);
}

auto connected_wall_symbol(const map& here, const tripoint_bub_ms& p) -> int {
    const auto terrain = here.ter(p);
    if (!terrain->has_flag(TFLAG_AUTO_WALL_SYMBOL)) { return terrain->symbol(); }
    auto adjacent = std::array<ter_id, 4>{};
    const auto view = current_sight();
    for (const auto i : std::views::iota(0, 4)) {
        adjacent[i] = known_terrain(here, p + neighbors[i], view);
    }
    return wall_symbol(connection_mask(terrain, adjacent), terrain->symbol());
}

auto vehicle_known(const map& here, const vehicle& veh) -> bool {
    const auto& you = get_avatar();
    const auto occupied = here.veh_at(you.bub_pos());
    if (you.in_vehicle && occupied && &occupied->vehicle() == &veh) { return true; }
    // The native remote-control capability supplies vehicle telemetry, not
    // vision of the ground beneath it. Match its actor-held target, power and
    // radio range without remote_controlled()'s disconnect/message side effects.
    const auto target_value = you.get_value("remote_controlling_vehicle");
    if (target_value.empty()
        || (!you.has_active_bionic(bionic_id("bio_remote"))
            && !you.has_active_item_with_action("REMOTEVEH"))) {
        return false;
    }
    auto stream = std::istringstream(target_value);
    auto target = tripoint_bub_ms{};
    if (!(stream >> target.x() >> target.y() >> target.z()) || target != veh.bub_ms_location()
        || veh.fuel_left(itype_id("battery"), true) <= 0) {
        return false;
    }
    return std::ranges::any_of(veh.get_avail_parts("REMOTE_CONTROLS"), [&](const auto& part) {
        return rl_dist(you.bub_pos(), part.pos()) <= 40;
    });
}

auto visible_at(const map& here, const tripoint_bub_ms& p) -> bool {
    return normally_visible(here, p);
}
auto visible_at(const map& here, const tripoint_bub_ms& p, const sight& view) -> bool {
    return normally_visible(here, p, view);
}

auto known_ground_at(const map& here, const tripoint_bub_ms& p) -> known_ground {
    const auto view = current_sight();
    return {.terrain = known_terrain(here, p, view), .furniture = known_furniture(here, p, view)};
}

namespace {
using clear_levels = std::array<bool, static_cast<size_t>(lit_level::BLANK) + 1>;

/// Classify each light level once instead of calling the map per cell.
auto clear_levels_of(const map& here) -> clear_levels {
    const auto& vision = here.get_visibility_variables_cache();
    auto clear = clear_levels{};
    for (const auto level : std::views::iota(0, static_cast<int>(clear.size()))) {
        clear[level] = here.get_visibility(static_cast<lit_level>(level), vision) == VIS_CLEAR;
    }
    return clear;
}
/// Which squares of a level hold a clear light, by the index of its cache; empty while the level
/// has no visibility cache.
auto clear_squares_of(const level_cache& cache, const clear_levels& clear) -> std::vector<uint8_t> {
    const auto squares = static_cast<size_t>(cache.cache_x * cache.cache_y);
    auto result = std::vector<uint8_t>{};
    if (cache.visibility_cache.size() < squares) { return result; }
    result.resize(squares);
    auto levels = std::uint32_t{0};
    for (const auto light : std::views::iota(size_t{0}, clear.size())) {
        levels |= static_cast<std::uint32_t>(clear[light]) << light;
    }
    static_assert(sizeof(lit_level) == sizeof(std::uint32_t));
    exp_grid_mark_clear(
        reinterpret_cast<const std::uint32_t*>(cache.visibility_cache.data()), squares, levels,
        result.data());
    return result;
}

/// How often the visibility cache of each level took new contents, by z-level up from
/// -OVERMAP_DEPTH.
auto level_changes = std::array<std::atomic<size_t>, OVERMAP_LAYERS>{};

/// The squares of every level that hold a clear light. A level whose visibility cache kept its
/// contents shares the scan before.
auto clear_squares(const map& here) -> std::shared_ptr<const clear_squares_t> {
    struct scan {
        const map* owner = nullptr;
        std::vector<size_t> changes;
        clear_levels clear{};
        int size = 0;
        std::shared_ptr<const clear_squares_t> squares;
    };
    static auto last = scan{};
    const auto clear = clear_levels_of(here);
    const auto comparable =
        last.squares && last.owner == &here && last.clear == clear
        && last.size == here.getmapsize();
    auto changes =
        level_changes | std::views::transform([](const auto& n) { return n.load(); })
        | std::ranges::to<std::vector>();
    if (comparable && last.changes == changes) { return last.squares; }
    auto squares = std::make_shared<clear_squares_t>(OVERMAP_LAYERS);
    const auto scan_level = [&](const int level) {
        (*squares)[level] =
            comparable && last.changes[level] == changes[level]
                ? (*last.squares)[level]
                : std::make_shared<const std::vector<uint8_t>>(
                      clear_squares_of(here.access_cache(level - OVERMAP_DEPTH), clear));
    };
    if (parallel_enabled && parallel_map_cache) {
        parallel_for(0, OVERMAP_LAYERS, scan_level);
    } else {
        std::ranges::for_each(std::views::iota(0, int{OVERMAP_LAYERS}), scan_level);
    }
    last =
        {.owner = &here,
         .changes = std::move(changes),
         .clear = clear,
         .size = here.getmapsize(),
         .squares = std::move(squares)};
    return last.squares;
}
} // namespace

auto visibility_level_changed(const int zlev) -> void { ++level_changes[zlev + OVERMAP_DEPTH]; }
auto visibility_levels_replaced() -> void {
    for (auto& changes : level_changes) { ++changes; }
}

namespace {
static_assert(
    sizeof(tripoint_bub_ms) == sizeof(exp_grid_square)
    && std::is_standard_layout_v<tripoint> && offsetof(tripoint, x) == 0
    && offsetof(tripoint, y) == sizeof(int) && offsetof(tripoint, z) == 2 * sizeof(int));
/// Positions as the lists of squares that `exp_grid.h` takes.
auto as_squares(tripoint_bub_ms* const list) -> exp_grid_square* {
    return reinterpret_cast<exp_grid_square*>(list);
}
auto as_squares(const tripoint_bub_ms* const list) -> const exp_grid_square* {
    return reinterpret_cast<const exp_grid_square*>(list);
}
} // namespace

auto visible_cells(const map& here) -> std::vector<tripoint_bub_ms> {
    return shared_visible_cells(here)->squares;
}
auto shared_visible_cells(const map& here) -> std::shared_ptr<const seen_squares> {
    const auto& you = get_avatar();
    // A blind avatar sees only within clairvoyance, which needs the per-cell test.
    const auto blind = you.is_blind();
    if (blind && you.clairvoyance() == 0) { return std::make_shared<const seen_squares>(); }
    const auto clear = clear_squares(here);
    // A capture without a refresh of the visibility caches since the last one lists the same cells.
    static auto listed = std::shared_ptr<const seen_squares>{};
    if (!blind && listed && listed->grids == clear) { return listed; }
    auto counts = std::array<size_t, OVERMAP_LAYERS>{};
    std::ranges::transform(*clear, counts.begin(), [](const auto& level) {
        return exp_grid_count_marked(level->data(), level->size());
    });
    auto result = std::vector<tripoint_bub_ms>(
        std::ranges::fold_left(counts, size_t{0}, std::plus<>{}));
    for (auto first = result.data(); const auto i : std::views::iota(size_t{0}, counts.size())) {
        if (counts[i] == 0) { continue; }
        const auto z = static_cast<int>(i) - OVERMAP_DEPTH;
        const auto& grid = *(*clear)[i];
        const auto level = exp_grid_level{
            .grid = grid.data(),
            .squares = grid.size(),
            .height = static_cast<size_t>(here.access_cache(z).cache_y),
            .level = z};
        first += exp_grid_list_marked(&level, as_squares(first), counts[i]);
    }
    if (blind) {
        std::erase_if(result, [&](const auto& p) { return !normally_visible(here, p); });
    }
    auto shared = std::make_shared<const seen_squares>(
        seen_squares{.squares = std::move(result), .grids = blind ? nullptr : clear});
    if (!blind) { listed = shared; }
    return shared;
}

auto change_between(const map& here, const seen_squares& before, const seen_squares& after)
    -> sight_change {
    auto change = sight_change{
        .left = std::vector<tripoint_bub_ms>(before.squares.size()),
        .arrived = std::vector<tripoint_bub_ms>(after.squares.size())};
    auto& [left, arrived] = change;
    auto gone = size_t{0};
    auto come = size_t{0};
    const auto same_size = [](const auto& a, const auto& b) { return a->size() == b->size(); };
    if (before.grids && after.grids && std::ranges::equal(*before.grids, *after.grids, same_size)) {
        for (const auto i : std::views::iota(size_t{0}, after.grids->size())) {
            const auto& old_grid = (*before.grids)[i];
            const auto& grid = (*after.grids)[i];
            if (old_grid == grid || grid->empty()) { continue; }
            const auto z = static_cast<int>(i) - OVERMAP_DEPTH;
            const auto level = exp_grid_level{
                .grid = grid->data(),
                .squares = grid->size(),
                .height = static_cast<size_t>(here.access_cache(z).cache_y),
                .level = z};
            auto left_here = left.size() - gone;
            auto arrived_here = arrived.size() - come;
            exp_grid_list_differences(
                old_grid->data(), &level, as_squares(left.data() + gone), &left_here,
                as_squares(arrived.data() + come), &arrived_here);
            gone += left_here;
            come += arrived_here;
        }
    } else {
        gone = left.size();
        come = arrived.size();
        exp_grid_split_changes(
            as_squares(before.squares.data()), as_squares(after.squares.data()),
            as_squares(left.data()), &gone, as_squares(arrived.data()), &come);
    }
    left.resize(gone);
    arrived.resize(come);
    return change;
}

auto prepare_shared_reads(const map& here) -> void {
    auto& you = get_avatar();
    const auto& cache = here.access_cache(you.bub_pos().z());
    // The region `map::draw` prepares, which would otherwise replace this one.
    you.prepare_map_memory_region(
        map_local_to_abs(here, tripoint_bub_ms(0, 0, you.bub_pos().z())),
        map_local_to_abs(here, tripoint_bub_ms(cache.cache_x, cache.cache_y, you.bub_pos().z())));
}

namespace {
/// A pass that several threads take the parts of. Those that join late find no part left and never
/// call `run`, so whoever began the pass need not wait for them.
struct shared_pass {
    size_t parts = 0;
    std::function<auto(size_t)->void> run;
    std::atomic<size_t> next = 0;
    std::atomic<size_t> done = 0;
    std::mutex failing = {};
    std::exception_ptr failure = {};

    auto work() -> void {
        for (auto index = next++; index < parts; index = next++) {
            try {
                run(index);
            } catch (...) {
                const auto lock = std::lock_guard(failing);
                if (!failure) { failure = std::current_exception(); }
            }
            if (++done == parts) { done.notify_all(); }
        }
    }
};
} // namespace

auto part_options::parts() const -> std::size_t { return (squares + size - 1) / size; }

auto for_each_part(const part_options& options, const std::function<auto(part)->void>& each)
    -> void {
    // Waking the threads takes as long as a few hundred squares do.
    constexpr auto many = size_t{512};
    const auto run = [&](const size_t index) {
        const auto first = index * options.size;
        each({.index = index,
              .first = first,
              .end = std::min(first + options.size, options.squares)});
    };
    const auto parts = options.parts();
    const auto shared =
        options.squares >= many && parallel_enabled && parallel_map_cache
        && !is_pool_worker_thread();
    if (!shared) {
        std::ranges::for_each(std::views::iota(size_t{0}, parts), run);
        return;
    }
    const auto pass = std::make_shared<shared_pass>();
    pass->parts = parts;
    pass->run = run;
    auto& pool = get_thread_pool();
    const auto helpers = std::min<size_t>(pool.num_workers(), parts - 1);
    for ([[maybe_unused]] const auto helper : std::views::iota(size_t{0}, helpers)) {
        pool.submit([pass]() { pass->work(); });
    }
    pass->work();
    for (auto done = pass->done.load(); done < parts; done = pass->done.load()) {
        pass->done.wait(done);
    }
    if (pass->failure) { std::rethrow_exception(pass->failure); }
}

auto detailed_at(const map& here, const tripoint_bub_ms& p, const sight& view) -> bool {
    if (!here.inbounds(p)) { return false; }
    if (normally_visible(here, p, view)) { return true; }
    const auto vp = here.veh_at(p);
    if (!vp) { return false; }
    if (vehicle_known(here, vp->vehicle())) { return true; }
    // A vehicle floor can occlude its own roof in 3-D FoV. Only a clear column of
    // exposed air above it grants the exterior surface, not the ground beneath it.
    if (p.z() >= get_avatar().bub_pos().z()) { return false; }
    for (const auto z : std::views::iota(p.z() + 1, get_avatar().bub_pos().z() + 1)) {
        const auto above = tripoint_bub_ms(p.xy(), z);
        if (!here.has_flag(TFLAG_NO_FLOOR, above) || !normally_visible(here, above, view)) {
            return false;
        }
    }
    return true;
}

auto detailed_at(const map& here, const tripoint_bub_ms& p) -> bool {
    return detailed_at(here, p, current_sight());
}

auto reset() -> void { state = acquisition_state{}; }

namespace {
auto presentation_depth = 0;
} // namespace

presentation_scope::presentation_scope() { ++presentation_depth; }
presentation_scope::~presentation_scope() { --presentation_depth; }
auto presenting() -> bool { return protocol_engine() && presentation_depth > 0; }

auto invalidate_visibility(const map& here) -> void {
    if (state.owner == &here) { state.full_pending = true; }
}

auto invalidate_all(const map& here) -> void {
    if (state.owner == &here) {
        state.full_pending = true;
        state.clear.reset();
    }
}

auto invalidate_cell(const map& here, const tripoint_bub_ms& p) -> void {
    if (state.owner != &here || state.committing || !here.inbounds(p)) { return; }
    // The next acquisition has no scan to compare with and looks at every column anyway.
    if (state.full_pending && !state.clear) { return; }
    state.dirty.insert(p);
    for (const auto& delta : neighbors) {
        if (here.inbounds(p + delta)) { state.dirty.insert(p + delta); }
    }
}

namespace {
/// Kept from the first request on; none while the history is unknown, which is also how it
/// outgrowing the limit shows.
constexpr auto memory_log_limit = size_t{1 << 18};
auto memory_log = std::optional<std::vector<tripoint_abs_ms>>{};
} // namespace

auto take_memory_changes() -> std::optional<std::vector<tripoint_abs_ms>> {
    auto changes = std::exchange(memory_log, std::vector<tripoint_abs_ms>{});
    if (changes) {
        std::ranges::sort(*changes);
        const auto repeats = std::ranges::unique(*changes);
        changes->erase(repeats.begin(), repeats.end());
    }
    return changes;
}

auto memory_changed(const avatar& who, const tripoint_abs_ms& p) -> void {
    if ((!state.owner && !memory_log) || !g || &who != &get_avatar()) { return; }
    if (memory_log) {
        // The layers of a square change together.
        if (memory_log->empty() || memory_log->back() != p) { memory_log->push_back(p); }
        if (memory_log->size() > memory_log_limit) { memory_log.reset(); }
    }
    invalidate_cell(get_map(), abs_to_map_local(get_map(), p));
}

namespace {
auto visibility_refreshes = size_t{0};
} // namespace

auto visibility_refresh_count() -> size_t { return visibility_refreshes; }
auto visibility_refreshed() -> void { ++visibility_refreshes; }

auto invalidate_stale_visibility(map& here) -> void {
    if (!protocol_engine()) { return; }
    auto& you = get_avatar();
    const auto vision = here.make_visibility_variables(you.bub_pos().z());
    if (state.owner != &here || state.position != you.abs_pos()
        || !same_vision(state.vision, vision) || state.blind != you.is_blind()
        || state.threshold != g_visible_threshold) {
        here.invalidate_visibility_caches();
    }
}

namespace {
/// A column and the four neighbours that derive their knowledge from it.
auto mark_column(std::vector<uint8_t>& columns, const level_cache& cache, const point_bub_ms& p)
    -> void {
    if (cache.inbounds(p)) { columns[cache.idx(p.x(), p.y())] = 1; }
    for (const auto& delta : neighbors) {
        if (cache.inbounds(p + delta)) { columns[cache.idx(p.x() + delta.x, p.y() + delta.y)] = 1; }
    }
}

/// Every column of the map.
auto all_columns(const level_cache& cache) -> std::vector<uint8_t> {
    return std::vector<uint8_t>(static_cast<size_t>(cache.cache_x * cache.cache_y), 1);
}

struct changed_columns_options {
    const clear_squares_t& before;
    const clear_squares_t& after;
    int zlev;
    const level_cache& cache;
};

/// The columns of the map to look at again after a refresh: where the squares ordinary sight shows
/// differ on any z-level up to `zlev`, with their neighbours. Every column when the two scans do
/// not compare.
auto changed_columns(const changed_columns_options& opts) -> std::vector<uint8_t> {
    const auto& [before, after, zlev, cache] = opts;
    const auto squares = static_cast<size_t>(cache.cache_x * cache.cache_y);
    auto columns = std::vector<uint8_t>(squares, 0);
    for (const auto& [old_squares, new_squares] :
         std::views::zip(before, after) | std::views::take(zlev + OVERMAP_DEPTH + 1)) {
        // A step changes nothing on most levels, and few rows of the others.
        if (old_squares == new_squares) { continue; }
        const auto& old_level = *old_squares;
        const auto& level = *new_squares;
        if (old_level.size() != level.size()) { return all_columns(cache); }
        exp_grid_mark_changed(
            old_level.data(), level.data(), level.size(), static_cast<size_t>(cache.cache_y),
            columns.data());
    }
    return columns;
}
} // namespace

auto acquire(const acquire_options& options) -> acquisition_counts {
    ZoneScopedN("map_perception_acquire");
    if (!protocol_engine()) { return {}; }
    auto counts = acquisition_counts{};
    auto& here = get_map();
    auto& you = get_avatar();
    const auto zlev = you.bub_pos().z();
    if (state.owner != &here || state.origin != here.get_abs_sub()
        || state.dimension != here.get_bound_dimension() || state.size != here.getmapsize()) {
        reset();
        state.owner = &here;
        state.origin = here.get_abs_sub();
        state.dimension = here.get_bound_dimension();
        state.size = here.getmapsize();
    }
    you.recalc_sight_limits();
    g->reset_light_level();
    // Detect changed actor knowledge before the CPU cached-light shortcut. Unchanged
    // inputs reuse native caches; camera offset, zoom and redraw are not inputs.
    invalidate_stale_visibility(here);
    // Native sparse dynamic-light detection must run even with a clean visibility flag.
    if (options.build_caches) {
        ++counts.cache_checks;
        const auto lit = here.access_cache(zlev).lm_cpu_cache_generation;
        // The GPU computes the sight of a step while the map caches are checked, as they rarely
        // change. A check that finds new light drops what the GPU began, so right after one such
        // check it is not begun.
        if (here.visibility_caches_dirty() && state.light_kept) {
            here.begin_visibility_prefetch(zlev);
        }
        here.build_map_cache(zlev, false);
        state.light_kept = lit == here.access_cache(zlev).lm_cpu_cache_generation;
    }
    auto fields = decltype(state.fields){};
    auto traps = decltype(state.traps){};
    auto scanned = false;
    // Reads no visibility, so it runs while the GPU computes that.
    const auto scan_sparse = [&]() {
        ZoneScopedN("map_perception_acquire_sparse");
        scanned = true;
        // Only surfaces up to the avatar's level are acquired, and a change of level looks at every
        // column again, so what lies above cannot change the knowledge.
        const auto below = std::views::filter([&](const mapbuffer_abs_submap_view& submap_view) {
            return submap_view.abs_pos().z() <= zlev;
        });
        for (const auto& submap_view : here.submaps_with_traps() | below) {
            const auto& sm = submap_view.get_submap();
            auto found = no_traps();
            for (const auto& local : sm.trap_cache) {
                ++counts.traps_checked;
                found[trap_index(local)] = sm.get_effective_trap(local);
            }
            traps.emplace(submap_view.abs_pos(), found);
        }
        for (const auto& submap_view : here.submaps_with_fields() | below) {
            const auto& sm = submap_view.get_submap();
            for (const auto& local : sm.field_cache) {
                ++counts.fields_checked;
                const auto p =
                    abs_to_map_local(here, project_combine(submap_view.abs_pos(), local));
                const auto& field = sm.get_field(local);
                if (field.field_count()) {
                    fields.emplace(
                        p,
                        field_appearance{
                            .field = field.displayed_field_type(),
                            .terrain = sm.get_ter(local),
                            .furniture = sm.get_furn(local)});
                }
            }
        }
    };
    if (here.visibility_caches_dirty()) {
        ++counts.visibility_updates;
        here.update_visibility_cache(zlev, [&] {
            scan_sparse();
            if (options.while_waiting) { options.while_waiting(); }
        });
    }
    if (!scanned) { scan_sparse(); }
    const auto previous_position = std::exchange(state.position, you.abs_pos());
    const auto previous_blind = std::exchange(state.blind, you.is_blind());
    state.vision = here.get_visibility_variables_cache();
    state.threshold = g_visible_threshold;
    const auto view = current_sight();

    {
        ZoneScopedN("map_perception_acquire_compare");
        update_sparse(here, state.fields, std::move(fields));
        update_traps(here, state.traps, std::move(traps));
        auto vehicles = decltype(state.vehicles){};
        for (const auto& wrapped : here.get_vehicles()) {
            for (const auto& abs : wrapped.v->get_points()) {
                ++counts.vehicle_points_checked;
                const auto p = abs_to_map_local(here, abs);
                if (!here.inbounds(p)) { continue; }
                const auto facts = observe(here, p, normally_visible(here, p, view));
                vehicles.emplace(
                    p,
                    vehicle_appearance{
                        .tile = facts.vehicle_tile,
                        .symbol = facts.vehicle_symbol,
                        .stationary = facts.stationary_vehicle,
                        .detailed = detailed_at(here, p, view)});
            }
        }
        update_sparse(here, state.vehicles, std::move(vehicles));
    }
    if (!state.full_pending && state.dirty.empty()) { return counts; }
    const auto& cache = here.access_cache(zlev);
    prepare_shared_reads(here);
    /// What the avatar is to remember of a square, and which parts of that it does not remember.
    struct new_memory {
        cell_memory cell;
        bool terrain = false;
        bool overlay = false;
        bool symbol = false;
    };
    /// The squares of some columns that the avatar looks at, how many of them it knows now, and
    /// what is new of those. No square is in two of them.
    struct looked_at {
        size_t candidates = 0;
        size_t acquired = 0;
        std::vector<new_memory> memories = {};
    };
    // Derives from the previous memory, which is written only after every square is looked at.
    const auto acquire_cell = [&](looked_at& into, const tripoint_bub_ms& p) {
        ++into.candidates;
        if (!detailed_at(here, p, view)) { return; }
        ++into.acquired;
        auto cell = derive(here, observe(here, p, normally_visible(here, p, view)), view);
        const auto terrain = you.get_terrain_tile(cell.position) != cell.terrain;
        const auto overlay = you.get_memorized_tile(cell.position) != cell.overlay;
        const auto symbol = you.get_memorized_symbol(cell.position) != cell.symbol;
        if (terrain || overlay || symbol) {
            into.memories.push_back(
                {.cell = std::move(cell), .terrain = terrain, .overlay = overlay, .symbol = symbol});
        }
    };
    auto looked = std::vector<looked_at>(1);
    if (state.full_pending) {
        ZoneScopedN("map_perception_acquire_full_rescan");
        ++counts.full_rescans;
        // Squares whose sight did not change keep what the last scan made of them. The avatar's
        // surroundings, hidden traps, vehicles and invalidated squares depend on more than sight.
        auto clear = clear_squares(here);
        // Clairvoyance depends on the avatar's position, so every column is looked at again.
        auto columns =
            view.blind || previous_blind || !state.clear || state.clear_up_to != zlev
                ? all_columns(cache)
                : changed_columns(
                      {.before = *state.clear, .after = *clear, .zlev = zlev, .cache = cache});
        const auto mark = [&](const tripoint_bub_ms& p) { mark_column(columns, cache, p.xy()); };
        mark(you.bub_pos());
        mark(abs_to_map_local(here, previous_position));
        for (const auto& [sm, traps] : state.traps) {
            for (const auto& local : submap_tiles()) {
                // A trap that is always visible, such as the ledge of open air, is like terrain.
                const auto trap = traps[trap_index(local)];
                if (trap != tr_null && trap->get_visibility() >= 0) {
                    mark(abs_to_map_local(here, project_combine(sm, local)));
                }
            }
        }
        std::ranges::for_each(state.vehicles | std::views::keys, mark);
        std::ranges::for_each(state.dirty, mark);
        state.clear = std::move(clear);
        state.clear_up_to = zlev;
        const auto look_at = [&](looked_at& into, const point_bub_ms& column) {
            // Follow exposed surfaces, not the camera and not every clear z-level.
            for (const auto z : std::views::iota(-OVERMAP_DEPTH, zlev + 1) | std::views::reverse) {
                const auto p = tripoint_bub_ms(column, z);
                acquire_cell(into, p);
                if (here.dont_draw_lower_floor(p) || here.veh_at(p)) { break; }
            }
        };
        // Vehicles work out some of what they are asked when they are asked, so one thread looks
        // at their columns.
        for (const auto& p : state.vehicles | std::views::keys) {
            auto& marked = columns[cache.idx(p.x(), p.y())];
            if (std::exchange(marked, uint8_t{0})) { look_at(looked.front(), p.xy()); }
        }
        auto marked = std::vector<point_bub_ms>{};
        for (const auto x : std::views::iota(0, cache.cache_x)) {
            for (const auto y : std::views::iota(0, cache.cache_y)) {
                if (columns[cache.idx(x, y)]) { marked.emplace_back(x, y); }
            }
        }
        const auto parts = part_options{.squares = marked.size()};
        looked.resize(1 + parts.parts());
        for_each_part(parts, [&](const part& some) {
            for (const auto i : std::views::iota(some.first, some.end)) {
                look_at(looked[1 + some.index], marked[i]);
            }
        });
    } else {
        ZoneScopedN("map_perception_acquire_dirty");
        for (const auto& p : state.dirty) {
            // Only exposed surfaces in this column are candidates, even for dirty lower cells.
            if (p.z() > zlev) { continue; }
            auto exposed = true;
            for (const auto z : std::views::iota(p.z() + 1, zlev + 1)) {
                const auto above = tripoint_bub_ms(p.xy(), z);
                if (here.dont_draw_lower_floor(above) || here.veh_at(above)) {
                    exposed = false;
                    break;
                }
            }
            if (exposed) { acquire_cell(looked.front(), p); }
        }
    }
    ZoneNamedN(commit_zone, "map_perception_acquire_commit", true);
    state.committing = true;
    const auto finish_commit = on_out_of_scope([]() { state.committing = false; });
    for (const auto& [cell, terrain, overlay, symbol] :
         looked | std::views::transform(&looked_at::memories) | std::views::join) {
        if (terrain) {
            you.memorize_terrain_tile(
                cell.position, cell.terrain.tile, cell.terrain.subtile, cell.terrain.rotation);
            ++counts.memory_writes;
        }
        if (overlay) {
            you.memorize_tile(
                cell.position, cell.overlay.tile, cell.overlay.subtile, cell.overlay.rotation);
            ++counts.memory_writes;
        }
        if (symbol) {
            you.memorize_symbol(cell.position, cell.symbol);
            ++counts.memory_writes;
        }
    }
    state.full_pending = false;
    state.dirty.clear();
    for (const auto& part : looked) {
        counts.candidates += part.candidates;
        counts.acquired += part.acquired;
    }
    return counts;
}

} // namespace map_perception
