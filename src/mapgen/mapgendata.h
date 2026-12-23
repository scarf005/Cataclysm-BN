#pragma once

#include "calendar.h"
#include "coordinates.h"
#include "type_id.h"

#include <array>

class mapgen_constructor;
class overmapbuffer;
struct regional_settings;

/// What a generator in Lua knows about the square that it makes. The sides are those of the
/// overmap terrain before it is turned.
class mapgendata {
public:
    mapgendata(
        const tripoint_abs_omt& over, mapgen_constructor& m, const time_point& when,
        overmapbuffer& omap);

    auto terrain_type() const -> const oter_id& { return terrain_type_; }
    auto when() const -> const time_point& { return when_; }
    auto zlevel() const -> int { return pos.z(); }

    auto north() const -> const oter_id& { return t_nesw[0]; }
    auto east() const -> const oter_id& { return t_nesw[1]; }
    auto south() const -> const oter_id& { return t_nesw[2]; }
    auto west() const -> const oter_id& { return t_nesw[3]; }
    auto neast() const -> const oter_id& { return t_nesw[4]; }
    auto seast() const -> const oter_id& { return t_nesw[5]; }
    auto swest() const -> const oter_id& { return t_nesw[6]; }
    auto nwest() const -> const oter_id& { return t_nesw[7]; }
    auto above() const -> const oter_id& { return t_above; }
    auto below() const -> const oter_id& { return t_below; }
    auto fill_groundcover() const -> void;

    std::array<oter_id, 8> t_nesw;
    const tripoint_abs_omt pos;
    const regional_settings& region;
    mapgen_constructor& m;

private:
    oter_id terrain_type_;
    oter_id t_above;
    oter_id t_below;
    time_point when_;
};

/// Put real tiles in the place of those that stand for the region's own ones.
auto resolve_regional_terrain_and_furniture(const mapgendata& dat) -> void;
