#pragma once

#include "coordinates.h"
#include "flat_set.h"
#include "numeric_interval.h"
#include "omdata.h"
#include "type_id.h"

#include <climits>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

class JsonIn;
class JsonObject;
class overmap_special;

// LINE_**** corresponds to the ACS_**** macros in ncurses, and are patterned
// the same way; LINE_NESW, where X indicates a line and O indicates no line
// (thus, LINE_OXXX looks like 'T'). LINE_ is defined in output.h.  The ACS_
// macros can't be used here, since ncurses hasn't been initialized yet.

// Overmap specials--these are "special encounters," dungeons, nests, etc. exp-server places them.
// The engine knows what the editor of the overmap and pocket dimensions need.

struct overmap_special_terrain {
    tripoint_rel_omt p;
    oter_str_id terrain;

    void deserialize(JsonIn& jsin);
};

struct overmap_special_placement_constraints {
    numeric_interval<int> city_size{0, INT_MAX};
    numeric_interval<int> city_distance{0, INT_MAX};
    numeric_interval<int> occurrences;
};

enum class overmap_special_subtype { fixed, mutable_, last };

template <> struct enum_traits<overmap_special_subtype> {
    static constexpr overmap_special_subtype last = overmap_special_subtype::last;
};

class overmap_special {
public:
    overmap_special() = default;
    /// A building of a city that is a single terrain.
    overmap_special(const overmap_special_id& i, const oter_str_id& building);
    auto get_subtype() const -> overmap_special_subtype { return subtype_; }

    auto get_constraints() const -> const overmap_special_placement_constraints& {
        return constraints_;
    }
    auto is_rotatable() const -> bool { return rotatable_; }
    auto has_connections() const -> bool { return has_connections_; }
    /** Returns terrain at the given point. */
    auto get_terrain_at(const tripoint_rel_omt& p) const -> const oter_str_id&;
    /** @returns true if this special requires a city */
    auto requires_city() const -> bool;

    auto has_flag(const std::string& flag) const -> bool { return flags_.count(flag); }

    /// The tiles on the ground level, with nested specials. Of a mutable one only the root is
    /// known.
    auto preview_terrains() const -> std::vector<overmap_special_terrain>;
    /// Points whose bounds hold the special and its nested ones. A mutable one can grow out of
    /// them.
    auto footprint() const -> std::vector<tripoint_rel_omt>;

    auto get_nested_specials() const
        -> const std::unordered_map<tripoint_rel_omt, overmap_special_id>& {
        return nested_;
    }

    overmap_special_id id;

    // Used by generic_factory
    bool was_loaded = false;
    void load(const JsonObject& jo, const std::string& src);
    void check() const {}

private:
    void load_mutable(const JsonObject& jo);

    overmap_special_subtype subtype_ = overmap_special_subtype::fixed;
    overmap_special_placement_constraints constraints_;
    /// All of a fixed special, or the root of a mutable one.
    std::vector<overmap_special_terrain> terrains_;
    /// Where a mutable special looks at the ground before it grows.
    std::vector<tripoint_rel_omt> tested_places_;
    /// The parts of a mutable special by name, for a copy that changes only the root.
    std::map<std::string, oter_str_id> pieces_;
    std::string root_;
    bool rotatable_ = true;
    bool has_connections_ = false;
    cata::flat_set<std::string> flags_;
    std::unordered_map<tripoint_rel_omt, overmap_special_id> nested_;
};

namespace overmap_specials {

auto get_all() -> const std::vector<overmap_special>&;

/**
 * Generates a simple special from a building id.
 */
auto create_building_from(const oter_type_str_id& base) -> overmap_special_id;

} // namespace overmap_specials

namespace city_buildings {

void load(const JsonObject& jo, const std::string& src);

} // namespace city_buildings
