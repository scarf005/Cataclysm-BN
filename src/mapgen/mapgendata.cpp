#include "mapgendata.h"

#include "../overmap/overmapbuffer.h"
#include "json.h"
#include "mapgen_arguments.h"
#include "mapgen_constructor.h"
#include "math/point.h"
#include "overmap/omdata.h"
#include "regional_settings.h"

void mapgen_arguments::serialize(JsonOut& jo) const { jo.write(map); }

void mapgen_arguments::deserialize(JsonIn& ji) { ji.read(map, true); }

mapgendata::mapgendata(
    const tripoint_abs_omt& over, mapgen_constructor& mp, const time_point& when,
    overmapbuffer& omap)
    : pos(over),
      region(omap.get_settings(over)),
      m(mp),
      terrain_type_(omap.ter(over)),
      t_above(omap.ter(over + tripoint_above)),
      t_below(omap.ter(over + tripoint_below)),
      when_(when) {
    static constexpr auto sides = std::array{
        direction::NORTH,     direction::EAST,      direction::SOUTH,     direction::WEST,
        direction::NORTHEAST, direction::SOUTHEAST, direction::SOUTHWEST, direction::NORTHWEST};
    const auto is_fixed = terrain_type_->has_flag(oter_flags::ignore_rotation_for_adjacency);
    const auto turns = is_fixed ? 0 : terrain_type_->get_rotation();
    for (const auto i : std::views::iota(size_t{0}, sides.size())) {
        t_nesw[i] = omap.ter(over + displace(sides[i]).rotate(turns));
    }
}

auto mapgendata::fill_groundcover() const -> void {
    m.draw_fill_background(region.default_groundcover);
}

auto resolve_regional_terrain_and_furniture(const mapgendata& dat) -> void {
    const auto& own = dat.region.region_terrain_and_furniture;
    for (const auto& p : dat.m.points_on_zlevel()) {
        dat.m.ter_set(p, own.resolve(dat.m.ter(p)));
        dat.m.furn_set(p, own.resolve(dat.m.furn(p)));
    }
}
