#pragma once

#include "coordinates.h"
#include "game/map_constants.h"
#include "submap_load_listener.h"
#include "type_id.h"
#include "vehicle/vpart_position.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

class field;
class item;
class mapbuffer;
class submap;
enum ter_bitflags : int;
struct trap;
template <typename T> class location_vector;
namespace data_vars {
class data_set;
} // namespace data_vars

enum class mapbuffer_lookup_mode : int {
    simulated_only,
    resident_only,
    load_from_disk,
    load_or_generate,
};

struct mapbuffer_lookup_options {
    mapbuffer_lookup_mode mode = mapbuffer_lookup_mode::simulated_only;
};

class mapbuffer_abs_tile_view {
public:
    mapbuffer_abs_tile_view(
        const tripoint_abs_sm& abs_sm, const point_sm_ms& local, const submap& sm);

    explicit operator bool() const;

    auto abs_pos() const -> tripoint_abs_ms;
    auto abs_submap_pos() const -> tripoint_abs_sm;
    auto submap_pos() const -> point_sm_ms;

    auto get_ter() const -> ter_id;
    auto get_furn() const -> furn_id;
    auto get_trap() const -> trap_id;
    auto get_ter_t() const -> const ter_t&;
    auto get_furn_t() const -> const furn_t&;
    auto get_trap_t() const -> const trap&;
    auto get_field() const -> const field&;
    auto get_items() const -> const location_vector<item>&;
    auto get_furn_vars() const -> const data_vars::data_set&;
    auto get_radiation() const -> int;
    auto get_lum() const -> std::uint8_t;
    auto move_cost_ter_furn() const -> int;
    auto passable_ter_furn() const -> bool;
    auto move_cost_with_vehicle(const optional_vpart_position& vp) const -> int;
    auto passable_with_vehicle(const optional_vpart_position& vp) const -> bool;
    auto has_flag(ter_bitflags flag) const -> bool;

private:
    tripoint_abs_sm abs_sm_;
    point_sm_ms local_;
    const submap* sm_ = nullptr;
};

class mapbuffer_abs_tile_with_vehicle_view {
public:
    mapbuffer_abs_tile_with_vehicle_view(
        const mapbuffer_abs_tile_view& tile, const optional_vpart_position& vehicle_part);

    explicit operator bool() const;

    auto tile() const -> const mapbuffer_abs_tile_view&;
    auto vehicle_part() const -> const optional_vpart_position&;
    auto move_cost() const -> int;
    auto passable() const -> bool;

private:
    mapbuffer_abs_tile_view tile_;
    optional_vpart_position vehicle_part_;
};

class mapbuffer_abs_submap_view {
public:
    mapbuffer_abs_submap_view(const tripoint_abs_sm& abs_sm, const submap& sm);

    explicit operator bool() const;

    auto abs_pos() const -> tripoint_abs_sm;
    auto get_submap() const -> const submap&;
    auto tile(const point_sm_ms& local) const -> mapbuffer_abs_tile_view;
    auto tiles() const -> point_range<point_sm_ms>;

private:
    tripoint_abs_sm abs_sm_;
    const submap* sm_ = nullptr;
};

class mapbuffer_abs_omt_view {
public:
    mapbuffer_abs_omt_view(
        const tripoint_abs_omt& abs_omt, const std::array<const submap*, 4>& submaps);

    explicit operator bool() const;

    auto abs_pos() const -> tripoint_abs_omt;
    auto has_any_submap() const -> bool;
    auto is_complete() const -> bool;
    auto get_submap_view(const point_omt_sm& local) const
        -> std::optional<mapbuffer_abs_submap_view>;

private:
    tripoint_abs_omt abs_omt_;
    std::array<const submap*, 4> submaps_ = {};
};

class mapbuffer_bounds_view {
public:
    mapbuffer_bounds_view(
        mapbuffer& buffer, const point_abs_sm& begin, const point_abs_sm& end,
        mapbuffer_lookup_options options = {});
    mapbuffer_bounds_view() = default;

    auto operator=(const mapbuffer_bounds_view&) -> mapbuffer_bounds_view& = delete;
    auto operator=(mapbuffer_bounds_view&&) noexcept -> mapbuffer_bounds_view&;

    auto begin() const -> point_abs_sm;
    auto end() const -> point_abs_sm;
    auto submaps() const -> std::span<const mapbuffer_abs_submap_view>;
    auto submaps(int zlev) const -> std::span<const mapbuffer_abs_submap_view>;
    auto get_submap_view(const tripoint_abs_sm& pos) const
        -> std::optional<mapbuffer_abs_submap_view>;
    auto get_submap_view(const point_rel_sm& offset, int zlev) const
        -> std::optional<mapbuffer_abs_submap_view>;
    /// Returns the submap at @p pos for writing, or nullptr when no submap is loaded there.
    auto get_submap(const tripoint_abs_sm& pos) -> submap*;
    auto is_complete() const -> bool;
    auto update(const point_abs_sm& begin, const point_abs_sm& end, mapbuffer* buffer = nullptr)
        -> void;
    auto update(const point_rel_sm& offset) -> void;

private:
    auto bounds_size() const -> point_rel_sm;
    auto indexed_submap_index(const point_rel_sm& offset, int zlev) const
        -> std::optional<std::size_t>;

    mapbuffer* buffer_ = nullptr;
    mapbuffer_lookup_options options_;
    point_abs_sm begin_;
    point_abs_sm end_;
    std::vector<mapbuffer_abs_submap_view> submaps_;
    std::array<std::vector<mapbuffer_abs_submap_view>, OVERMAP_LAYERS> submaps_by_zlev_;
    std::vector<submap*> indexed_submaps_;
};

class mapbuffer_load_region {
public:
    struct options {
        mapbuffer& buffer;
        load_request_source source = load_request_source::script;
        point_abs_sm begin;
        point_abs_sm end;
        mapbuffer_lookup_options lookup = {.mode = mapbuffer_lookup_mode::resident_only};
    };

    mapbuffer_load_region() = default;
    explicit mapbuffer_load_region(const options& opts);
    mapbuffer_load_region(
        mapbuffer& buffer, load_request_source source, const point_abs_sm& begin,
        const point_abs_sm& end,
        mapbuffer_lookup_options options = {.mode = mapbuffer_lookup_mode::resident_only});
    ~mapbuffer_load_region();

    mapbuffer_load_region(const mapbuffer_load_region&) = delete;
    auto operator=(const mapbuffer_load_region&) -> mapbuffer_load_region& = delete;
    mapbuffer_load_region(mapbuffer_load_region&& rhs) noexcept;
    auto operator=(mapbuffer_load_region&& rhs) noexcept -> mapbuffer_load_region&;

    auto update(const point_abs_sm& begin, const point_abs_sm& end) -> void;
    auto update(const point_rel_sm& offset) -> void;
    auto refresh_view() -> void;
    auto release() -> void;
    explicit operator bool() const { return handle_ != 0; }

    auto view() const -> const mapbuffer_bounds_view&;
    auto submaps() const -> std::span<const mapbuffer_abs_submap_view>;

private:
    mapbuffer* buffer_ = nullptr;
    load_request_source source_ = load_request_source::script;
    mapbuffer_lookup_options options_ = {.mode = mapbuffer_lookup_mode::resident_only};
    point_abs_sm begin_;
    point_abs_sm end_;
    load_request_handle handle_ = 0;
    mapbuffer_bounds_view view_;
};
