#include "overmap.h" // IWYU pragma: associated

#include "all_enum_values.h"
#include "cached_options.h"
#include "cata_utility.h"
#include "catacharset.h"
#include "catalua.h"
#include "catalua/catalua_impl.h"
#include "catalua_sol.h"
#include "character_id.h"
#include "cube_direction.h" // IWYU pragma: associated
#include "debug.h"
#include "distribution.h"
#include "engine_client/calculation.h"
#include "engine_client/turn_offload.h"
#include "flood_fill.h"
#include "fluid_grid.h"
#include "fstream_utils.h"
#include "game.h"
#include "game/world_type.h"
#include "init.h"
#include "json.h"
#include "map/map.h"
#include "map/mapbuffer.h"
#include "map/mapbuffer_registry.h"
#include "map_iterator.h"
#include "mapgen/mapgen.h"
#include "mapgen/mapgen_constructor.h"
#include "mapgen/mapgen_functions.h"
#include "math/line.h"
#include "math/rng_scope.h"
#include "math/rng_seed.h"
#include "math_defines.h"
#include "messages.h"
#include "mod_manager.h"
#include "mongroup.h"
#include "monster.h"
#include "mtype.h"
#include "name.h"
#include "npc.h"
#include "om_direction.h" // IWYU pragma: associated
#include "omdata.h"       // IWYU pragma: associated
#include "options.h"
#include "output.h"
#include "overmap_connection.h"
#include "overmap_label.h"
#include "overmap_location.h"
#include "overmap_special.h" // IWYU pragma: associated
#include "overmap_types.h"
#include "overmapbuffer.h"
#include "overmapbuffer_registry.h"
#include "regional_settings.h"
#include "rng.h"
#include "sdl/rotatable_symbols.h"
#include "sets_intersect.h"
#include "simple_pathfinding.h"
#include "text_snippets.h"
#include "translations.h"
#include "type_id.h"
#include "type_id_implement.h"
#include "utils/assign.h"
#include "utils/enum_conversions.h"
#include "utils/generic_factory.h"
#include "utils/string_formatter.h"
#include "utils/string_utils.h"
#include "weighted_list.h"
#include "world.h"
#include "worldfactory.h"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <coordinates.h>
#include <cstddef>
#include <cstring>
#include <exception>
#include <filesystem>
#include <map/submap.h>
#include <math/point.h>
#include <memory>
#include <mutex>
#include <numeric>
#include <optional>
#include <ostream>
#include <ranges>
#include <set>
#include <tuple>
#include <unordered_set>
#include <vector>
#include <vehicle/vehicle.h>

static const efftype_id effect_pet("pet");

static const species_id ZOMBIE("ZOMBIE");

static const mongroup_id GROUP_ZOMBIE("GROUP_ZOMBIE");
static const mongroup_id GROUP_NEMESIS("GROUP_NEMESIS");

static const oter_type_str_id oter_type_bridge("bridge");

class map_extra;

#define dbg(x) DebugLogFL((x), DC::MapGen)

////////////////
oter_id ot_null, ot_crater, ot_field, ot_forest, ot_forest_thick, ot_forest_water, ot_river_center;

const oter_type_t oter_type_t::null_type{};

namespace io {

template <>
auto enum_to_string<overmap_special_subtype>(overmap_special_subtype data) -> std::string {
    switch (data) {
        // *INDENT-OFF*
        case overmap_special_subtype::fixed:
            return "fixed";
        case overmap_special_subtype::mutable_:
            return "mutable";
        // *INDENT-ON*
        case overmap_special_subtype::last:
            break;
    }
    debugmsg("Invalid overmap_special_subtype");
    abort();
}

template <> auto enum_to_string<om_direction::type>(om_direction::type d) -> std::string {
    switch (d) {
        // *INDENT-OFF*
        case om_direction::type::north:
            return "north";
        case om_direction::type::east:
            return "east";
        case om_direction::type::south:
            return "south";
        case om_direction::type::west:
            return "west";
        // *INDENT-ON*
        case om_direction::type::invalid:
        case om_direction::type::last:
            break;
    }
    debugmsg("Invalid om_direction");
    abort();
}

template <> auto enum_to_string<cube_direction>(cube_direction data) -> std::string {
    switch (data) {
        // *INDENT-OFF*
        case cube_direction::north:
            return "north";
        case cube_direction::east:
            return "east";
        case cube_direction::south:
            return "south";
        case cube_direction::west:
            return "west";
        case cube_direction::above:
            return "above";
        case cube_direction::below:
            return "below";
        // *INDENT-ON*
        case cube_direction::last:
            break;
    }
    debugmsg("Invalid cube_direction");
    abort();
}

} // namespace io

namespace om_lines {

struct type {
    uint32_t symbol;
    size_t mapgen;
    MULTITILE_TYPE subtile;
    int rotation;
    std::string suffix;
};

const std::array<std::string, 5> mapgen_suffixes = {
    {"_straight", "_curved", "_end", "_tee", "_four_way"}};

const std::array<type, 1 + om_direction::bits> all = {{
    {UTF8_getch(LINE_XXXX_S), 4, unconnected, 0, "_isolated"}, // 0  ----
    {UTF8_getch(LINE_XOXO_S), 2, end_piece, 2, "_end_south"},  // 1  ---n
    {UTF8_getch(LINE_OXOX_S), 2, end_piece, 1, "_end_west"},   // 2  --e-
    {UTF8_getch(LINE_XXOO_S), 1, corner, 1, "_ne"},            // 3  --en
    {UTF8_getch(LINE_XOXO_S), 2, end_piece, 0, "_end_north"},  // 4  -s--
    {UTF8_getch(LINE_XOXO_S), 0, edge, 0, "_ns"},              // 5  -s-n
    {UTF8_getch(LINE_OXXO_S), 1, corner, 0, "_es"},            // 6  -se-
    {UTF8_getch(LINE_XXXO_S), 3, t_connection, 1, "_nes"},     // 7  -sen
    {UTF8_getch(LINE_OXOX_S), 2, end_piece, 3, "_end_east"},   // 8  w---
    {UTF8_getch(LINE_XOOX_S), 1, corner, 2, "_wn"},            // 9  w--n
    {UTF8_getch(LINE_OXOX_S), 0, edge, 1, "_ew"},              // 10 w-e-
    {UTF8_getch(LINE_XXOX_S), 3, t_connection, 2, "_new"},     // 11 w-en
    {UTF8_getch(LINE_OOXX_S), 1, corner, 3, "_sw"},            // 12 ws--
    {UTF8_getch(LINE_XOXX_S), 3, t_connection, 3, "_nsw"},     // 13 ws-n
    {UTF8_getch(LINE_OXXX_S), 3, t_connection, 0, "_esw"},     // 14 wse-
    {UTF8_getch(LINE_XXXX_S), 4, center, 0, "_nesw"}           // 15 wsen
}};

const size_t size = all.size();
const size_t invalid = 0;

constexpr auto rotate(size_t line, om_direction::type dir) -> size_t {
    if (dir == om_direction::type::invalid) { return line; }
    // Bitwise rotation to the left.
    return (
        ((line << static_cast<size_t>(dir))
         | (line >> (om_direction::size - static_cast<size_t>(dir))))
        & om_direction::bits);
}

constexpr auto set_segment(size_t line, om_direction::type dir) -> size_t {
    if (dir == om_direction::type::invalid) { return line; }
    return line | 1 << static_cast<size_t>(dir);
}

constexpr auto has_segment(size_t line, om_direction::type dir) -> bool {
    if (dir == om_direction::type::invalid) { return false; }
    return static_cast<bool>(line & 1 << static_cast<size_t>(dir));
}

constexpr auto is_straight(size_t line) -> bool {
    return line == 1 || line == 2 || line == 4 || line == 5 || line == 8 || line == 10;
}

static auto from_dir(om_direction::type dir) -> size_t {
    switch (dir) {
        case om_direction::type::north:
        case om_direction::type::south:
            return 5; // ns;
        case om_direction::type::east:
        case om_direction::type::west:
            return 10; // ew
        case om_direction::type::invalid:
        case om_direction::type::last:
            debugmsg("Can't retrieve a line from the invalid direction.");
    }

    return 0;
}

} // namespace om_lines

// const regional_settings default_region_settings;
t_regional_settings_map region_settings_map;

static void set_oter_ids();

namespace {
// HACK: method to force regional settings to be finalized last
// TODO: add priority system so that when regional settings is generic this is possible
class oter_type_t_factory: public generic_factory<oter_type_t> {
public:
    using generic_factory<oter_type_t>::generic_factory;
    // This finalize function will be called multiple times
    // This is the one issue I have found with this setup
    virtual void finalize() override {
        if (!is_finalized()) {
            generic_factory<oter_type_t>::finalize();

            for (auto& elem : region_settings_map) { elem.second.finalize(); }

            set_oter_ids();
        }
    }
};
generic_factory<overmap_land_use_code> land_use_codes(
    "Overmap land use codes", "overmap_land_use_code");
oter_type_t_factory terrain_types("Overmap Terrain", "overmap_terrain");
// This is used to store types, you should never load this
generic_factory<oter_t> terrains("overmap terrain", "overmap_terrain_DONTUSE");
generic_factory<overmap_special> specials("Overmap Specials", "overmap_special");

} // namespace
IMPLEMENT_STRING_AND_INT_IDS(overmap_land_use_code, land_use_codes);
IMPLEMENT_STRING_AND_INT_IDS(oter_type_t, terrain_types);
IMPLEMENT_STRING_AND_INT_IDS(oter_t, terrains);
IMPLEMENT_STRING_AND_INT_IDS(overmap_special, specials);

city::city(const point_om_omt& P, int const S): pos(P), size(S), name(Name::get(nameIsTownName)) {}

auto city::get_distance_from(const tripoint_om_omt& p) const -> int {
    return std::max(static_cast<int>(trig_dist(p, tripoint_om_omt{pos, 0})) - size, 0);
}

std::map<enum radio_type, std::string> radio_type_names = {
    {{radio_type::MESSAGE_BROADCAST, "broadcast"}, {radio_type::WEATHER_RADIO, "weather"}}};

radio_tower::radio_tower(const point_om_sm& p, int S, const std::string& M, radio_type T)
    : pos(p),
      strength(S),
      type(T),
      message(M) {
    frequency = rng(0, std::numeric_limits<int32_t>::max());
}

auto operator==(const int_id<oter_t>& lhs, const char* rhs) -> bool {
    return lhs.id().str() == rhs;
}

auto operator!=(const int_id<oter_t>& lhs, const char* rhs) -> bool { return !(lhs == rhs); }

static void set_oter_ids() // FIXME: constify
{
    ot_null = oter_str_id::NULL_ID();
    // NOT required.
    ot_crater = oter_id("crater");
    ot_field = oter_id("field");
    ot_forest = oter_id("forest");
    ot_forest_thick = oter_id("forest_thick");
    ot_forest_water = oter_id("forest_water");
    ot_river_center = oter_id("river_center");
}

auto overmap_land_use_code::get_symbol() const -> std::string { return utf32_to_utf8(symbol); }

void overmap_land_use_code::load(const JsonObject& jo, const std::string& src) {
    const bool strict = is_strict_enabled(src);
    assign(jo, "land_use_code", land_use_code, strict);
    assign(jo, "name", name, strict);
    assign(jo, "detailed_definition", detailed_definition, strict);

    optional(jo, was_loaded, "sym", symbol, unicode_codepoint_from_symbol_reader, NULL_UNICODE);

    if (symbol == NULL_UNICODE) {
        debugmsg("sym is not defined properly for land_use_code %s (%s)", id.c_str(), name);
    }

    assign(jo, "color", color, strict);
}

void overmap_land_use_code::finalize() {}

void overmap_land_use_code::check() const {}

auto overmap_land_use_codes::get_all() -> const std::vector<overmap_land_use_code>& {
    return land_use_codes.get_all();
}

void overmap_special_connection::deserialize(const JsonObject& jo) {
    mandatory(jo, false, "point", p);
    if (jo.has_string("terrain")) {
        // Legacy migration.
        // TODO: remove after BN 0.F or 0.E (or whatever it's gonna be)
        if (json_report_strict) {
            try {
                jo.throw_error(
                    "Defining connection by terrain is deprecated, use explicit 'connection' instead.",
                    "terrain");
            } catch (const JsonError& e) { debugmsg("%s", e.what()); }
        }

        if (!jo.has_member("connection")) {
            std::string t = jo.get_string("terrain");
            if (t == "sewer") {
                connection = overmap_connection_id("sewer_tunnel");
            } else if (t == "subway") {
                connection = overmap_connection_id("subway_tunnel");
            } else if (t == "forest_trail") {
                connection = overmap_connection_id("forest_trail");
            } else {
                connection = overmap_connection_id("local_road");
            }
        }
    } else {
        mandatory(jo, false, "connection", connection);
    }
    optional(jo, false, "existing", existing);
    optional(jo, false, "from", from);
}

void overmap_special_connection::finalize() {
    // If the connection has a "from" hint specified, then figure out what the
    // resulting direction from the hinted location to the connection point is,
    // and use that as the intial direction to be passed off to the connection
    // building code.
    if (from) {
        const direction calculated_direction = direction_from(*from, p);
        switch (calculated_direction) {
            case direction::NORTH:
                initial_dir = cube_direction::north;
                break;
            case direction::EAST:
                initial_dir = cube_direction::east;
                break;
            case direction::SOUTH:
                initial_dir = cube_direction::south;
                break;
            case direction::WEST:
                initial_dir = cube_direction::west;
                break;
            default:
                // The only supported directions are north/east/south/west
                // as those are the four directions that overmap connections
                // can be made in. If the direction we figured out wasn't
                // one of those, just set this as invalid. We'll provide
                // a warning to the user/developer in overmap_special::check().
                initial_dir = cube_direction::last;
                break;
        }
    }
}

void overmap_spawns::deserialize(const JsonObject& jo) {
    mandatory(jo, false, "group", group);
    mandatory(jo, false, "population", population);
}

void overmap_static_spawns::deserialize(const JsonObject& jo) {
    overmap_spawns::deserialize(jo);
    mandatory(jo, false, "chance", chance);
}

void overmap_special_spawns::deserialize(const JsonObject& jo) {
    overmap_spawns::deserialize(jo);
    jo.read("radius", radius);
}

void city_buildings::load(const JsonObject& jo, const std::string& src) {
    // Just an alias
    specials.load(jo, src);
}

auto overmap_specials::get_all() -> const std::vector<overmap_special>& {
    return specials.get_all();
}

auto is_river(const oter_id& ter) -> bool { return ter->is_river(); }

auto is_river_or_lake(const oter_id& ter) -> bool {
    return ter->is_river() || ter->is_lake() || ter->is_lake_shore();
}

auto is_ot_match(const std::string& name, const oter_id& oter, const ot_match_type match_type)
    -> bool {
    static const auto is_ot = [](const std::string& otype, const oter_id& oter) {
        return otype == oter.id().str();
    };

    static const auto is_ot_type = [](const std::string& otype, const oter_id& oter) {
        // Is a match if the base type is the same which will allow for handling rotations/linear
        // features but won't incorrectly match other locations that happen to contain the
        // substring.
        return otype == oter->get_type_id().str();
    };

    static const auto is_ot_prefix = [](const std::string& otype, const oter_id& oter) {
        const size_t oter_size = oter.id().str().size();
        const size_t compare_size = otype.size();
        if (compare_size > oter_size) { return false; }

        const auto& oter_str = oter.id();
        if (oter_str.str().compare(0, compare_size, otype) != 0) { return false; }

        // check if it's a full match
        if (compare_size == oter_size) { return true; }

        // only okay for partial if next char is an underscore
        return oter_str.str()[compare_size] == '_';
    };

    static const auto is_ot_subtype = [](const std::string& otype, const oter_id& oter) {
        // Checks for any partial match.
        return strstr(oter.id().c_str(), otype.c_str());
    };

    switch (match_type) {
        case ot_match_type::exact:
            return is_ot(name, oter);
        case ot_match_type::type:
            return is_ot_type(name, oter);
        case ot_match_type::prefix:
            return is_ot_prefix(name, oter);
        case ot_match_type::contains:
            return is_ot_subtype(name, oter);
        default:
            return false;
    }
}

/*
 * load mapgen functions from an overmap_terrain json entry
 * suffix is for roads/subways/etc which have "_straight", "_curved", "_tee", "_four_way" function
 * mappings
 */
static void load_overmap_terrain_mapgens(
    const JsonObject& jo, const std::string& id_base, const std::string& suffix = "") {
    const std::string fmapkey(id_base + suffix);
    const std::string jsonkey("mapgen" + suffix);
    register_mapgen_function(fmapkey);
    if (jo.has_array(jsonkey)) {
        for (JsonObject jio : jo.get_array(jsonkey)) {
            // NOLINTNEXTLINE(cata-use-named-point-constants)
            load_and_add_mapgen_function(jio, fmapkey, point_rel_omt::zero(), point_rel_omt(1, 1));
        }
    }
}

auto oter_type_t::get_symbol() const -> std::string { return utf32_to_utf8(symbol); }

void oter_type_t::load(const JsonObject& jo, const std::string& src) {
    const bool strict = is_strict_enabled(src);

    optional(jo, was_loaded, "sym", symbol, unicode_codepoint_from_symbol_reader, NULL_UNICODE);

    auto map_label = std::optional<std::string>{};
    if (jo.has_string("map_label")) { map_label = jo.get_string("map_label"); }

    assign(jo, "name", name, strict);
    assign(jo, "see_cost", see_cost, strict);
    assign(jo, "travel_cost", travel_cost, strict);
    assign(jo, "extras", extras, strict);
    assign(jo, "mondensity", mondensity, strict);
    assign(jo, "spawns", static_spawns, strict);
    assign(jo, "color", color, strict);
    assign(jo, "land_use_code", land_use_code, strict);

    if (jo.has_member("looks_like")) {
        std::vector<std::string> ll;
        if (jo.has_array("looks_like")) {
            jo.read("looks_like", ll);
        } else if (jo.has_string("looks_like")) {
            const std::string one_look = jo.get_string("looks_like");
            ll.push_back(one_look);
        }
        looks_like = ll;
    } else if (jo.has_member("copy-from")) {
        looks_like.insert(looks_like.begin(), jo.get_string("copy-from"));
    }

    const auto flag_reader = make_flag_reader(oter_flags_map, "overmap terrain flag");
    optional(jo, was_loaded, "flags", flags, flag_reader);

    optional(jo, was_loaded, "connect_group", connect_group, string_reader{});

    if (map_label.has_value()) {
        overmap_labels::set_label(id, map_label);
    } else if (jo.has_member("copy-from")) {
        auto copy_from_id = oter_type_str_id(jo.get_string("copy-from"));
        overmap_labels::set_label(id, overmap_labels::get_label(copy_from_id));
    }

    if (has_flag(oter_flags::line_drawing)) {
        if (has_flag(oter_flags::no_rotate)) {
            jo.throw_error(R"(Mutually exclusive flags: "NO_ROTATE" and "LINEAR".)");
        }

        for (const auto& elem : om_lines::mapgen_suffixes) {
            load_overmap_terrain_mapgens(jo, id.str(), elem);
        }

        if (symbol == NULL_UNICODE) {
            // Default the sym for linear terrains to a specific value which
            // has special behaviour when using fallback ASCII tiles so as to
            // cause it to draw using the box drawing characters (see
            // load_ascii_set).
            symbol = LINE_XOXO_C;
        }
    } else {
        if (symbol == NULL_UNICODE && !jo.has_string("abstract")) {
            debugmsg("sym is not defined for overmap_terrain %s (%s)", id.c_str(), name);
        }
        if (!jo.has_string("sym") && jo.has_number("sym")) {
            debugmsg("sym is defined as number instead of string for overmap_terrain %s (%s)",
                     id.c_str(), name);
        }
        load_overmap_terrain_mapgens(jo, id.str());
    }
}

void oter_type_t::check() const {
    if (static_spawns.group && !static_spawns.group.is_valid()) {
        debugmsg("Invalid monster group \"%s\" in spawns of \"%s\".", static_spawns.group.c_str(),
                 id.c_str());
    }
}

void oter_type_t::finalize() {
    directional_peers.clear(); // In case of a second finalization.

    if (is_rotatable()) {
        for (om_direction::type dir : om_direction::all) {
            register_terrain(oter_t(*this, dir), static_cast<size_t>(dir), om_direction::size);
        }
    } else if (has_flag(oter_flags::line_drawing)) {
        for (size_t i = 0; i < om_lines::size; ++i) {
            register_terrain(oter_t(*this, i), i, om_lines::size);
        }
    } else {
        register_terrain(oter_t(*this), 0, 1);
    }
}

void oter_type_t::register_terrain(const oter_t& peer, size_t n, size_t max_n) {
    assert(n < max_n);
    assert(peer.type_is(*this));

    directional_peers.resize(max_n);

    if (peer.id.is_valid()) {
        directional_peers[n] = peer.id.id();
        debugmsg("Can't register the new overmap terrain \"%s\". It already exists.",
                 peer.id.c_str());
    } else {
        directional_peers[n] = terrains.insert(peer).id.id();
    }
}

auto oter_type_t::get_first() const -> oter_id {
    assert(!directional_peers.empty());
    return directional_peers.front();
}

auto oter_type_t::get_rotated(om_direction::type dir) const -> oter_id {
    if (dir == om_direction::type::invalid) {
        debugmsg("Invalid rotation was asked from overmap terrain \"%s\".", id.c_str());
        return ot_null;
    } else if (dir == om_direction::type::none || !is_rotatable()) {
        return directional_peers.front();
    }
    assert(directional_peers.size() == om_direction::size);
    return directional_peers[static_cast<size_t>(dir)];
}

auto oter_type_t::get_linear(size_t n) const -> oter_id {
    if (!has_flag(oter_flags::line_drawing)) {
        debugmsg("Overmap terrain \"%s \" isn't drawn with lines.", id.c_str());
        return ot_null;
    }
    if (n >= om_lines::size) {
        debugmsg("Invalid overmap line (%d) was asked from overmap terrain \"%s\".", n, id.c_str());
        return ot_null;
    }
    assert(directional_peers.size() == om_lines::size);
    return directional_peers[n];
}

oter_t::oter_t(): oter_t(oter_type_t::null_type) {}

oter_t::oter_t(const oter_type_t& type)
    : type(&type),
      id(type.id.str()),
      symbol(type.symbol),
      symbol_alt(type.land_use_code ? type.land_use_code->symbol : symbol) {}

oter_t::oter_t(const oter_type_t& type, om_direction::type dir)
    : type(&type),
      id(type.id.str() + "_" + io::enum_to_string(dir)),
      dir(dir),
      symbol(om_direction::rotate_symbol(type.symbol, dir)),
      symbol_alt(om_direction::rotate_symbol(
          type.land_use_code ? type.land_use_code->symbol : type.symbol, dir)),
      line(om_lines::from_dir(dir)) {}

oter_t::oter_t(const oter_type_t& type, size_t line)
    : type(&type),
      id(type.id.str() + om_lines::all[line].suffix),
      symbol(om_lines::all[line].symbol),
      symbol_alt(om_lines::all[line].symbol),
      line(line) {}

auto oter_t::get_mapgen_id() const -> std::string {
    return type->has_flag(oter_flags::line_drawing)
             ? type->id.str() + om_lines::mapgen_suffixes[om_lines::all[line].mapgen]
             : type->id.str();
}

auto oter_t::get_rotated(om_direction::type dir) const -> oter_id {
    return type->has_flag(oter_flags::line_drawing)
             ? type->get_linear(om_lines::rotate(this->line, dir))
             : type->get_rotated(om_direction::add(this->dir, dir));
}

void oter_t::get_rotation_and_subtile(int& rotation, int& subtile) const {
    if (is_linear()) {
        const om_lines::type& t = om_lines::all[line];
        rotation = t.rotation;
        subtile = t.subtile;
    } else if (is_rotatable()) {
        rotation = om_direction::get_num_ccw_rotations(get_dir());
        subtile = -1;
    } else {
        rotation = 0;
        subtile = -1;
    }
}

auto oter_t::get_rotation() const -> int {
    if (is_linear()) {
        const om_lines::type& t = om_lines::all[line];
        // It turns out the rotation used for linear things is the opposite of
        // the rotation used for other things.  Sigh.
        return (4 - t.rotation) % 4;
    }
    if (is_rotatable()) { return static_cast<int>(get_dir()); }
    return 0;
}

auto oter_t::type_is(const oter_type_id& type_id) const -> bool { return type->id.id() == type_id; }

auto oter_t::type_is(const oter_type_t& type) const -> bool { return this->type == &type; }

auto oter_t::has_connection(om_direction::type dir) const -> bool {
    // TODO: It's a DAMN UGLY hack. Remove it as soon as possible.
    static const oter_str_id road_manhole("road_nesw_manhole");
    if (id == road_manhole) { return true; }
    return om_lines::has_segment(line, dir);
}

auto oter_t::is_hardcoded() const -> bool {
    // TODO: This set only exists because so does the monstrous 'if-else' statement in @ref
    // map::draw_map(). Get rid of both.
    static const std::set<std::string> hardcoded_mapgen = {
        "looted_building", // pseudo-terrain
        "mine",
        "mine_down",
        "mine_finale",
        "office_tower_1",
        "office_tower_1_entrance",
        "office_tower_b",
        "office_tower_b_entrance",
        "temple",
        "temple_finale",
        "temple_stairs"};

    return hardcoded_mapgen.contains(get_mapgen_id());
}

void overmap_terrains::check_consistency() {
    for (const auto& elem : terrains.get_all()) {
        const std::string mid = elem.get_mapgen_id();

        if (mid.empty()) { continue; }

        const bool exists_hardcoded = elem.is_hardcoded();

        if (has_mapgen_for(mid)) {
            if (test_mode && exists_hardcoded) {
                debugmsg(
                    "Mapgen terrain \"%s\" exists in both JSON and a hardcoded function.  Consider removing the latter.",
                    mid.c_str());
            }
        } else if (!exists_hardcoded) {
            debugmsg("No mapgen terrain exists for \"%s\".", mid.c_str());
        }
    }
}

void overmap_terrains::finalize() {
    if (!region_settings_map.contains("default")) {
        debugmsg(
            "ERROR: can't find default overmap settings (region_map_settings 'default'), "
            "cataclysm pending.  And not the fun kind.");
    }
    terrain_types.finalize();
}

void overmap_terrains::reset() { overmap_labels::reset(); }

auto overmap_terrains::get_all() -> const std::vector<oter_t>& { return terrains.get_all(); }

static auto is_amongst_locations(
    const oter_id& oter, const cata::flat_set<overmap_location_id>& locations) -> bool {
    return std::any_of(locations.begin(), locations.end(), [&oter](const overmap_location_id& loc) {
        return loc->test(oter);
    });
}

auto overmap_special_locations::can_be_placed_on(const oter_id& oter) const -> bool {
    return is_amongst_locations(oter, locations);
}

void overmap_special_locations::deserialize(JsonIn& jsin) {
    JsonArray ja = jsin.get_array();

    if (ja.size() != 2) { ja.throw_error("expected array of size 2"); }

    ja.read(0, p, true);
    ja.read(1, locations, true);
}

void overmap_special_terrain::deserialize(JsonIn& jsin) {
    JsonObject om = jsin.get_object();
    om.read("point", p);
    om.read("overmap", terrain);
    om.read("locations", locations);
}

auto operator+(const cube_direction l, const om_direction::type r) -> cube_direction {
    return l + static_cast<int>(r);
}

auto operator+(const cube_direction d, int i) -> cube_direction {
    switch (d) {
        case cube_direction::north:
        case cube_direction::east:
        case cube_direction::south:
        case cube_direction::west:
            return static_cast<cube_direction>((static_cast<int>(d) + i) % 4);
        case cube_direction::above:
        case cube_direction::below:
            return d;
        case cube_direction::last:
            break;
    }
    debugmsg("Invalid cube_direction");
    abort();
}

auto operator-(const cube_direction l, const om_direction::type r) -> cube_direction {
    return l - static_cast<int>(r);
}

auto operator-(const cube_direction d, int i) -> cube_direction {
    switch (d) {
        case cube_direction::north:
        case cube_direction::east:
        case cube_direction::south:
        case cube_direction::west:
            return static_cast<cube_direction>((static_cast<int>(d) - i + 4) % 4);
        case cube_direction::above:
        case cube_direction::below:
            return d;
        case cube_direction::last:
            break;
    }
    debugmsg("Invalid cube_direction");
    abort();
}

auto displace(cube_direction d) -> tripoint {
    switch (d) {
        case cube_direction::north:
            return tripoint_north;
        case cube_direction::east:
            return tripoint_east;
        case cube_direction::south:
            return tripoint_south;
        case cube_direction::west:
            return tripoint_west;
        case cube_direction::above:
            return tripoint_above;
        case cube_direction::below:
            return tripoint_below;
        case cube_direction::last:
            break;
    }
    debugmsg("Invalid cube_direction");
    abort();
}

struct placed_connection {
    overmap_connection_id connection;
    pos_dir<tripoint_om_omt> where;
};

struct special_placement_result {
    std::vector<tripoint_om_omt> omts_used;
    std::vector<placed_connection> cons_used;
    std::vector<std::pair<om_pos_dir, std::string>> joins_used;
};

struct overmap_special_data {
    virtual ~overmap_special_data() = default;
    virtual void finalize(
        const std::string& context,
        const cata::flat_set<overmap_location_id>& default_locations) = 0;
    virtual void check(const std::string& context) const = 0;
    virtual auto get_terrain_at(const tripoint_rel_omt& p) const -> const oter_str_id& = 0;
    virtual auto all_terrains() const -> std::vector<oter_str_id> = 0;
    virtual auto preview_terrains() const -> std::vector<overmap_special_terrain> = 0;
    virtual auto required_locations() const -> std::vector<overmap_special_locations> = 0;
    virtual auto place(
        overmap& om, const tripoint_om_omt& origin, om_direction::type dir,
        const overmap_special& special) const -> special_placement_result = 0;
};

struct fixed_overmap_special_data: overmap_special_data {
    std::vector<overmap_special_terrain> terrains;

    fixed_overmap_special_data() = default;
    explicit fixed_overmap_special_data(const overmap_special_terrain& ter): terrains{ter} {}

    void finalize(
        const std::string& /*context*/,
        const cata::flat_set<overmap_location_id>& default_locations) override {
        // If the special has default locations, then add those to the locations
        // of each of the terrains IF the terrain has no locations already.
        for (auto& t : terrains) {
            if (t.locations.empty()) { t.locations = default_locations; }
        }
    }

    void check(const std::string& context) const override {
        std::set<oter_str_id> invalid_terrains;
        std::set<tripoint_rel_omt> points;

        for (const overmap_special_terrain& elem : terrains) {
            const oter_str_id& oter = elem.terrain;

            if (!oter.is_valid()) {
                if (!invalid_terrains.contains(oter)) {
                    // Not a huge fan of the the direct id manipulation here, but I don't know
                    // how else to do this
                    oter_str_id invalid(oter.str() + "_north");
                    if (invalid.is_valid()) {
                        debugmsg("In %s, terrain \"%s\" rotates, but is specified without a "
                                 "rotation.",
                                 context, oter.str());
                    } else {
                        debugmsg("In %s, terrain \"%s\" is invalid.", context, oter.str());
                    }
                    invalid_terrains.insert(oter);
                }
            }

            const auto& pos = elem.p;

            if (points.contains(pos)) {
                debugmsg("In %s, point %s is duplicated.", context, pos.to_string());
            } else {
                points.insert(pos);
            }

            if (elem.locations.empty()) {
                debugmsg("In %s, no location is defined for point %s or the "
                         "overall special.",
                         context, pos.to_string());
            }

            for (const auto& l : elem.locations) {
                if (!l.is_valid()) {
                    debugmsg("In %s, point %s, location \"%s\" is invalid.", context,
                             pos.to_string(), l.c_str());
                }
            }
        }
    }

    auto get_terrain_at(const tripoint_rel_omt& p) const -> const oter_str_id& override {
        const auto iter = std::
            find_if(terrains.begin(), terrains.end(), [&p](const overmap_special_terrain& elem) {
                return elem.p == p;
            });
        if (iter == terrains.end()) { return oter_str_id::NULL_ID(); }
        return iter->terrain;
    }

    auto all_terrains() const -> std::vector<oter_str_id> override {
        std::vector<oter_str_id> result;
        for (const overmap_special_terrain& ter : terrains) { result.push_back(ter.terrain); }
        return result;
    }

    auto preview_terrains() const -> std::vector<overmap_special_terrain> override {
        std::vector<overmap_special_terrain> result;
        std::copy_if(terrains.begin(), terrains.end(), std::back_inserter(result),
                     [](const overmap_special_terrain& terrain) { return terrain.p.z() == 0; });
        return result;
    }

    auto required_locations() const -> std::vector<overmap_special_locations> override {
        std::vector<overmap_special_locations> result;
        std::copy(terrains.begin(), terrains.end(), std::back_inserter(result));
        return result;
    }

    auto place(
        overmap& om, const tripoint_om_omt& origin, om_direction::type dir,
        const overmap_special& special) const -> special_placement_result override {
        special_placement_result result;

        const bool blob = special.has_flag("BLOB");

        for (const auto& elem : terrains) {
            const tripoint_om_omt location = origin + om_direction::rotate(elem.p, dir);
            result.omts_used.push_back(location);
            const oter_id tid = elem.terrain->get_rotated(dir);

            om.ter_set(location, tid);

            if (blob) {
                for (int x = -2; x <= 2; x++) {
                    for (int y = -2; y <= 2; y++) {
                        const tripoint_om_omt nearby_pos = location + point(x, y);
                        if (!overmap::inbounds(nearby_pos)) { continue; }
                        if (one_in(1 + std::abs(x) + std::abs(y))
                            && elem.can_be_placed_on(om.ter(nearby_pos))) {
                            om.ter_set(nearby_pos, tid);
                        }
                    }
                }
            }
        }

        return result;
    }
};

struct mutable_overmap_join {
    std::string id;
    std::string opposite_id;
    cata::flat_set<overmap_location_id> into_locations;
    unsigned priority;                              // NOLINT(cata-serialize)
    const mutable_overmap_join* opposite = nullptr; // NOLINT(cata-serialize)

    void deserialize(JsonIn& jin) {
        if (jin.test_string()) {
            id = jin.get_string();
        } else {
            JsonObject jo = jin.get_object();
            jo.read("id", id, true);
            jo.read("into_locations", into_locations, true);
            jo.read("opposite", opposite_id, true);
        }
    }
};

enum class join_type { mandatory, optional, available, reject, last };

template <> struct enum_traits<join_type> {
    static constexpr join_type last = join_type::last;
};

namespace io {

template <> auto enum_to_string<join_type>(join_type data) -> std::string {
    switch (data) {
        // *INDENT-OFF*
        case join_type::mandatory:
            return "mandatory";
        case join_type::optional:
            return "optional";
        case join_type::available:
            return "available";
        case join_type::reject:
            return "reject";
        // *INDENT-ON*
        case join_type::last:
            break;
    }
    debugmsg("Invalid join_type");
    abort();
}

} // namespace io

struct mutable_overmap_terrain_join {
    std::string join_id;
    const mutable_overmap_join* join = nullptr; // NOLINT(cata-serialize)
    cata::flat_set<std::string> alternative_join_ids;
    cata::flat_set<const mutable_overmap_join*> alternative_joins; // NOLINT(cata-serialize)
    join_type type = join_type::mandatory;

    void finalize(
        const std::string& context,
        const std::unordered_map<std::string, mutable_overmap_join*>& joins) {
        auto join_it = joins.find(join_id);
        if (join_it != joins.end()) {
            join = join_it->second;
        } else {
            debugmsg("invalid join id %s in %s", join_id, context);
        }
        alternative_joins.clear();
        for (const std::string& alt_join_id : alternative_join_ids) {
            auto alt_join_it = joins.find(alt_join_id);
            if (alt_join_it != joins.end()) {
                alternative_joins.insert(alt_join_it->second);
            } else {
                debugmsg("invalid join id %s in %s", alt_join_id, context);
            }
        }
    }

    void deserialize(JsonIn& jin) {
        if (jin.test_string()) {
            jin.read(join_id, true);
        } else if (jin.test_object()) {
            JsonObject jo = jin.get_object();
            jo.read("id", join_id, true);
            jo.read("type", type, true);
            jo.read("alternatives", alternative_join_ids, true);
        } else {
            jin.error("Expected string or object");
        }
    }
};

using join_map = std::unordered_map<cube_direction, mutable_overmap_terrain_join>;

struct z_constraints {
    enum class constraint_type { any, range, top, bottom, offset };

    constraint_type type = constraint_type::any;
    int min = INT_MIN;
    int max = INT_MAX;

    auto check(const tripoint_om_omt& pos, const int z_min, const int z_max) const -> bool {
        switch (type) {
            case constraint_type::any:
                return true;
            case constraint_type::range:
                return pos.z() <= max && pos.z() >= min;
            case constraint_type::top:
                return pos.z() >= z_max;
            case constraint_type::bottom:
                return pos.z() <= z_min;
            case constraint_type::offset:
                return pos.z() == max + z_max || pos.z() == min + z_min;
        }
        return false;
    }

    void deserialize(JsonIn& jsin) {
        if (jsin.test_int()) {
            int v = jsin.get_int();
            min = v;
            max = v;
            type = constraint_type::range;
        } else if (jsin.test_array()) {
            JsonArray ja = jsin.get_array();
            if (ja.size() != 2) { ja.throw_error("Array should be in format [min, max]"); }
            min = ja.get_int(0);
            max = ja.get_int(1);
            type = constraint_type::range;
        } else if (jsin.test_string()) {
            std::string type_string = jsin.get_string();
            if (type_string == "top") {
                type = constraint_type::top;
            } else if (type_string == "bottom") {
                type = constraint_type::bottom;
            } else {
                jsin.error("String should be 'top' or 'bottom'");
            }
        } else if (jsin.test_object()) {
            JsonObject jo = jsin.get_object();
            jo.read("top", max, true);
            jo.read("bottom", min, true);
            type = constraint_type::offset;
            if (max == INT_MAX && min == INT_MIN) {
                jo.throw_error("Object should have at least one of 'top' and 'bottom' properties.");
            }
        } else {
            jsin.error("Unrecognized z-constraints");
        }
    }
};

struct mutable_special_connection {
    overmap_connection_id connection;

    void deserialize(const JsonObject& jo) { jo.read("connection", connection); }

    void check(const std::string& context) const {
        if (!connection.is_valid()) {
            debugmsg("invalid connection id %s in %s", connection.str(), context);
        }
    }
};

struct mutable_overmap_terrain {
    oter_str_id terrain;
    cata::flat_set<overmap_location_id> locations;
    join_map joins;
    std::map<cube_direction, mutable_special_connection> connections;

    void finalize(
        const std::string& context,
        const std::unordered_map<std::string, mutable_overmap_join*>& special_joins,
        const cata::flat_set<overmap_location_id>& default_locations) {
        if (locations.empty()) { locations = default_locations; }
        for (join_map::value_type& p : joins) {
            mutable_overmap_terrain_join& ter_join = p.second;
            ter_join.finalize(context, special_joins);
        }
    }

    void check(const std::string& context) const {
        if (!terrain.is_valid()) {
            debugmsg("invalid overmap terrain id %s in %s", terrain.str(), context);
        }

        if (locations.empty()) { debugmsg("In %s, no locations are defined", context); }

        for (const overmap_location_id& loc : locations) {
            if (!loc.is_valid()) {
                debugmsg("invalid overmap location id %s in %s", loc.str(), context);
            }
        }

        for (const std::pair<const cube_direction, mutable_special_connection>& p : connections) {
            p.second.check(
                string_format("connection %s in %s", io::enum_to_string(p.first), context));
        }
    }

    void deserialize(JsonIn& jin) {
        JsonObject jo = jin.get_object();
        jo.read("overmap", terrain, true);
        jo.read("locations", locations);
        for (int i = 0; i != static_cast<int>(cube_direction::last); ++i) {
            cube_direction dir = static_cast<cube_direction>(i);
            std::string dir_s = io::enum_to_string(dir);
            if (jo.has_member(dir_s)) { jo.read(dir_s, joins[dir], true); }
        }
        jo.read("connections", connections);
    }
};

struct mutable_overmap_piece_candidate {
    const mutable_overmap_terrain* overmap; // NOLINT(cata-serialize)
    tripoint_om_omt pos;
    om_direction::type rot = om_direction::type::north;
};

struct mutable_overmap_placement_rule_piece {
    std::string overmap_id;
    const mutable_overmap_terrain* overmap; // NOLINT(cata-serialize)
    tripoint_rel_omt pos;
    om_direction::type rot = om_direction::type::north;

    void deserialize(const JsonObject& jo) {
        jo.read("overmap", overmap_id, true);
        jo.read("pos", pos, true);
        jo.read("rot", rot, true);
    }
};

struct mutable_overmap_placement_rule_remainder;

struct mutable_overmap_placement_rule {
    std::string name;
    std::string required_join;
    std::string scale;
    z_constraints z;
    std::optional<bool> rotate;
    std::optional<point_abs_om> om_pos;
    std::vector<mutable_overmap_placement_rule_piece> pieces;
    std::vector<overmap_special_connection> connections;
    // NOLINTNEXTLINE(cata-serialize)
    std::vector<std::pair<rel_pos_dir, const mutable_overmap_terrain_join*>> outward_joins;
    int_distribution max = int_distribution(INT_MAX);
    int weight = INT_MAX;

    auto description() const -> std::string {
        if (!name.empty()) { return name; }
        std::string first_om_id = pieces[0].overmap_id;
        if (pieces.size() == 1) {
            return first_om_id;
        } else {
            return "chunk using overmap " + first_om_id;
        }
    }

    void finalize(
        const std::string& context,
        const std::unordered_map<std::string, mutable_overmap_terrain>& special_overmaps) {
        std::unordered_map<tripoint_rel_omt, const mutable_overmap_placement_rule_piece*>
            pieces_by_pos;
        for (mutable_overmap_placement_rule_piece& piece : pieces) {
            bool inserted = pieces_by_pos.emplace(piece.pos, &piece).second;
            if (!inserted) {
                debugmsg("phase of %s has chunk with duplicated position %s", context,
                         piece.pos.to_string());
            }
            auto it = special_overmaps.find(piece.overmap_id);
            if (it == special_overmaps.end()) {
                throw std::runtime_error(string_format(
                    "phase of %s specifies overmap %s which is not defined for that special",
                    context, piece.overmap_id));
            } else {
                piece.overmap = &it->second;
            }
        }
        std::ranges::for_each(connections, &overmap_special_connection::finalize);
        outward_joins.clear();
        for (const mutable_overmap_placement_rule_piece& piece : pieces) {
            const mutable_overmap_terrain& ter = *piece.overmap;
            for (const join_map::value_type& p : ter.joins) {
                const cube_direction dir = p.first;
                const mutable_overmap_terrain_join& ter_join = p.second;
                rel_pos_dir this_side{piece.pos, dir + piece.rot};
                rel_pos_dir other_side = this_side.opposite();
                auto opposite_piece = pieces_by_pos.find(other_side.p);
                if (opposite_piece == pieces_by_pos.end()) {
                    outward_joins.emplace_back(this_side, &ter_join);
                } else if (ter_join.type != join_type::mandatory) {
                    // TODO: Validate rejects in chunks
                    continue;
                } else {
                    const std::string& opposite_join = ter_join.join->opposite_id;
                    const mutable_overmap_placement_rule_piece& other_piece =
                        *opposite_piece->second;
                    const mutable_overmap_terrain& other_om = *other_piece.overmap;

                    auto opposite_om_join = other_om.joins.find(other_side.dir - other_piece.rot);
                    if (opposite_om_join == other_om.joins.end()) {
                        debugmsg(
                            "in phase of %s, %s has adjacent pieces %s at %s and %s at "
                            "%s where the former has a join %s pointed towards the latter, "
                            "but the latter has no join pointed towards the former",
                            context, description(), piece.overmap_id, piece.pos.to_string(),
                            other_piece.overmap_id, other_piece.pos.to_string(), ter_join.join_id);
                    } else if (opposite_om_join->second.join_id != opposite_join) {
                        debugmsg(
                            "in phase of %s, %s has adjacent pieces %s at %s and %s at "
                            "%s where the former has a join %s pointed towards the latter, "
                            "expecting a matching join %s wheras the latter has the join %s "
                            "pointed towards the former",
                            context, description(), piece.overmap_id, piece.pos.to_string(),
                            other_piece.overmap_id, other_piece.pos.to_string(), ter_join.join_id,
                            opposite_join, opposite_om_join->second.join_id);
                    }
                }
            }
        }
    }
    void check(
        const std::string& context,
        const std::unordered_map<std::string, mutable_overmap_join*>& joins,
        const std::unordered_map<std::string, int_distribution>& shared) const {
        if (pieces.empty()) {
            throw std::runtime_error(
                string_format("phase of %s has chunk with zero pieces", context));
        }
        for (const auto& connection : connections) {
            if (!connection.connection.is_valid()) {
                debugmsg("invalid connection id %s in phase of %s", connection.connection.str(),
                         context);
            }
            if (connection.from && connection.initial_dir == cube_direction::last) {
                debugmsg("invalid connection direction at %s in phase of %s",
                         connection.p.to_string(), context);
            }
        }
        int min_max = max.minimum();
        if (min_max < 0) {
            debugmsg("phase of %s specifies max which might be as low as %d; this should "
                     "be a positive number",
                     context, min_max);
        }
        if (!required_join.empty()) {
            auto join = joins.find(required_join);
            if (join == joins.end()) {
                debugmsg("invalid join id %s in phase of %s", required_join, context);
            }
        }
        if (!scale.empty()) {
            auto dist = shared.find(scale);
            if (dist == shared.end()) {
                debugmsg("invalid shared multiplier %s in phase of %s", scale, context);
            }
        }
    }

    auto realise(int scale) const -> mutable_overmap_placement_rule_remainder;

    void deserialize(const JsonObject& jo) {
        jo.read("name", name);
        if (jo.has_member("overmap")) {
            pieces.emplace_back();
            jo.read("overmap", pieces.back().overmap_id, true);
        } else if (jo.has_member("chunk")) {
            jo.read("chunk", pieces);
        } else {
            jo.throw_error(R"(placement rule must specify at least one of "overmap" or "chunk")");
        }
        jo.read("connections", connections);
        jo.read("join", required_join);
        jo.read("scale", scale);
        jo.read("z", z);
        jo.read("rotate", rotate);
        jo.read("om_pos", om_pos);
        jo.read("max", max);
        jo.read("weight", weight);
    }
};

namespace {

auto normalize_overmap_origin_range(inclusive_cuboid<tripoint_om_omt> range)
    -> inclusive_cuboid<tripoint_om_omt> {
    if (range.p_min.x() > range.p_max.x()) { std::swap(range.p_min.x(), range.p_max.x()); }
    if (range.p_min.y() > range.p_max.y()) { std::swap(range.p_min.y(), range.p_max.y()); }
    if (range.p_min.z() > range.p_max.z()) { std::swap(range.p_min.z(), range.p_max.z()); }
    return range;
}

auto load_overmap_origin_range(const JsonValue& value) -> inclusive_cuboid<tripoint_om_omt> {
    if (value.test_array()) {
        auto point = tripoint_om_omt();
        value.read(point, true);
        return inclusive_cuboid<tripoint_om_omt>(point, point);
    }
    if (value.test_object()) {
        auto jo = value.get_object();
        auto range = inclusive_cuboid<tripoint_om_omt>();
        mandatory(jo, false, "from", range.p_min);
        mandatory(jo, false, "to", range.p_max);
        return normalize_overmap_origin_range(range);
    }

    value.throw_error(
        R"(overmap_origin must be a point [x, y, z] or an object with "from" and "to")");
}

} // namespace

struct mutable_overmap_placement_rule_remainder {
    const mutable_overmap_placement_rule* parent;
    int max = INT_MAX;
    int weight = INT_MAX;

    auto description() const -> std::string { return parent->description(); }

    auto get_weight() const -> int { return std::min(max, weight); }

    auto is_exhausted() const -> bool { return get_weight() == 0; }

    void decrement() { --max; }

    auto positions(om_direction::type rot) const -> std::vector<tripoint_rel_omt> {
        std::vector<tripoint_rel_omt> result;
        for (const mutable_overmap_placement_rule_piece& piece : parent->pieces) {
            result.push_back(rotate(piece.pos, rot));
        }
        return result;
    }
    auto pieces(const tripoint_om_omt& origin, om_direction::type rot) const
        -> std::vector<mutable_overmap_piece_candidate> {
        std::vector<mutable_overmap_piece_candidate> result;
        for (const mutable_overmap_placement_rule_piece& piece : parent->pieces) {
            tripoint_rel_omt rotated_offset = rotate(piece.pos, rot);
            result.push_back({piece.overmap, origin + rotated_offset, add(rot, piece.rot)});
        }
        return result;
    }
    auto outward_joins(const tripoint_om_omt& origin, om_direction::type rot) const
        -> std::vector<std::pair<om_pos_dir, const mutable_overmap_terrain_join*>> {
        std::vector<std::pair<om_pos_dir, const mutable_overmap_terrain_join*>> result;
        for (const std::pair<rel_pos_dir, const mutable_overmap_terrain_join*>& p :
             parent->outward_joins) {
            tripoint_rel_omt rotated_offset = rotate(p.first.p, rot);
            om_pos_dir p_d{origin + rotated_offset, p.first.dir + rot};
            result.emplace_back(p_d, p.second);
        }
        return result;
    }
};

auto mutable_overmap_placement_rule::realise(int scale) const
    -> mutable_overmap_placement_rule_remainder {
    return mutable_overmap_placement_rule_remainder{this, max.sample(scale), weight};
}

// When building a mutable overmap special we maintain a collection of
// unresolved joins.  We need to be able to index that collection in
// various ways, so it gets its own struct to maintain the relevant invariants.
class joins_tracker {
public:
    struct join {
        om_pos_dir where;
        join_type type;
        const mutable_overmap_join* join;
    };
    using iterator = std::list<join>::iterator;
    using const_iterator = std::list<join>::const_iterator;

    auto any_unresolved() const -> bool { return !unresolved.empty(); }

    auto mandatory_amount_at(const tripoint_om_omt& pos) const -> int {
        int ret = 0;
        for (iterator it : unresolved.all_at(pos)) {
            if (it->type == join_type::mandatory) { ret++; }
        }
        return ret;
    }

    auto all_unresolved_at(const tripoint_om_omt& pos) const -> std::vector<const join*> {
        std::vector<const join*> result;
        for (iterator it : unresolved.all_at(pos)) { result.push_back(&*it); }
        return result;
    }

    auto is_finished() const -> bool {
        for (const auto& join : postponed) {
            if (join.type == join_type::mandatory) { return false; }
        }
        return true;
    }

    auto any_postponed_at(const tripoint_om_omt& p) const -> bool { return postponed.any_at(p); }

    void consistency_check() const {
        if (test_mode) {
            // Enable this to check the class invariants, at the cost of more runtime
            // verify that there are no positions in common between the
            // resolved and postponed lists
            for (const join& j : postponed) {
                auto j_pos = j.where.p;
                if (unresolved.any_at(j_pos)) {
                    std::vector<iterator> unr = unresolved.all_at(j_pos);
                    if (unr.empty()) {
                        debugmsg("inconsistency between all_at and any_at");
                    } else {
                        const join& unr_j = *unr.front();
                        debugmsg("postponed and unresolved should be disjoint but are not at "
                                 "%s where unresolved has %s: %s",
                                 j_pos.to_string(), unr_j.where.p.to_string(), unr_j.join->id);
                    }
                    abort();
                }
            }
        }
    }

    enum class join_status {
        disallowed,            // Conflicts with existing join, and at least one was mandatory
        matched_available,     // Matches an existing non-mandatory join
        matched_non_available, // Matches an existing mandatory join
        mismatched_available,  // Points at an incompatible join, but both are non-mandatory
        free,                  // Doesn't point at another join at all
    };

    auto allows(const om_pos_dir& this_side, const mutable_overmap_terrain_join& this_ter_join)
        const -> join_status {
        om_pos_dir other_side = this_side.opposite();

        auto is_allowed_opposite = [&](const std::string& candidate) {
            const mutable_overmap_join& this_join = *this_ter_join.join;

            if (this_join.opposite_id == candidate) { return true; }

            for (const mutable_overmap_join* alt_join : this_ter_join.alternative_joins) {
                if (alt_join->opposite_id == candidate) { return true; }
            }

            return false;
        };

        if (const join* existing = resolved.find(other_side)) {
            join_type other_type = existing->type;
            if (is_allowed_opposite(existing->join->id)) {
                if (other_type == join_type::mandatory) {
                    return join_status::matched_non_available;
                } else if (other_type == join_type::reject
                           || this_ter_join.type == join_type::reject) {
                    return join_status::disallowed;
                } else {
                    return join_status::matched_available;
                }
            } else {
                if (other_type == join_type::mandatory
                    || this_ter_join.type == join_type::mandatory) {
                    return join_status::disallowed;
                } else {
                    return join_status::mismatched_available;
                }
            }
        } else {
            return join_status::free;
        }
    }

    void add_joins_for(
        const mutable_overmap_terrain& ter, const tripoint_om_omt& pos, om_direction::type rot,
        const std::vector<om_pos_dir>& suppressed_joins) {
        consistency_check();

        std::unordered_set<om_pos_dir> avoid(suppressed_joins.begin(), suppressed_joins.end());

        for (const std::pair<const cube_direction, mutable_overmap_terrain_join>& p : ter.joins) {
            cube_direction dir = p.first + rot;
            const mutable_overmap_terrain_join& this_side_join = p.second;

            om_pos_dir this_side{pos, dir};
            om_pos_dir other_side = this_side.opposite();

            if (const join* other_side_join = resolved.find(other_side)) {
                erase_unresolved(this_side);
                if (!avoid.contains(this_side)) {
                    used.emplace_back(other_side, other_side_join->join->id);
                    // Because of the existence of alternative joins, we don't
                    // simply add this_side_join here, we add the opposite of
                    // the opposite that was actually present (this saves us
                    // from heaving to search through the alternates to find
                    // which one actually matched).
                    used.emplace_back(this_side, other_side_join->join->opposite_id);
                }
            } else {
                // If there were postponed joins pointing into this point,
                // so we need to un-postpone them because it might now be
                // possible to satisfy them.
                restore_postponed_at(other_side.p);
                if (this_side_join.type == join_type::mandatory
                    || this_side_join.type == join_type::optional) {
                    const mutable_overmap_join* opposite_join = this_side_join.join->opposite;
                    add_unresolved(other_side, this_side_join.type, opposite_join);
                }
            }
            resolved.add(this_side, this_side_join.type, this_side_join.join);
        }
        consistency_check();
    }

    auto pick_top_priority() const -> tripoint_om_omt {
        assert(any_unresolved());
        auto priority_it = std::find_if(
            unresolved_priority_index.begin(), unresolved_priority_index.end(),
            [](const cata::flat_set<iterator, compare_iterators>& its) { return !its.empty(); });
        assert(priority_it != unresolved_priority_index.end());
        auto it = random_entry(*priority_it);
        const tripoint_om_omt& pos = it->where.p;
        assert(!postponed.any_at(pos));
        return pos;
    }
    void postpone(const tripoint_om_omt& pos) {
        consistency_check();
        for (iterator it : unresolved.all_at(pos)) {
            postponed.add(*it);
            [[maybe_unused]] const bool erased = erase_unresolved(it->where);
            assert(erased);
        }
        consistency_check();
    }
    void restore_postponed_at(const tripoint_om_omt& pos) {
        for (iterator it : postponed.all_at(pos)) {
            add_unresolved(it->where, it->type, it->join);
            postponed.erase(it);
        }
        consistency_check();
    }
    void restore_postponed() {
        consistency_check();
        for (const join& j : postponed) { add_unresolved(j.where, j.type, j.join); }
        postponed.clear();
    }

    auto all_used() const -> const std::vector<std::pair<om_pos_dir, std::string>>& { return used; }

private:
    struct indexed_joins {
        std::list<join> joins;
        std::unordered_map<om_pos_dir, iterator> position_index;

        auto begin() -> iterator { return joins.begin(); }

        auto end() -> iterator { return joins.end(); }

        auto begin() const -> const_iterator { return joins.begin(); }

        auto end() const -> const_iterator { return joins.end(); }

        auto empty() const -> bool { return joins.empty(); }

        auto count(const om_pos_dir& p) const -> bool { return position_index.contains(p); }

        auto find(const om_pos_dir& p) const -> const join* {
            auto it = position_index.find(p);
            if (it == position_index.end()) { return nullptr; }
            return &*it->second;
        }

        auto any_at(const tripoint_om_omt& pos) const -> bool {
            for (cube_direction dir : all_enum_values<cube_direction>()) {
                if (count(om_pos_dir{pos, dir})) { return true; }
            }
            return false;
        }

        auto all_at(const tripoint_om_omt& pos) const -> std::vector<iterator> {
            std::vector<iterator> result;
            for (cube_direction dir : all_enum_values<cube_direction>()) {
                om_pos_dir key{pos, dir};
                auto pos_it = position_index.find(key);
                if (pos_it != position_index.end()) { result.push_back(pos_it->second); }
            }
            return result;
        }

        auto add(const om_pos_dir& p, const join_type& t, const mutable_overmap_join* j)
            -> iterator {
            return add({p, t, j});
        }

        auto add(const join& j) -> iterator {
            joins.push_front(j);
            auto it = joins.begin();
            [[maybe_unused]] const bool inserted = position_index.emplace(j.where, it).second;
            assert(inserted);
            return it;
        }

        void erase(const iterator it) {
            [[maybe_unused]] const size_t erased = position_index.erase(it->where);
            assert(erased);
            joins.erase(it);
        }

        void clear() {
            joins.clear();
            position_index.clear();
        }
    };

    void add_unresolved(const om_pos_dir& p, const join_type& t, const mutable_overmap_join* j) {
        iterator it = unresolved.add(p, t, j);
        unsigned priority = it->join->priority;
        if (unresolved_priority_index.size() <= priority) {
            unresolved_priority_index.resize(priority + 1);
        }
        [[maybe_unused]] const bool inserted =
            unresolved_priority_index[priority].insert(it).second;
        assert(inserted);
    }

    auto erase_unresolved(const om_pos_dir& p) -> bool {
        auto pos_it = unresolved.position_index.find(p);
        if (pos_it == unresolved.position_index.end()) { return false; }
        iterator it = pos_it->second;
        unsigned priority = it->join->priority;
        assert(priority < unresolved_priority_index.size());
        [[maybe_unused]] const size_t erased = unresolved_priority_index[priority].erase(it);
        assert(erased);
        unresolved.erase(it);
        return true;
    }

    struct compare_iterators {
        auto operator()(iterator l, iterator r) -> bool { return l->where < r->where; }
    };

    indexed_joins unresolved;
    std::vector<cata::flat_set<iterator, compare_iterators>> unresolved_priority_index;

    indexed_joins resolved;
    indexed_joins postponed;

    std::vector<std::pair<om_pos_dir, std::string>> used;
};

struct mutable_overmap_phase_remainder {
    std::vector<mutable_overmap_placement_rule_remainder> rules;

    struct satisfy_result {
        tripoint_om_omt origin;
        om_direction::type dir;
        mutable_overmap_placement_rule_remainder* rule;
        std::vector<om_pos_dir> suppressed_joins;
        // For debugging purposes it's really handy to have a record of exactly
        // what happened during placement of a mutable special when it fails,
        // so to aid that we provide a human-readable description here which is
        // only used in the event of a placement error.
        std::string description;
    };

    auto all_rules_exhausted() const -> bool {
        return std::all_of(
            rules.begin(), rules.end(), [](const mutable_overmap_placement_rule_remainder& rule) {
                return rule.is_exhausted();
            });
    }

    struct can_place_result {
        int num_context_mandatory_joins_matched;
        int num_my_non_available_matched;
        std::vector<om_pos_dir> supressed_joins;

        auto as_pair() const -> std::pair<int, int> {
            return {num_context_mandatory_joins_matched, num_my_non_available_matched};
        }

        friend auto operator==(const can_place_result& l, const can_place_result& r) -> bool {
            return l.as_pair() == r.as_pair();
        }

        friend auto operator<(const can_place_result& l, const can_place_result& r) -> bool {
            return l.as_pair() < r.as_pair();
        }
    };

    auto can_place(
        const overmap& om, const mutable_overmap_placement_rule_remainder& rule,
        const tripoint_om_omt& origin, om_direction::type dir,
        const joins_tracker& unresolved) const -> std::optional<can_place_result> {
        std::vector<mutable_overmap_piece_candidate> pieces = rule.pieces(origin, dir);
        int context_mandatory_joins_shortfall = 0;

        bool have_required_join = rule.parent->required_join.empty();
        for (const mutable_overmap_piece_candidate& piece : pieces) {
            if (!overmap::inbounds(piece.pos)) { return std::nullopt; }
            if (!is_amongst_locations(om.ter(piece.pos), piece.overmap->locations)) {
                return std::nullopt;
            }
            if (unresolved.any_postponed_at(piece.pos)) { return std::nullopt; }
            if (!have_required_join) {
                for (const auto& join : piece.overmap->joins) {
                    if (join.second.join_id == rule.parent->required_join) {
                        have_required_join = true;
                        break;
                    }
                }
            }
            context_mandatory_joins_shortfall -= unresolved.mandatory_amount_at(piece.pos);
        }
        if (!have_required_join) { return std::nullopt; }

        int num_my_non_available_matched = 0;

        std::vector<std::pair<om_pos_dir, const mutable_overmap_terrain_join*>> remaining_joins =
            rule.outward_joins(origin, dir);
        std::vector<om_pos_dir> suppressed_joins;

        for (const std::pair<om_pos_dir, const mutable_overmap_terrain_join*>& p :
             remaining_joins) {
            const om_pos_dir& pos_d = p.first;
            const mutable_overmap_terrain_join& ter_join = *p.second;
            const mutable_overmap_join& join = *ter_join.join;
            switch (unresolved.allows(pos_d, ter_join)) {
                case joins_tracker::join_status::disallowed:
                    return std::nullopt;
                case joins_tracker::join_status::matched_non_available:
                    ++context_mandatory_joins_shortfall;
                // fallthrough
                case joins_tracker::join_status::matched_available:
                    if (ter_join.type == join_type::mandatory) { ++num_my_non_available_matched; }
                    continue;
                case joins_tracker::join_status::mismatched_available:
                    suppressed_joins.push_back(pos_d);
                // fallthrough
                case joins_tracker::join_status::free:
                    if (join.id == rule.parent->required_join) { return std::nullopt; }
                    break;
            }
            if (ter_join.type != join_type::mandatory) { continue; }
            // Verify that the remaining joins lead to
            // suitable locations
            tripoint_om_omt neighbour = pos_d.p + displace(pos_d.dir);
            if (!overmap::inbounds(neighbour)) { return std::nullopt; }
            const oter_id& neighbour_terrain = om.ter(neighbour);
            if (!is_amongst_locations(neighbour_terrain, join.into_locations)) {
                return std::nullopt;
            }
        }
        return can_place_result{
            context_mandatory_joins_shortfall, num_my_non_available_matched, suppressed_joins};
    }

    auto satisfy(
        const overmap& om, const tripoint_om_omt& pos, const joins_tracker& unresolved,
        const bool rotatable, const int z_min, const int z_max) -> satisfy_result {
        weighted_int_list<satisfy_result> options;

        for (mutable_overmap_placement_rule_remainder& rule : rules) {
            std::vector<satisfy_result> pos_dir_options;
            can_place_result best_result{0, 0, {}};

            if (!rule.parent->z.check(pos, z_min, z_max)) { continue; }

            for (om_direction::type dir : om_direction::all) {
                for (const tripoint_rel_omt& piece_pos : rule.positions(dir)) {
                    tripoint_om_omt origin = pos - piece_pos;

                    if (std::optional<can_place_result> result =
                            can_place(om, rule, origin, dir, unresolved)) {
                        if (best_result < *result) {
                            pos_dir_options.clear();
                            best_result = *result;
                        }
                        if (*result == best_result) {
                            pos_dir_options.push_back(satisfy_result{
                                origin, dir, &rule, result.value().supressed_joins, {}});
                        }
                    }
                }

                if (rule.parent->rotate ? !(*rule.parent->rotate) : !rotatable) { break; }
            }

            if (auto chosen_result = random_entry_opt(pos_dir_options)) {
                options.add(*chosen_result, rule.get_weight());
            }
        }
        std::string joins_s = enumerate_as_string(
            unresolved.all_unresolved_at(pos), [](const joins_tracker::join* j) {
                return string_format("%s: %s", io::enum_to_string(j->where.dir), j->join->id);
            });

        if (satisfy_result* picked = options.pick()) {
            om_direction::type dir = picked->dir;
            const mutable_overmap_placement_rule_remainder& rule = *picked->rule;
            picked->description = string_format(
                "At %s chose '%s' rot %d with neighbours N:%s E:%s S:%s W:%s and constraints "
                "%s",
                pos.to_string(), rule.description(), static_cast<int>(dir),
                om.ter(pos + point_north).id().str(), om.ter(pos + point_east).id().str(),
                om.ter(pos + point_south).id().str(), om.ter(pos + point_west).id().str(), joins_s);
            picked->rule->decrement();
            return *picked;
        } else {
            std::string rules_s = enumerate_as_string(
                rules, [](const mutable_overmap_placement_rule_remainder& rule) {
                    if (rule.is_exhausted()) {
                        return string_format("(%s)", rule.description());
                    } else {
                        return rule.description();
                    }
                });
            std::string message = string_format(
                "At %s FAILED to match on terrain %s with neighbours N:%s E:%s S:%s W:%s and "
                "constraints %s from amongst rules %s",
                pos.to_string(), om.ter(pos).id().str(), om.ter(pos + point_north).id().str(),
                om.ter(pos + point_east).id().str(), om.ter(pos + point_south).id().str(),
                om.ter(pos + point_west).id().str(), joins_s, rules_s);
            return {{}, om_direction::type::invalid, nullptr, {}, std::move(message)};
        }
    }
};

struct mutable_overmap_phase {
    std::vector<mutable_overmap_placement_rule> rules;

    auto realise(overmap& om, std::unordered_map<std::string, int> scales) const
        -> mutable_overmap_phase_remainder {
        std::vector<mutable_overmap_placement_rule_remainder> realised_rules;
        for (const mutable_overmap_placement_rule& rule : rules) {
            if (rule.om_pos && *rule.om_pos != om.pos()) { continue; }
            int scale = !rule.scale.empty() ? scales[rule.scale] : 1;
            realised_rules.push_back(rule.realise(scale));
        }
        return {realised_rules};
    }

    void deserialize(JsonIn& jin) { jin.read(rules, true); }
};

template <typename Tripoint> pos_dir<Tripoint> pos_dir<Tripoint>::opposite() const {
    switch (dir) {
        case cube_direction::north:
            return {p + tripoint_north, cube_direction::south};
        case cube_direction::east:
            return {p + tripoint_east, cube_direction::west};
        case cube_direction::south:
            return {p + tripoint_south, cube_direction::north};
        case cube_direction::west:
            return {p + tripoint_west, cube_direction::east};
        case cube_direction::above:
            return {p + tripoint_above, cube_direction::below};
        case cube_direction::below:
            return {p + tripoint_below, cube_direction::above};
        case cube_direction::last:
            break;
    }
    debugmsg("Invalid cube_direction");
    abort();
}

template <typename Tripoint> void pos_dir<Tripoint>::serialize(JsonOut& jsout) const {
    jsout.start_array();
    jsout.write(p);
    jsout.write(dir);
    jsout.end_array();
}

template <typename Tripoint> void pos_dir<Tripoint>::deserialize(JsonIn& jsin) {
    JsonArray ja = jsin.get_array();
    if (ja.size() != 2) { ja.throw_error("Expected array of size 2"); }
    ja.read(0, p);
    ja.read(1, dir);
}

template <typename Tripoint> bool pos_dir<Tripoint>::operator==(const pos_dir<Tripoint>& r) const {
    return p == r.p && dir == r.dir;
}

template <typename Tripoint> bool pos_dir<Tripoint>::operator<(const pos_dir<Tripoint>& r) const {
    return std::tie(p, dir) < std::tie(r.p, r.dir);
}

template struct pos_dir<tripoint_om_omt>;
template struct pos_dir<tripoint_rel_omt>;

struct mutable_overmap_special_data: overmap_special_data {
    std::vector<overmap_special_locations> check_for_locations;
    std::vector<mutable_overmap_join> joins_vec;
    std::unordered_map<std::string, int_distribution> shared_dist;
    std::unordered_map<std::string, mutable_overmap_join*> joins;
    std::unordered_map<std::string, mutable_overmap_terrain> overmaps;
    std::string root;
    std::vector<mutable_overmap_phase> phases;

    void finalize(
        const std::string& context,
        const cata::flat_set<overmap_location_id>& default_locations) override {
        if (check_for_locations.empty()) {
            check_for_locations.push_back(root_as_overmap_special_terrain());
        }
        joins.clear();
        for (size_t i = 0; i != joins_vec.size(); ++i) {
            mutable_overmap_join& join = joins_vec[i];
            if (join.into_locations.empty()) { join.into_locations = default_locations; }
            join.priority = i;
            joins.emplace(join.id, &join);
        }
        for (mutable_overmap_join& join : joins_vec) {
            if (join.opposite_id.empty()) {
                join.opposite_id = join.id;
                join.opposite = &join;
                continue;
            }
            auto opposite_it = joins.find(join.opposite_id);
            if (opposite_it == joins.end()) {
                // Error reported later in check()
                continue;
            }
            join.opposite = opposite_it->second;
        }
        for (std::pair<const std::string, mutable_overmap_terrain>& p : overmaps) {
            mutable_overmap_terrain& ter = p.second;
            ter.finalize(string_format("overmap %s in %s", p.first, context), joins,
                         default_locations);
        }
        for (mutable_overmap_phase& phase : phases) {
            for (mutable_overmap_placement_rule& rule : phase.rules) {
                rule.finalize(context, overmaps);
            }
        }
    }

    void check(const std::string& context) const override {
        if (joins_vec.size() != joins.size()) { debugmsg("duplicate join id in %s", context); }
        for (const mutable_overmap_join& join : joins_vec) {
            if (join.opposite) {
                if (join.opposite->opposite_id != join.id) {
                    debugmsg(
                        "in %1$s: join id %2$s specifies its opposite to be %3$s, but "
                        "the opposite of %3$s is %4$s, when it should match the "
                        "original id %2$s",
                        context, join.id, join.opposite_id, join.opposite->opposite_id);
                }
            } else {
                debugmsg("in %s: join id '%s' specified as opposite of '%s' not valid", context,
                         join.opposite_id, join.id);
            }
        }
        for (const std::pair<const std::string, mutable_overmap_terrain>& p : overmaps) {
            const mutable_overmap_terrain& ter = p.second;
            ter.check(string_format("overmap %s in %s", p.first, context));
        }
        if (!overmaps.contains(root)) {
            debugmsg("root %s is not amongst the defined overmaps for %s", root, context);
        }
        for (const mutable_overmap_phase& phase : phases) {
            for (const mutable_overmap_placement_rule& rule : phase.rules) {
                rule.check(context, joins, shared_dist);
            }
        }
    }

    auto get_terrain_at(const tripoint_rel_omt& p) const -> const oter_str_id& override {
        auto it = overmaps.find(root);
        if (p != tripoint_rel_omt::zero() || it == overmaps.end()) {
            return oter_str_id::NULL_ID();
        }
        return it->second.terrain;
    }

    auto root_as_overmap_special_terrain() const -> overmap_special_terrain {
        auto it = overmaps.find(root);
        if (it == overmaps.end()) {
            debugmsg("root '%s' is not an overmap in this special", root);
            return {};
        }
        const mutable_overmap_terrain& root_om = it->second;
        return {tripoint_rel_omt::zero(), root_om.terrain, root_om.locations};
    }

    auto all_terrains() const -> std::vector<oter_str_id> override {
        std::vector<oter_str_id> result;
        for (const auto& ter : overmaps) { result.push_back(ter.second.terrain); }
        return result;
    }

    auto preview_terrains() const -> std::vector<overmap_special_terrain> override {
        return std::vector<overmap_special_terrain>{root_as_overmap_special_terrain()};
    }

    auto required_locations() const -> std::vector<overmap_special_locations> override {
        return check_for_locations;
    }

    // Returns a list of the points placed and a list of the joins used
    auto place(
        overmap& om, const tripoint_om_omt& origin, om_direction::type dir,
        const overmap_special& special) const -> special_placement_result override {
        std::vector<tripoint_om_omt> result;
        std::vector<placed_connection> connections_placed;

        const bool rotatable = special.is_rotatable();

        auto it = overmaps.find(root);
        if (it == overmaps.end()) {
            debugmsg("Invalid root %s", root);
            return {result, {}, {}};
        }

        joins_tracker unresolved;

        // This is for debugging only, it tracks a human-readable description
        // of what happened to be put in the debugmsg in the event of failure.
        std::vector<std::string> descriptions;

        std::unordered_map<std::string, int> scales;
        for (const auto& dist : shared_dist) { scales[dist.first] = dist.second.sample(); }

        int z_min = INT_MAX;
        int z_max = INT_MIN;

        // Helper function to add a particular mutable_overmap_terrain at a
        // particular place.
        auto add_ter =
            [&](const mutable_overmap_terrain& ter, const tripoint_om_omt& pos,
                om_direction::type rot, const std::vector<om_pos_dir>& suppressed_joins) {
                const oter_id tid = ter.terrain->get_rotated(rot);
                om.ter_set(pos, tid);
                unresolved.add_joins_for(ter, pos, rot, suppressed_joins);
                result.push_back(pos);
                z_min = std::min(z_min, pos.z());
                z_max = std::max(z_max, pos.z());

                // Accumulate connections to be dealt with later
                for (const std::pair<const cube_direction, mutable_special_connection>& p :
                     ter.connections) {
                    cube_direction base_dir = p.first;
                    const mutable_special_connection& conn = p.second;
                    cube_direction dir = base_dir + rot;
                    tripoint_om_omt conn_pos = pos + displace(dir);
                    if (overmap::inbounds(conn_pos)) {
                        connections_placed.push_back({conn.connection, {conn_pos, dir}});
                    }
                }
            };

        const mutable_overmap_terrain& root_omt = it->second;
        add_ter(root_omt, origin, dir, {});

        auto current_phase = phases.begin();
        mutable_overmap_phase_remainder phase_remaining = current_phase->realise(om, scales);

        while (unresolved.any_unresolved()) {
            tripoint_om_omt next_pos = unresolved.pick_top_priority();
            mutable_overmap_phase_remainder::satisfy_result satisfy_result =
                phase_remaining.satisfy(om, next_pos, unresolved, rotatable, z_min, z_max);
            descriptions.push_back(std::move(satisfy_result.description));
            const mutable_overmap_placement_rule_remainder* rule = satisfy_result.rule;
            if (rule) {
                const tripoint_om_omt& origin = satisfy_result.origin;
                om_direction::type rot = satisfy_result.dir;
                std::vector<mutable_overmap_piece_candidate> pieces = rule->pieces(origin, rot);
                for (const mutable_overmap_piece_candidate& piece : pieces) {
                    const mutable_overmap_terrain& ter = *piece.overmap;
                    add_ter(ter, piece.pos, piece.rot, satisfy_result.suppressed_joins);
                }
                for (const auto& connection : rule->parent->connections) {
                    const auto connection_pos = origin + om_direction::rotate(connection.p, rot);
                    const auto connection_dir =
                        connection.initial_dir == cube_direction::last
                            ? cube_direction::last
                            : connection.initial_dir + rot;
                    if (overmap::inbounds(connection_pos)) {
                        connections_placed.push_back(
                            {.connection = connection.connection,
                             .where = {.p = connection_pos, .dir = connection_dir}});
                    }
                }
            } else {
                unresolved.postpone(next_pos);
            }
            if (!unresolved.any_unresolved() || phase_remaining.all_rules_exhausted()) {
                ++current_phase;
                if (current_phase == phases.end()) { break; }
                descriptions.push_back(
                    string_format("## Entering phase %td", current_phase - phases.begin()));
                phase_remaining = current_phase->realise(om, scales);
                unresolved.restore_postponed();
            }
        }

        if (!unresolved.is_finished()) {
            // This is an error in the JSON; extract some useful info to help
            // the user debug it
            unresolved.restore_postponed();
            tripoint_om_omt p = unresolved.pick_top_priority();

            const oter_id& current_terrain = om.ter(p);
            std::string joins = enumerate_as_string(
                unresolved.all_unresolved_at(p), [](const joins_tracker::join* dir_join) {
                    return string_format(
                        "%s: %s", io::enum_to_string(dir_join->where.dir), dir_join->join->id);
                });

            debugmsg(
                "Spawn of mutable special %s had unresolved joins.  Existing terrain "
                "at %s was %s; joins were %s\nComplete record of placement follows:\n%s",
                special.id.str(), p.to_string(), current_terrain.id().str(), joins,
                join(descriptions, "\n"));

            om.add_note(p, string_format("U:R;DEBUG: unresolved joins %s at %s placing %s", joins,
                                         p.to_string(), special.id.str()));
        }

        return {result, connections_placed, unresolved.all_used()};
    }
};

overmap_special::overmap_special(const overmap_special_id& i, const overmap_special_terrain& ter)
    : id(i),
      subtype_(overmap_special_subtype::fixed),
      data_{make_shared_fast<fixed_overmap_special_data>(ter)} {}

auto overmap_special::requires_city() const -> bool {
    return constraints_.city_size.min > 0
        || constraints_.city_distance.max < std::max(OMAPX, OMAPY);
}

auto overmap_special::can_belong_to_city(const tripoint_om_omt& p, const city& cit) const -> bool {
    return constraints_.city_distance.contains(cit.get_distance_from(p) - (cit.size));
}

auto overmap_special::longest_side() const -> int {
    // Figure out the longest side of the special for purposes of determining our sector size
    // when attempting placements.
    std::vector<overmap_special_locations> req_locations = required_locations();
    auto min_max_x = std::minmax_element(
        req_locations.begin(), req_locations.end(),
        [](const overmap_special_locations& lhs, const overmap_special_locations& rhs) {
            return lhs.p.x() < rhs.p.x();
        });

    auto min_max_y = std::minmax_element(
        req_locations.begin(), req_locations.end(),
        [](const overmap_special_locations& lhs, const overmap_special_locations& rhs) {
            return lhs.p.y() < rhs.p.y();
        });

    const int width = min_max_x.second->p.x() - min_max_x.first->p.x();
    const int height = min_max_y.second->p.y() - min_max_y.first->p.y();
    return std::max(width, height) + 1;
}

auto overmap_special::get_terrain_at(const tripoint_rel_omt& p) const -> const oter_str_id& {
    return data_->get_terrain_at(p);
}

auto overmap_special::all_terrains() const -> std::vector<oter_str_id> {
    std::vector<oter_str_id> result = data_->all_terrains();

    for (const auto& nested : get_nested_specials()) {
        auto inner = nested.second->all_terrains();
        result.insert(result.end(), std::make_move_iterator(inner.begin()),
                      std::make_move_iterator(inner.end()));
    }
    return result;
}

auto overmap_special::preview_terrains() const -> std::vector<overmap_special_terrain> {
    std::vector<overmap_special_terrain> result = data_->preview_terrains();

    for (const auto& nested : get_nested_specials()) {
        for (const auto& ter : nested.second->preview_terrains()) {
            overmap_special_terrain rel_ter = ter;
            rel_ter.p += nested.first.raw();
            if (rel_ter.p.z() == 0) { result.push_back(rel_ter); }
        }
    }
    return result;
}

auto overmap_special::required_locations() const -> std::vector<overmap_special_locations> {
    // TODO: It's called a lot during mapgen, and should probably be cached
    // instead of making thousands of copies
    std::vector<overmap_special_locations> result = data_->required_locations();

    for (const auto& nested : get_nested_specials()) {
        for (const auto& loc : nested.second->required_locations()) {
            overmap_special_locations rel_loc = loc;
            rel_loc.p += nested.first.raw();
            result.push_back(rel_loc);
        }
    }
    return result;
}

auto overmap_special::place(overmap& om, const tripoint_om_omt& origin, om_direction::type dir)
    const -> special_placement_result {
    return data_->place(om, origin, dir, *this);
}

auto overmap_special::get_args(const mapgendata& md) const -> mapgen_arguments {
    return mapgen_params_.get_args(md, mapgen_parameter_scope::overmap_special);
}

void overmap_special::load(const JsonObject& jo, const std::string& src) {
    const bool strict = is_strict_enabled(src);
    // city_building is just an alias of overmap_special
    // TODO: This comparison is a hack. Separate them properly.
    const bool is_special = jo.get_string("type", "") == "overmap_special";
    const overmap_special_subtype old_type = was_loaded ? subtype_ : overmap_special_subtype::last;

    optional(jo, was_loaded, "subtype", subtype_, overmap_special_subtype::fixed);
    optional(jo, was_loaded, "locations", default_locations_);
    optional(jo, was_loaded, "connections", connections);

    switch (subtype_) {
        case overmap_special_subtype::fixed: {
            shared_ptr_fast<fixed_overmap_special_data> fixed_data;
            if (was_loaded && old_type == subtype_) {
                auto data = std::dynamic_pointer_cast<const fixed_overmap_special_data>(data_);
                fixed_data = make_shared_fast<fixed_overmap_special_data>(*data);
            } else {
                fixed_data = make_shared_fast<fixed_overmap_special_data>();
            }

            mandatory(jo, was_loaded, "overmaps", fixed_data->terrains);

            data_ = std::move(fixed_data);
            break;
        }
        case overmap_special_subtype::mutable_: {
            shared_ptr_fast<mutable_overmap_special_data> mutable_data;
            if (was_loaded && old_type == subtype_) {
                auto data = std::dynamic_pointer_cast<const mutable_overmap_special_data>(data_);
                mutable_data = make_shared_fast<mutable_overmap_special_data>(*data);
            } else {
                mutable_data = make_shared_fast<mutable_overmap_special_data>();
            }

            optional(jo, was_loaded, "check_for_locations", mutable_data->check_for_locations);
            for (JsonObject joc : jo.get_array("check_for_locations_area")) {
                cata::flat_set<overmap_location_id> type;
                tripoint_rel_omt from;
                tripoint_rel_omt to;
                mandatory(joc, false, "type", type);
                mandatory(joc, false, "from", from);
                mandatory(joc, false, "to", to);
                if (from.x() > to.x()) { std::swap(from.x(), to.x()); }
                if (from.y() > to.y()) { std::swap(from.y(), to.y()); }
                if (from.z() > to.z()) { std::swap(from.z(), to.z()); }
                for (int x = from.x(); x <= to.x(); x++) {
                    for (int y = from.y(); y <= to.y(); y++) {
                        for (int z = from.z(); z <= to.z(); z++) {
                            overmap_special_locations loc;
                            loc.p = tripoint_rel_omt(x, y, z);
                            loc.locations = type;
                            mutable_data->check_for_locations.push_back(loc);
                        }
                    }
                }
            }
            optional(jo, was_loaded, "shared", mutable_data->shared_dist);
            mandatory(jo, was_loaded, "joins", mutable_data->joins_vec);
            mandatory(jo, was_loaded, "overmaps", mutable_data->overmaps);
            mandatory(jo, was_loaded, "root", mutable_data->root);
            mandatory(jo, was_loaded, "phases", mutable_data->phases);

            data_ = std::move(mutable_data);
            break;
        }
        default:
            jo.throw_error(
                string_format("subtype %s not implemented", io::enum_to_string(subtype_)));
    }

    if (jo.has_array("place_nested")) {
        nested_.clear();
        JsonArray jar = jo.get_array("place_nested");
        while (jar.has_more()) {
            JsonObject joc = jar.next_object();
            std::pair<tripoint_rel_omt, overmap_special_id> nested;
            mandatory(joc, false, "point", nested.first);
            mandatory(joc, false, "special", nested.second);
            nested_.insert(nested);
        }
    }

    if (is_special) {
        mandatory(jo, was_loaded, "occurrences", constraints_.occurrences);

        assign(jo, "city_sizes", constraints_.city_size, strict);
        assign(jo, "city_distance", constraints_.city_distance, strict);
        if (jo.has_member("overmap_origin")) {
            constraints_.overmap_origin = load_overmap_origin_range(
                jo.get_member("overmap_origin"));
        } else if (!was_loaded) {
            constraints_.overmap_origin.reset();
        }
    }

    assign(jo, "spawns", monster_spawns_, strict);

    assign(jo, "rotate", rotatable_, strict);
    assign(jo, "flags", flags_, strict);

    if (jo.has_object("absolute_spawn_loc")) {
        const auto& obj = jo.get_object("absolute_spawn_loc");
        optional(obj, was_loaded, "do_absolute_spawn_loc", use_absolute_spawn_loc_, true);
        if (obj.has_member("x")) {
            absolute_spawn_loc_ = point_abs_om(obj.get_int("x"), obj.get_int("y"));
        }
    }

    if (has_flag("ENDGAME")) {
        use_absolute_spawn_loc_ = true;
        absolute_spawn_loc_ = point_abs_om(0, 0);
    }

    if (jo.has_array("dimensions")) {
        dimensions_.clear();
        for (const std::string& dim : jo.get_array("dimensions")) { dimensions_.push_back(dim); }
    }

    // Another hack
    if (!is_special) { flags_.insert("ELECTRIC_GRID"); }
}

void overmap_special::finalize() {
    const_cast<overmap_special_data&>(*data_)
        .finalize("overmap special " + id.str(), default_locations_);

    for (auto& elem : connections) { elem.finalize(); }
    std::string context = string_format("overmap_special %s", id.str());
    for (oter_str_id& t : all_terrains()) {
        std::string mapgen_id = t->get_mapgen_id();
        mapgen_params_.check_and_merge(get_map_special_params(mapgen_id), context);
    }
}

void overmap_special::check() const {
    data_->check(string_format("overmap special %s", id.str()));

    for (const auto& elem : connections) {
        const oter_str_id& ter = get_terrain_at(elem.p);
        if (!ter.is_null()) {
            debugmsg("In overmap special \"%s\", connection at %s overwrites terrain.", id,
                     elem.p.to_string());
        }
        if (!elem.connection.is_valid()) {
            debugmsg("In overmap special \"%s\", connection at %s has invalid id \"%s\".", id,
                     elem.p.to_string(), elem.connection);
        }

        if (elem.from) {
            // The only supported directions are north/east/south/west
            // as those are the four directions that overmap connections
            // can be made in. If the direction we figured out wasn't
            // one of those, warn the user/developer.
            const direction calculated_direction = direction_from(*elem.from, elem.p);
            switch (calculated_direction) {
                case direction::NORTH:
                case direction::EAST:
                case direction::SOUTH:
                case direction::WEST:
                    continue;
                default:
                    debugmsg(
                        "In overmap special \"%s\", connection %s is not directly north, east, south or west of the defined \"from\" %s.",
                        id, elem.p.to_string(), elem.from->to_string());
                    break;
            }
        }
    }

    // Make sure nested specials doesn't loop back to parents
    std::function<std::optional<
        overmap_special_id>(const overmap_special_id, std::unordered_set<overmap_special_id>)>
        check_recursion =
            [&check_recursion](
                const overmap_special_id special, std::unordered_set<overmap_special_id> parents)
        -> std::optional<overmap_special_id> {
        for (const auto& nested : special->get_nested_specials()) {
            if (parents.contains(nested.second)) {
                return nested.second;
            } else {
                std::unordered_set<overmap_special_id> copy = parents;
                copy.insert(nested.second);
                std::optional<overmap_special_id> recures = check_recursion(nested.second, copy);
                if (recures) { return *recures; }
            }
        }
        return std::nullopt;
    };
    std::unordered_set<overmap_special_id> parents{id};
    std::optional<overmap_special_id> recurse = check_recursion(id, parents);
    if (recurse) {
        debugmsg("In overmap special \"%s\", nested special \"%s\" places itself recursively.", id,
                 *recurse);
    }
}

// *** BEGIN overmap FUNCTIONS ***
overmap::overmap(const point_abs_om& p, const dimension_id& dim_id): loc(p), dimension_id_(dim_id) {
    // Try to use current_region_type if set, otherwise fall back to DEFAULT_REGION option
    std::string rsettings_id = get_overmapbuffer(dimension_id_).current_region_type;

    // If current_region_type is empty or "default", use the DEFAULT_REGION option
    if (rsettings_id.empty() || rsettings_id == "default") {
        rsettings_id = get_option<std::string>("DEFAULT_REGION");
    }

    // Look up the regional settings by ID
    t_regional_settings_map_citr rsit = region_settings_map.find(rsettings_id);

    if (rsit == region_settings_map.end()) {
        // Fallback to "default" if the specified region doesn't exist
        rsit = region_settings_map.find("default");
        if (rsit == region_settings_map.end()) {
            debugmsg("overmap %s: can't find region '%s' or 'default'", loc.to_string(),
                     rsettings_id.c_str());
            // Use first available region as last resort
            rsit = region_settings_map.begin();
        }
    }

    settings = &rsit->second;

    init_layers();
}

overmap::overmap(overmap&&) noexcept = default;
overmap::~overmap() = default;

namespace {

/// The words of a radio that exp-server placed. It sends the kind of message.
auto radio_text(const std::string& kind, const point_om_omt& p) -> std::string {
    if (kind == "archive") {
        return SNIPPET.expand(
            SNIPPET.random_from_category("radio_archive").value_or(translation()).translated());
    } else if (kind == "shelter") {
        return string_format(
            _("This is automated emergency shelter beacon %d%d."
              "  Supplies, amenities and shelter are stocked."),
            p.x(), p.y());
    } else if (kind == "camp") {
        return string_format(
            _("This is FEMA camp %d%d."
              "  Supplies are limited, please bring supplemental food, water, and bedding."
              "  This is FEMA camp %d%d.  A designated long-term emergency shelter."),
            p.x(), p.y(), p.x(), p.y());
    } else if (kind == "probe") {
        return _("If you can hear this message, the probe to 021XC is functioning correctly.");
    }
    return kind;
}

/// The ground of an overmap along the edge at `first`, and where its connections leave it.
auto border(const overmap& om, const point_om_omt& first, const point& step) -> nlohmann::json {
    auto edge = nlohmann::json::array();
    for (const auto i : std::views::iota(0, OMAPX)) {
        const auto& id = om.ter(tripoint_om_omt(first + step * i, 0)).id().str();
        if (edge.empty() || edge.back()[0] != nlohmann::json(id)) { edge.push_back({id, 0}); }
        edge.back()[1] = edge.back()[1].get<int>() + 1;
    }
    auto exits = nlohmann::json::object();
    for (const auto& [connection, places] : om.connections_out) {
        for (const auto& p : places) { exits[connection.str()].push_back({p.x(), p.y(), p.z()}); }
    }
    return {{"edge", std::move(edge)}, {"connections_out", std::move(exits)}};
}

/// The folders of the mods in load order.
auto content_of(const std::vector<mod_id>& mods) -> nlohmann::json {
    auto content = nlohmann::json::array();
    for (const auto& mod : mods) {
        if (!mod.is_valid()) { continue; }
        // The server may run in another folder.
        const auto path = std::filesystem::absolute(mod->path).generic_string();
        content.push_back({{"id", mod.str()}, {"path", path}});
    }
    return content;
}
} // namespace

auto check_overmap_generation(const std::vector<mod_id>& mods) -> void {
    // Tools that only read the data, such as --check-mods, run without the server.
    if (test_mode && calculation::configured_server().port == 0) { return; }
    const auto answer = calculation::ask("overmap.check/1", {{"content", content_of(mods)}});
    auto refused = std::vector<std::string>{};
    if (!answer) {
        refused.push_back(answer.error());
    } else {
        for (const auto& reason : answer->at("skipped")) {
            debugmsg("Overmaps come without a part of the data: %s", reason.get<std::string>());
        }
        refused = answer->at("refused").get<std::vector<std::string>>();
    }
    if (!refused.empty()) {
        throw std::runtime_error("The world cannot have overmaps: " + join(refused, "\n"));
    }
}

auto overmap::populate(const dimension_id& dim_id) -> void {
    // The names of cities and the words of radios. The rest comes from exp-server.
    const auto scope = rng_scope(rng_seed({
        .seed = g->get_seed(),
        .attempt = g->get_map_rerolls(),
        .dimension = dim_id.str(),
        .pos = tripoint(loc.raw(), 0),
    }));
    try {
        open(dim_id);
    } catch (const std::exception& err) {
        load_failed = true;
        debugmsg("overmap %s failed to load: %s", loc.to_string(), err.what());
    }
}

void overmap::generate(const dimension_id& dim_id) {
    if (g->gametype() == special_game_type::DEFENSE) { return; }
    // Bounded pocket dimensions place their own specials.
    if (const dimension_info* dim = g->get_current_dimension_info()) {
        if (dim->pocket_info.has_value()
            || (dim->world_type.is_valid() && !dim->world_type.obj().generate_overmap)) {
            return;
        }
    }

    auto& buffer = get_overmapbuffer(dim_id);
    auto neighbors = nlohmann::json::object();
    const auto add_neighbor =
        [&](const char* side, const point& offset, const point_om_omt& first, const point& step) {
            if (const auto* const om = buffer.get_existing(loc + offset)) {
                neighbors[side] = border(*om, first, step);
            }
        };
    add_neighbor("north", point_north, {0, OMAPY - 1}, point_east);
    add_neighbor("south", point_south, {0, 0}, point_east);
    add_neighbor("west", point_west, {OMAPX - 1, 0}, point_south);
    add_neighbor("east", point_east, {0, 0}, point_south);
    // Without an answer the game stops, so an overmap without its contents never reaches a save.
    // Several threads can make overmaps. If another one placed a unique special of this answer in
    // the meantime, exp-server makes this overmap again and knows that special.
    static auto unique_specials_lock = std::mutex{};
    auto is_done = false;
    while (!is_done) {
        auto known = [&] {
            const auto guard = std::lock_guard(unique_specials_lock);
            return buffer.unique_specials();
        }();
        calculation::demand(
            "overmap.generate/1",
            {{"content", content_of(world_generator->active_world->info->active_mod_order)},
             {"region", settings->id},
             {"options",
              {{"city_size", get_option<int>("CITY_SIZE")},
               {"city_spacing", get_option<int>("CITY_SPACING")},
               {"specials_density", get_option<float>("SPECIALS_DENSITY")},
               {"specials_spacing", get_option<int>("SPECIALS_SPACING")},
               {"wander_spawns", get_option<bool>("WANDER_SPAWNS")},
               {"circle_distances", trigdist}}},
             {"seed", g->get_seed()},
             {"attempt", g->get_map_rerolls()},
             {"dimension", dim_id.str()},
             {"position", {loc.x(), loc.y()}},
             {"neighbors", neighbors},
             {"unique_specials", std::move(known)}},
            [&](const nlohmann::json& answer) {
                {
                    const auto names = answer.at("unique_specials").get<std::vector<std::string>>();
                    const auto placed = std::vector<overmap_special_id>(names.begin(), names.end());
                    const auto guard = std::lock_guard(unique_specials_lock);
                    if (std::ranges::any_of(placed, [&](const auto& id) {
                            return buffer.contains_unique_special(id);
                        })) {
                        return;
                    }
                    for (const auto& id : placed) { buffer.add_unique_special(id); }
                }
                is_done = true;
                auto save = std::istringstream(answer.dump());
                unserialize(save, "overmap.generate/1");
                for (auto& city : cities) { city.name = Name::get(nameIsTownName); }
                for (auto& radio : radios) {
                    radio.message = radio_text(radio.message, project_to<coords::omt>(radio.pos));
                }
                for (const auto& fault : answer.at("faults")) {
                    debugmsg("%s", fault.get<std::string>());
                }
            });
    }
}

auto overmap::get_default_terrain(int z) const -> oter_id {
    if (z == 0) {
        return settings->default_oter.id();
    } else {
        // // TODO: Get rid of the hard-coded ids.
        static const oter_str_id open_air("open_air");
        static const oter_str_id empty_rock("empty_rock");

        return z > 0 ? open_air.id() : empty_rock.id();
    }
}

void overmap::init_layers() {
    for (int k = 0; k < OVERMAP_LAYERS; ++k) {
        const oter_id tid = get_default_terrain(k - OVERMAP_DEPTH);

        for (int i = 0; i < OMAPX; ++i) {
            for (int j = 0; j < OMAPY; ++j) {
                layer[k].terrain[i][j] = tid;
                layer[k].visible[i][j] = false;
                layer[k].explored[i][j] = false;
                layer[k].path[i][j] = false;
            }
        }
    }
}

void overmap::ter_set(const tripoint_om_omt& p, const oter_id& id) {
    if (!inbounds(p)) {
        /// TODO: Add a debug message reporting this, but currently there are way too many place
        /// that would trigger it.
        return;
    }

    layer[p.z() + OVERMAP_DEPTH].terrain[p.x()][p.y()] = id;
}

auto overmap::ter(const tripoint_om_omt& p) const -> const oter_id& {
    if (!inbounds(p)) {
        /// TODO: Add a debug message reporting this, but currently there are way too many place
        /// that would trigger it.
        return ot_null;
    }

    return layer[p.z() + OVERMAP_DEPTH].terrain[p.x()][p.y()];
}

auto overmap::join_used_at(const om_pos_dir& p) -> std::string* {
    auto it = joins_used.find(p);
    if (it == joins_used.end()) { return nullptr; }
    return &it->second;
}

auto overmap::mapgen_args(const tripoint_om_omt& p) -> std::optional<mapgen_arguments>* {
    auto it = mapgen_args_index.find(p);
    if (it == mapgen_args_index.end()) { return nullptr; }
    return &mapgen_arg_storage[it->second];
}

auto overmap::get_mapgen_args_slot(const tripoint_om_omt& p) -> overmap::mapgen_args_slot {
    auto it = mapgen_args_index.find(p);
    if (it == mapgen_args_index.end()) { return {}; }
    const int idx = it->second;
    return {&mapgen_arg_storage[idx], &mapgen_args_init_flags_[idx]};
}

void overmap::sync_mapgen_args_init_flags() {
    mapgen_args_init_flags_.assign(mapgen_arg_storage.size(), 0);
    for (size_t i = 0; i < mapgen_arg_storage.size(); ++i) {
        if (mapgen_arg_storage[i].has_value()) { mapgen_args_init_flags_[i] = 1; }
    }
}

auto overmap::seen(const tripoint_om_omt& p) -> bool& {
    if (!inbounds(p)) {
        nullbool = false;
        return nullbool;
    }
    return layer[p.z() + OVERMAP_DEPTH].visible[p.x()][p.y()];
}

auto overmap::seen(const tripoint_om_omt& p) const -> bool {
    if (!inbounds(p)) { return false; }
    return layer[p.z() + OVERMAP_DEPTH].visible[p.x()][p.y()];
}

auto overmap::explored(const tripoint_om_omt& p) -> bool& {
    if (!inbounds(p)) {
        nullbool = false;
        return nullbool;
    }
    return layer[p.z() + OVERMAP_DEPTH].explored[p.x()][p.y()];
}

auto overmap::is_explored(const tripoint_om_omt& p) const -> bool {
    if (!inbounds(p)) { return false; }
    return layer[p.z() + OVERMAP_DEPTH].explored[p.x()][p.y()];
}

auto overmap::path(const tripoint_om_omt& p) -> bool& {
    if (!inbounds(p)) {
        nullbool = false;
        return nullbool;
    }
    return layer[p.z() + OVERMAP_DEPTH].path[p.x()][p.y()];
}

auto overmap::is_path(const tripoint_om_omt& p) const -> bool {
    if (!inbounds(p)) { return false; }
    return layer[p.z() + OVERMAP_DEPTH].path[p.x()][p.y()];
}

auto overmap::mongroup_check(const mongroup& candidate) const -> bool {
    const auto matching_range = zg.equal_range(
        project_remain<coords::om>(candidate.abs_pos).remainder_tripoint);
    return std::find_if(matching_range.first, matching_range.second,
                        [candidate](const std::pair<tripoint_om_sm, mongroup>& match) {
                            // This is extra strict since we're using it to test serialization.
                            return candidate.type == match.second.type
                                && candidate.abs_pos == match.second.abs_pos
                                && candidate.radius == match.second.radius
                                && candidate.population == match.second.population
                                && candidate.target == match.second.target
                                && candidate.interest == match.second.interest
                                && candidate.dying == match.second.dying
                                && candidate.horde == match.second.horde
                                && candidate.diffuse == match.second.diffuse;
                        })
        != matching_range.second;
}

auto overmap::monster_check(const std::pair<tripoint_om_sm, monster>& candidate) const -> bool {
    const auto matching_range = monster_map->equal_range(candidate.first);
    return std::find_if(matching_range.first, matching_range.second,
                        [candidate](const std::pair<tripoint_om_sm, monster>& match) {
                            return candidate.second.bub_pos() == match.second.bub_pos()
                                && candidate.second.type == match.second.type;
                        })
        != matching_range.second;
}

void overmap::insert_npc(const shared_ptr_fast<npc>& who) {
    npcs.push_back(who);
    g->set_npcs_dirty();
}

auto overmap::erase_npc(const character_id& id) -> shared_ptr_fast<npc> {
    const auto iter = std::find_if(npcs.begin(), npcs.end(), [id](const shared_ptr_fast<npc>& n) {
        return n->getID() == id;
    });
    if (iter == npcs.end()) { return nullptr; }
    auto ptr = *iter;
    npcs.erase(iter);
    g->set_npcs_dirty();
    return ptr;
}

auto overmap::get_npcs(const std::function<bool(const npc&)>& predicate) const
    -> std::vector<shared_ptr_fast<npc>> {
    std::vector<shared_ptr_fast<npc>> result;
    for (const auto& g : npcs) {
        if (predicate(*g)) { result.push_back(g); }
    }
    return result;
}

auto overmap::has_note(const tripoint_om_omt& p) const -> bool {
    if (p.z() < -OVERMAP_DEPTH || p.z() > OVERMAP_HEIGHT) { return false; }

    for (const om_note& i : layer[p.z() + OVERMAP_DEPTH].notes) {
        if (i.p == p.xy()) { return true; }
    }
    return false;
}

auto overmap::has_note_with_danger_radius(const tripoint_om_omt& p) const -> std::optional<int> {
    if (p.z() < -OVERMAP_DEPTH || p.z() > OVERMAP_HEIGHT) { return std::nullopt; }

    for (const om_note& i : layer[p.z() + OVERMAP_DEPTH].notes) {
        if (i.p == p.xy()) {
            if (i.dangerous) {
                return i.danger_radius;
            } else {
                break;
            }
        }
    }
    return std::nullopt;
}

auto overmap::is_marked_dangerous(const tripoint_om_omt& p) const -> bool {
    for (const om_note& i : layer[p.z() + OVERMAP_DEPTH].notes) {
        if (!i.dangerous) {
            continue;
        } else if (p.xy() == i.p) {
            return true;
        }
        const int radius = i.danger_radius;
        if (i.danger_radius == 0 && i.p != p.xy()) { continue; }
        for (int x = -radius; x <= radius; x++) {
            for (int y = -radius; y <= radius; y++) {
                const tripoint_om_omt rad_point = tripoint_om_omt(i.p, p.z()) + point(x, y);
                if (p.xy() == rad_point.xy()) { return true; }
            }
        }
    }
    return false;
}

auto overmap::all_notes(int z) const -> const std::vector<om_note>& {
    static const std::vector<om_note> fallback;

    if (z < -OVERMAP_DEPTH || z > OVERMAP_HEIGHT) { return fallback; }

    return layer[z + OVERMAP_DEPTH].notes;
}

auto overmap::note(const tripoint_om_omt& p) const -> const std::string& {
    static const std::string fallback{};

    const auto& notes = all_notes(p.z());
    const auto it = std::find_if(begin(notes), end(notes), [&](const om_note& n) {
        return n.p == p.xy();
    });

    return (it != std::end(notes)) ? it->text : fallback;
}

void overmap::add_note(const tripoint_om_omt& p, std::string message) {
    if (p.z() < -OVERMAP_DEPTH || p.z() > OVERMAP_HEIGHT) {
        debugmsg("Attempting to add not to overmap for blank layer %d", p.z());
        return;
    }

    auto& notes = layer[p.z() + OVERMAP_DEPTH].notes;
    const auto it = std::find_if(begin(notes), end(notes), [&](const om_note& n) {
        return n.p == p.xy();
    });

    if (it == std::end(notes)) {
        notes.emplace_back(om_note{std::move(message), p.xy()});
    } else if (!message.empty()) {
        it->text = std::move(message);
    } else {
        notes.erase(it);
    }
}

void overmap::mark_note_dangerous(const tripoint_om_omt& p, int radius, bool is_dangerous) {
    for (auto& i : layer[p.z() + OVERMAP_DEPTH].notes) {
        if (p.xy() == i.p) {
            i.dangerous = is_dangerous;
            i.danger_radius = radius;
            return;
        }
    }
}

void overmap::delete_note(const tripoint_om_omt& p) { add_note(p, std::string{}); }

auto overmap::find_notes(const int z, const std::string& text) -> std::vector<point_abs_omt> {
    std::vector<point_abs_omt> note_locations;
    map_layer& this_layer = layer[z + OVERMAP_DEPTH];
    for (const auto& note : this_layer.notes) {
        if (match_include_exclude(note.text, text)) {
            note_locations.push_back(project_combine(pos(), note.p));
        }
    }
    return note_locations;
}

auto overmap::has_extra(const tripoint_om_omt& p) const -> bool {
    if (p.z() < -OVERMAP_DEPTH || p.z() > OVERMAP_HEIGHT) { return false; }

    for (auto& i : layer[p.z() + OVERMAP_DEPTH].extras) {
        if (i.p == p.xy()) { return true; }
    }
    return false;
}

auto overmap::extra(const tripoint_om_omt& p) const -> const string_id<map_extra>& {
    static const string_id<map_extra> fallback{};

    if (p.z() < -OVERMAP_DEPTH || p.z() > OVERMAP_HEIGHT) { return fallback; }

    const auto& extras = layer[p.z() + OVERMAP_DEPTH].extras;
    const auto it = std::find_if(begin(extras), end(extras), [&](const om_map_extra& n) {
        return n.p == p.xy();
    });

    return (it != std::end(extras)) ? it->id : fallback;
}

void overmap::add_extra(const tripoint_om_omt& p, const string_id<map_extra>& id) {
    if (p.z() < -OVERMAP_DEPTH || p.z() > OVERMAP_HEIGHT) {
        debugmsg("Attempting to add not to overmap for blank layer %d", p.z());
        return;
    }

    auto& extras = layer[p.z() + OVERMAP_DEPTH].extras;
    const auto it = std::find_if(begin(extras), end(extras), [&](const om_map_extra& n) {
        return n.p == p.xy();
    });

    if (it == std::end(extras)) {
        extras.emplace_back(om_map_extra{id, p.xy()});
    } else if (!id.is_null()) {
        it->id = id;
    } else {
        extras.erase(it);
    }
}

void overmap::delete_extra(const tripoint_om_omt& p) {
    add_extra(p, string_id<map_extra>::NULL_ID());
}

auto overmap::find_extras(const int z, const std::string& text) -> std::vector<point_abs_omt> {
    std::vector<point_abs_omt> extra_locations;
    map_layer& this_layer = layer[z + OVERMAP_DEPTH];
    for (const auto& extra : this_layer.extras) {
        const std::string extra_text = extra.id.c_str();
        if (match_include_exclude(extra_text, text)) {
            extra_locations.push_back(project_combine(pos(), extra.p));
        }
    }
    return extra_locations;
}

auto overmap::inbounds(const tripoint_om_omt& p, int clearance) -> bool {
    static constexpr tripoint_om_omt overmap_boundary_min(0, 0, -OVERMAP_DEPTH);
    static constexpr tripoint_om_omt overmap_boundary_max(OMAPX, OMAPY, OVERMAP_HEIGHT + 1);

    static constexpr half_open_cuboid<tripoint_om_omt>
        overmap_boundaries(overmap_boundary_min, overmap_boundary_max);
    half_open_cuboid<tripoint_om_omt> stricter_boundaries = overmap_boundaries;
    stricter_boundaries.shrink(tripoint(clearance, clearance, 0));

    return stricter_boundaries.contains(p);
}

auto overmap::scent_at(const tripoint_abs_omt& loc) const -> const scent_trace& {
    static const scent_trace null_scent;
    const auto& scent_found = scents.find(loc);
    if (scent_found != scents.end()) { return scent_found->second; }
    return null_scent;
}

void overmap::set_scent(const tripoint_abs_omt& loc, const scent_trace& new_scent) {
    // TODO: increase strength of scent trace when applied repeatedly in a short timespan.
    scents[loc] = new_scent;
}

static void elevate_bridges(
    overmap& om, const std::vector<point_om_omt>& bridge_points,
    const std::string& bridge_overpass_id, const std::string& bridge_under_id,
    const std::string& bridgehead_ground_id, const std::string& bridgehead_ramp_id,
    const std::string& bridge_center_id, const std::string& bridge_flat_ew_id,
    const std::string& bridge_flat_ns_id) {
    // Check bridgeheads and 1-tile-long bridges
    std::vector<std::pair<point_om_omt, om_direction::type>> bridgehead_points;
    std::set<point_om_omt> flatten_points;
    std::pair<point_om_omt, om_direction::type> center_point;
    int spot = 0;
    const int len = std::size(bridge_points);
    for (const point_om_omt& bp : bridge_points) {
        tripoint_om_omt bp_om(bp, 0);

        const oter_id& ot_here = om.ter(bp_om);
        const std::string& type_here = ot_here->get_type_id().str();
        const om_direction::type dir = oter_get_rotation_dir(ot_here);
        if (dir == om_direction::type::invalid) {
            // Shouldn't happen
            debugmsg("Potential bridgehead %s at %s has invalid rotation.", ot_here.id(),
                     bp_om.to_string());
            continue;
        }
        point vec = om_direction::displace(dir);
        const bool is_bridge_fwd = is_ot_match(type_here, om.ter(bp_om + vec), ot_match_type::type);
        const bool is_bridge_bck = is_ot_match(type_here, om.ter(bp_om - vec), ot_match_type::type);

        if (is_bridge_fwd ^ is_bridge_bck) {
            om_direction::type ramp_facing = is_bridge_fwd ? om_direction::opposite(dir) : dir;
            bridgehead_points.emplace_back(bp, ramp_facing);
        } else if (!is_bridge_fwd && !is_bridge_bck) {
            flatten_points.emplace(bp);
        } else if ((len / 2 == spot)) {
            center_point = {bp, dir};
        }
        spot++;
    }
    // Flatten 1-tile-long bridges
    for (const point_om_omt& bp : flatten_points) {
        tripoint_om_omt p(bp, 0);
        om_direction::type rot = oter_get_rotation_dir(om.ter(p));
        if (rot == om_direction::type::east || rot == om_direction::type::west) {
            om.ter_set(p, oter_id(bridge_flat_ew_id));
        } else {
            om.ter_set(p, oter_id(bridge_flat_ns_id));
        }
    }
    // Put bridge points
    for (const point_om_omt& bp : bridge_points) {
        if (flatten_points.contains(bp)) { continue; }
        tripoint_om_omt p(bp, 0);
        const std::string& rot_sfx = oter_get_rotation_string(om.ter(p));
        om.ter_set(p + tripoint_above, oter_id(bridge_overpass_id + rot_sfx));
        om.ter_set(p, oter_id(bridge_under_id + rot_sfx));
    }
    // Put bridgeheads
    for (const std::pair<point_om_omt, om_direction::type>& bhp : bridgehead_points) {
        tripoint_om_omt p(bhp.first, 0);
        const std::string& dir_suffix = om_direction::all_suffixes[static_cast<int>(bhp.second)];
        om.ter_set(p, oter_id(bridgehead_ground_id + dir_suffix));
        om.ter_set(p + tripoint_above, oter_id(bridgehead_ramp_id + dir_suffix));
    }
    if (!bridge_center_id.empty()) {
        tripoint_om_omt p(center_point.first, 0);
        om.ter_set(p, oter_id(bridge_center_id
                              + om_direction::all_suffixes[static_cast<int>(center_point.second)]));
    }
}

auto overmap::find_terrain(const std::string& term, int zlevel) -> std::vector<point_abs_omt> {
    std::vector<point_abs_omt> found;
    for (int x = 0; x < OMAPX; x++) {
        for (int y = 0; y < OMAPY; y++) {
            tripoint_om_omt p(x, y, zlevel);
            if (seen(p) && lcmatch(ter(p)->get_name(), term)) {
                found.push_back(project_combine(pos(), p.xy()));
            }
        }
    }
    return found;
}

auto overmap::get_nearest_city(const tripoint_om_omt& p) const -> const city& {
    int distance = 999;
    const city* res = nullptr;
    for (const auto& elem : cities) {
        const int dist = elem.get_distance_from(p);
        if (dist < distance) {
            distance = dist;
            res = &elem;
        }
    }
    if (res != nullptr) { return *res; }
    static city invalid_city;
    return invalid_city;
}

auto overmap::find_random_omt(const std::pair<std::string, ot_match_type>& target) const
    -> tripoint_om_omt {
    std::vector<tripoint_om_omt> valid;
    for (int i = 0; i < OMAPX; i++) {
        for (int j = 0; j < OMAPY; j++) {
            for (int k = -OVERMAP_DEPTH; k <= OVERMAP_HEIGHT; k++) {
                tripoint_om_omt p(i, j, k);
                if (is_ot_match(target.first, ter(p), target.second)) { valid.push_back(p); }
            }
        }
    }
    return random_entry(valid, tripoint_om_omt(tripoint_min));
}

void overmap::process_mongroups() {
    for (auto it = zg.begin(); it != zg.end();) {
        mongroup& mg = it->second;
        if (mg.dying
            && (turn_offload::socket_path.empty()
                || !turn_offload::decay_group(mg.population, mg.radius))) {
            mg.population = (mg.population * 4) / 5;
            mg.radius = (mg.radius * 9) / 10;
        }
        if (mg.empty()) {
            zg.erase(it++);
        } else {
            ++it;
        }
    }
}

void overmap::clear_mon_groups() { zg.clear(); }

void overmap::clear_overmap_special_placements() { overmap_special_placements.clear(); }
void overmap::clear_cities() { cities.clear(); }
void overmap::clear_connections_out() { connections_out.clear(); }

static std::map<std::string, std::string> oter_id_migrations;

void overmap::load_oter_id_migration(const JsonObject& jo) {
    const bool old_directions = jo.get_bool("old_directions", false);
    const bool new_directions = jo.get_bool("new_directions", false);

    for (const JsonMember& kv : jo.get_object("oter_ids")) {
        if (old_directions) {
            for (const std::string& suffix : om_direction::all_suffixes) {
                oter_id_migrations.emplace(
                    kv.name() + suffix,
                    new_directions ? kv.get_string() + suffix : kv.get_string());
            }
        } else {
            oter_id_migrations.emplace(kv.name(), kv.get_string());
        }
    }
}

void overmap::reset_oter_id_migrations() { oter_id_migrations.clear(); }

auto overmap::is_oter_id_obsolete(const std::string& oterid) -> bool {
    return oter_id_migrations.contains(oterid);
}

void overmap::migrate_oter_ids(const std::unordered_map<tripoint_om_omt, std::string>& points) {
    for (const auto& [pos, old_id] : points) {
        const oter_str_id new_id = oter_str_id(oter_id_migrations.at(old_id));
        const tripoint_abs_sm pos_abs = project_to<coords::sm>(project_combine(this->pos(), pos));

        if (new_id.is_valid()) {
            DebugLog(DL::Warn, DC::Map)
                << "migrated oter_id '" << old_id << "' at " << pos_abs << " to '" << new_id.str()
                << "'";

            ter_set(pos, new_id);
        } else {
            debugmsg("oter_id migration defined from '%s' to invalid ter_id '%s'", old_id,
                     new_id.str());
        }
    }
}

void overmap::place_special_forced(
    const overmap_special_id& special_id, const tripoint_om_omt& p, om_direction::type dir) {
    static city invalid_city;
    place_special(*special_id, p, dir, invalid_city, false, true);
}

void mongroup::wander(const overmap& om) {
    const city* target_city = nullptr;
    int target_distance = 0;
    const auto local_pos = project_remain<coords::om>(abs_pos).remainder_tripoint;

    if (horde_behaviour == "city") {
        // Find a nearby city to return to..
        for (const city& check_city : om.cities) {
            // Check if this is the nearest city so far.
            int distance = rl_dist(project_to<coords::sm>(check_city.pos), local_pos.xy());
            if (!target_city || distance < target_distance) {
                target_distance = distance;
                target_city = &check_city;
            }
        }
    }

    if (target_city) {
        // TODO: somehow use the same algorithm that distributes zombie
        // density at world gen to spread the hordes over the actual
        // city, rather than the center city tile
        const auto city_sm = project_to<coords::sm>(target_city->pos);
        const auto local_target = tripoint_om_sm(
            city_sm.x() + rng(-target_city->size * 2, target_city->size * 2),
            city_sm.y() + rng(-target_city->size * 2, target_city->size * 2), local_pos.z());
        target = project_combine(om.pos(), local_target);
        interest = 100;
    } else {
        const auto local_target = tripoint_om_sm(
            local_pos.x() + rng(-10, 10), local_pos.y() + rng(-10, 10), local_pos.z());
        target = project_combine(om.pos(), local_target);
        interest = 30;
    }
}

void overmap::move_hordes() {
    // Prevent hordes to be moved twice by putting them in here after moving.
    decltype(zg) tmpzg;
    // MOVE ZOMBIE GROUPS
    for (auto it = zg.begin(); it != zg.end();) {
        mongroup& mg = it->second;
        if (!mg.horde || mg.horde_behaviour == "nemesis") {
            // Nemesis hordes have their own move logic.
            ++it;
            continue;
        }

        if (mg.horde_behaviour.empty()) { mg.horde_behaviour = one_in(2) ? "city" : "roam"; }

        // Gradually decrease interest.
        mg.dec_interest(1);

        if ((mg.abs_pos.xy() == mg.target.xy()) || mg.interest <= 15) {
            auto used_hook_target = false;

            if (auto* state = DynamicDataLoader::get_instance().lua.get()) {
                auto& lua = state->lua;
                auto game = lua.globals()["game"];
                auto behaviours_obj = game["horde_behaviours"].get<sol::object>();
                if (behaviours_obj.is<sol::table>()) {
                    auto behaviours = behaviours_obj.as<sol::table>();
                    const auto fn_obj =
                        behaviours.get_or<sol::object>(mg.horde_behaviour, sol::lua_nil);
                    if (fn_obj.is<sol::protected_function>() || fn_obj.is<sol::function>()) {
                        auto func = fn_obj.as<sol::protected_function>();
                        auto params = lua.create_table();
                        auto results = lua.create_table();
                        params["results"] = results;
                        params["group"] = &mg;
                        params["pos_abs_sm"] = mg.abs_pos;
                        params["target_abs_sm"] = mg.target;
                        params["behaviour"] = mg.horde_behaviour;

                        auto res = func(params);
                        check_func_result(res);

                        const auto hook_target = results.get<sol::optional<tripoint_abs_sm>>(
                            "target");
                        const auto hook_interest = results.get<sol::optional<int>>("interest");
                        if (hook_target.has_value()) {
                            mg.set_target(*hook_target);
                            used_hook_target = true;
                        }
                        if (hook_interest.has_value()) { mg.set_interest(*hook_interest); }
                    }
                }
            }

            if (!used_hook_target) { mg.wander(*this); }
        }

        // Decrease movement chance according to the terrain we're currently on.
        auto local_pos = project_remain<coords::om>(mg.abs_pos).remainder_tripoint;
        const oter_id& walked_into = ter(project_to<coords::omt>(local_pos));
        int movement_chance = 1;
        if (walked_into == ot_forest || walked_into == ot_forest_water) {
            movement_chance = 3;
        } else if (walked_into == ot_forest_thick) {
            movement_chance = 6;
        } else if (walked_into == ot_river_center) {
            movement_chance = 10;
        }

        // If the average horde speed is 50% that of normal, then the chance to
        // move should be 1/2 what it would be if the speed was 100%.
        // Since the max speed for a horde is one map space per 2.5 minutes,
        // choose that to be the speed of the fastest horde monster, which is
        // roughly 200 at the time of writing. So a horde with average speed
        // 200 or over will move at max speed, and slower hordes will move less
        // frequently. The average horde speed for regular Z's is around 100,
        // or one space per 5 minutes.
        if (one_in(movement_chance) && rng(0, 100) < mg.interest && rng(0, 200) < mg.avg_speed()) {
            if (mg.abs_pos.x() > mg.target.x()) { mg.abs_pos.x()--; }
            if (mg.abs_pos.x() < mg.target.x()) { mg.abs_pos.x()++; }
            if (mg.abs_pos.y() > mg.target.y()) { mg.abs_pos.y()--; }
            if (mg.abs_pos.y() < mg.target.y()) { mg.abs_pos.y()++; }

            // Erase the group at it's old location, add the group with the new location
            const auto new_local_pos = project_remain<coords::om>(mg.abs_pos).remainder_tripoint;
            tmpzg.insert(std::pair<tripoint_om_sm, mongroup>(new_local_pos, mg));
            zg.erase(it++);
        } else {
            ++it;
        }
    }
    // and now back into the monster group map.
    zg.insert(tmpzg.begin(), tmpzg.end());

    if (get_option<bool>("WANDER_SPAWNS")) {

        // Re-absorb zombies into hordes.
        // Scan over monsters outside the player's view and place them back into hordes.
        auto monster_map_it = monster_map->begin();
        while (monster_map_it != monster_map->end()) {
            const auto& p = monster_map_it->first;
            auto& this_monster = monster_map_it->second;

            // Only zombies on z-level 0 may join hordes.
            if (p.z() != 0) {
                monster_map_it++;
                continue;
            }

            // Check if the monster is a zombie.
            auto& type = *(this_monster.type);
            if (!type.species.contains(ZOMBIE) ||         // Only add zombies to hordes.
                type.id == mtype_id("mon_jabberwock") ||  // Jabberwockies are an exception.
                this_monster.get_speed() <= 30 ||         // So are very slow zombies, like crawling
                                                          // zombies.
                this_monster.has_flag(MF_IMMOBILE) ||     // Also exempt anything stationary.
                this_monster.has_flag(MF_STATIONARY) ||   // Also exempt anything stationary.
                this_monster.has_effect(effect_pet) ||    // "Zombie pet" zlaves are, too.
                !this_monster.will_join_horde(INT_MAX) || // So are zombies who won't join a horde
                                                          // of any size.
                this_monster.mission_id != -1 // We mustn't delete monsters that are related to
                                              // missions.
            ) {
                // Don't delete the monster, just increment the iterator.
                monster_map_it++;
                continue;
            }

            // Scan for compatible hordes in this area, selecting the largest.
            mongroup* add_to_group = nullptr;
            auto group_bucket = zg.equal_range(p);
            std::vector<monster>::size_type add_to_horde_size = 0;
            std::for_each(
                group_bucket.first, group_bucket.second,
                [&](std::pair<const tripoint_om_sm, mongroup>& horde_entry) {
                    mongroup& horde = horde_entry.second;

                    // We only absorb zombies into GROUP_ZOMBIE hordes
                    if (horde.horde && !horde.monsters.empty() && horde.type == GROUP_ZOMBIE
                        && horde.monsters.size() > add_to_horde_size) {
                        add_to_group = &horde;
                        add_to_horde_size = horde.monsters.size();
                    }
                });

            // Check again if the zombie will join the largest horde, now that we know the accurate
            // size.
            if (this_monster.will_join_horde(add_to_horde_size)) {
                // If there is no horde to add the monster to, create one.
                if (add_to_group == nullptr) {
                    mongroup m(GROUP_ZOMBIE, project_combine(pos(), p), 1, 0);
                    m.horde = true;
                    m.monsters.push_back(this_monster);
                    m.interest = 0; // Ensures that we will select a new target.
                    add_mon_group(m);
                } else {
                    add_to_group->monsters.push_back(this_monster);
                }
            } else { // Bad luck--the zombie would have joined a larger horde, but not this one.
                     // Skip.
                // Don't delete the monster, just increment the iterator.
                monster_map_it++;
                continue;
            }

            // Delete the monster, continue iterating.
            monster_map_it = monster_map->erase(monster_map_it);
        }
    }
}

void overmap::move_nemesis() {
    // Prevent hordes to be moved twice by putting them in here after moving.
    decltype(zg) tmpzg;
    for (std::multimap<tripoint_om_sm, mongroup>::iterator it = zg.begin(); it != zg.end();) {
        mongroup& mg = it->second;
        if (!mg.horde || mg.horde_behaviour != "nemesis") {
            ++it;
            continue;
        }

        // Decrease movement chance according to the terrain we're currently on.
        auto local_pos = project_remain<coords::om>(mg.abs_pos).remainder_tripoint;
        const oter_id& walked_into = ter(project_to<coords::omt>(local_pos));
        int movement_chance = 1;
        if (walked_into == ot_forest || walked_into == ot_forest_water) {
            movement_chance = 3;
        } else if (walked_into == ot_forest_thick) {
            movement_chance = 6;
        } else if (walked_into == ot_river_center) {
            movement_chance = 10;
        }

        if (one_in(movement_chance) && rng(0, 200) < mg.avg_speed()) {
            if (mg.abs_pos.x() > mg.nemesis_target.x()) { mg.abs_pos.x()--; }
            if (mg.abs_pos.x() < mg.nemesis_target.x()) { mg.abs_pos.x()++; }
            if (mg.abs_pos.y() > mg.nemesis_target.y()) { mg.abs_pos.y()--; }
            if (mg.abs_pos.y() < mg.nemesis_target.y()) { mg.abs_pos.y()++; }

            if (project_to<coords::om>(mg.abs_pos) == project_to<coords::om>(mg.nemesis_target)) {
                point_abs_om omp;
                tripoint_om_sm local_sm;
                std::tie(omp, local_sm) = project_remain<coords::om>(mg.abs_pos);

                local_pos.y() = local_sm.y();
                local_pos.x() = local_sm.x();

                // Erase the group at its old location, add the group with the new location
                tmpzg.insert(std::pair<tripoint_om_sm, mongroup>(local_pos, mg));
                zg.erase(it++);
                break;
            }
        } else {
            break;
        }
        break;
    }
    // and now back into the monster group map.
    zg.insert(tmpzg.begin(), tmpzg.end());
}

auto overmap::remove_nemesis() -> bool {
    for (std::multimap<tripoint_om_sm, mongroup>::iterator it = zg.begin(); it != zg.end();) {
        mongroup& mg = it->second;
        if (mg.horde_behaviour == "nemesis") {
            zg.erase(it++);
            return true;
        }
        ++it;
    }
    return false;
}

/**
 * @param p location of signal relative to this overmap origin
 * @param sig_power - power of signal or max distance for reaction of zombies
 */
void overmap::signal_hordes(const tripoint_abs_sm& p, const int sig_power) {
    for (auto& elem : zg) {
        mongroup& mg = elem.second;
        if (!mg.horde) { continue; }
        if (mg.horde_behaviour == "nemesis") {
            // Nemesis hordes are signaled to the player by their own function.
            continue;
        }
        const int dist = rl_dist(p, mg.abs_pos);
        if (sig_power < dist) { continue; }
        // TODO: base this in monster attributes, foremost GOODHEARING.
        const int inter_per_sig_power = 15; // Interest per signal value
        const int min_initial_inter = 30;   // Min initial interest for horde
        const int calculated_inter = (sig_power + 1 - dist) * inter_per_sig_power; // Calculated
                                                                                   // interest
        const int roll = rng(0, mg.interest);
        // Minimum capped calculated interest. Used to give horde enough interest to really
        // investigate the target at start.
        const int min_capped_inter = std::max(min_initial_inter, calculated_inter);
        if (roll < min_capped_inter) { // Rolling if horde interested in new signal
            // TODO: Z-coordinate for mongroup targets
            const int targ_dist = rl_dist(p, mg.target);
            // TODO: Base this on targ_dist:dist ratio.
            if (targ_dist < 5) { // If signal source already pursued by horde
                auto new_target = midpoint(mg.target, p);
                mg.set_target(new_target);
                const int min_inc_inter = 3; // Min interest increase to already targeted source
                const int inc_roll = rng(min_inc_inter, calculated_inter);
                mg.inc_interest(inc_roll);
                add_msg(m_debug, "horde inc interest %d dist %d", inc_roll, dist);
            } else { // New signal source
                mg.set_target(p);
                mg.set_interest(min_capped_inter);
                add_msg(m_debug, "horde set interest %d dist %d", min_capped_inter, dist);
            }
        }
    }
}

void overmap::signal_nemesis(const tripoint_abs_sm& p_abs_sm) {
    for (std::pair<const tripoint_om_sm, mongroup>& elem : zg) {
        mongroup& mg = elem.second;

        if (mg.horde_behaviour == "nemesis") {
            // If the horde is a nemesis, we set its target directly on the player.
            mg.set_target(p_abs_sm);
            mg.set_nemesis_target(p_abs_sm);
        }
    }
}

auto overmap::lay_out_connection(
    const overmap_connection& connection, const point_om_omt& source, const point_om_omt& dest,
    int z, const bool must_be_unexplored) const -> pf::directed_path<point_om_omt> {
    const pf::two_node_scoring_fn<point_om_omt> estimate =
        [&](pf::directed_node<point_om_omt> cur,
            std::optional<pf::directed_node<point_om_omt>> prev) {
            const auto& id(ter(tripoint_om_omt(cur.pos, z)));

            const auto* subtype = connection.pick_subtype_for(id);

            if (!subtype) {
                return pf::node_score::rejected; // No option for this terrain.
            }

            const auto existing_connection = connection.has(id);

            // Only do this check if it needs to be unexplored and there isn't already a connection.
            if (must_be_unexplored && !existing_connection) {
                // If this must be unexplored, check if we've already got a submap generated.
                const auto existing_submap = is_omt_generated(tripoint_om_omt(cur.pos, z));

                // If there is an existing submap, this area has already been explored and this
                // isn't a valid placement.
                if (existing_submap) { return pf::node_score::rejected; }
            }

            if (existing_connection && id->is_rotatable() && cur.dir != om_direction::type::invalid
                && !om_direction::are_parallel(id->get_dir(), cur.dir)) {
                return pf::node_score::rejected; // Can't intersect.
            }

            if (prev && prev->dir != om_direction::type::invalid && prev->dir != cur.dir) {
                // Direction has changed.
                const auto& prev_id = ter(tripoint_om_omt(prev->pos, z));
                const auto* prev_subtype = connection.pick_subtype_for(prev_id);

                if (!prev_subtype || !prev_subtype->allows_turns()) {
                    return pf::node_score::rejected;
                }
            }

            if (prev && prev->dir == om_direction::type::invalid
                && cur.dir != om_direction::type::invalid) {
                // Non-linear connections starting near overmap border should always be
                // perpendicular to that border
                const auto& prev_id = ter(tripoint_om_omt(prev->pos, z));

                if (!connection.can_start_at(prev_id) && !inbounds(cur.pos, 1)
                    && inbounds(
                        prev->pos + om_direction::displace(om_direction::opposite(cur.dir), 1))) {
                    return pf::node_score::rejected;
                }
            }

            int score =
                subtype->is_orthogonal() ? manhattan_dist(dest, cur.pos) : trig_dist(dest, cur.pos);
            if (!existing_connection) {
                // Prefer existing connections
                score *= 5;
            }
            if (!inbounds(cur.pos, 1)) {
                // Roads running next to overmap edge often looks unnatural and weird, better avoid
                // them
                score *= 2;
            }

            return pf::node_score(subtype->basic_cost, score);
        };

    return pf::greedy_path(source, dest, point_om_omt(OMAPX, OMAPY), estimate);
}

auto overmap::build_connection(
    const overmap_connection& connection, const pf::directed_path<point_om_omt>& path, int z,
    const cube_direction initial_dir) -> bool {
    if (path.nodes.empty()) { return false; }

    om_direction::type prev_dir =
        om_direction::from_cube(initial_dir, "Up and down connections not yet supported");

    const auto start = path.nodes.front();
    const auto end = path.nodes.back();

    // Pick the subtype for each ground once per road, so that one road uses one subtype on the
    // same ground, and another road picks again.
    auto road_subtypes = std::unordered_map<oter_id, const overmap_connection::subtype*>{};

    for (const auto& node : path.nodes) {
        const auto pos = tripoint_om_omt(node.pos, z);
        const auto& ter_id = ter(pos);
        const auto new_dir = node.dir;
        const auto [picked, is_new] = road_subtypes.try_emplace(ter_id, nullptr);
        if (is_new) { picked->second = connection.pick_subtype_for(ter_id, rng_bits()); }
        const auto* subtype = picked->second;

        if (!subtype) {
            debugmsg("No suitable subtype of connection \"%s\" found for \"%s\".",
                     connection.id.c_str(), ter_id.id().c_str());
            return false;
        }

        if (subtype->terrain->is_linear()) {
            auto new_line = connection.has(ter_id) ? ter_id->get_line() : size_t{0};

            if (new_dir != om_direction::type::invalid) {
                new_line = om_lines::set_segment(new_line, new_dir);
            }

            if (prev_dir != om_direction::type::invalid) {
                new_line = om_lines::set_segment(new_line, om_direction::opposite(prev_dir));
            }

            for (const om_direction::type dir : om_direction::all) {
                const auto np = pos + om_direction::displace(dir);

                if (inbounds(np)) {
                    const auto& near_id = ter(np);

                    if (connection.has(near_id)) {
                        if (near_id->is_linear()) {
                            const auto near_line = near_id->get_line();

                            if (om_lines::is_straight(near_line)
                                || om_lines::has_segment(near_line, new_dir)) {
                                // Mutual connection.
                                const size_t new_near_line =
                                    om_lines::set_segment(near_line, om_direction::opposite(dir));
                                ter_set(np, near_id->get_type_id()->get_linear(new_near_line));
                                new_line = om_lines::set_segment(new_line, dir);
                            }
                        } else if (near_id->is_rotatable()
                                   && om_direction::are_parallel(dir, near_id->get_dir())) {
                            new_line = om_lines::set_segment(new_line, dir);
                        }
                    }
                } else if (pos.xy() == start.pos || pos.xy() == end.pos) {
                    // Only automatically connect to out of bounds locations if we're the start or
                    // end of this path.
                    new_line = om_lines::set_segment(new_line, dir);

                    // Add this connection point to our connections out.
                    auto& outs = connections_out[connection.id];
                    const auto existing_out =
                        std::find_if(outs.begin(), outs.end(), [pos](const tripoint_om_omt& c) {
                            return c == pos;
                        });
                    if (existing_out == outs.end()) { outs.emplace_back(pos); }
                }
            }

            if (new_line == om_lines::invalid) {
                debugmsg("Invalid path for connection \"%s\".", connection.id.c_str());
                return false;
            }

            ter_set(pos, subtype->terrain->get_linear(new_line));
        } else if (new_dir != om_direction::type::invalid) {
            ter_set(pos, subtype->terrain->get_rotated(new_dir));
        } else if (prev_dir != om_direction::type::invalid) {
            ter_set(pos, subtype->terrain->get_rotated(prev_dir));
        }

        prev_dir = new_dir;
    }

    // Elevate bridges here so each bridge get's it's own type
    // That way all bridges in an overmap (or more) are not just of one type
    if (z == 0 && connection.id.str() == "local_road") {
        std::vector<point_om_omt> bridge_points;
        std::string name;
        bool has_bridge = false;
        for (const auto& node : path.nodes) {
            const auto pos = tripoint_om_omt(node.pos, z);
            if (ter(pos)->has_flag(oter_flags::is_bridge)) {
                name = ter(pos)->get_type_id().str();
                bridge_points.emplace_back(pos.xy());
                has_bridge = true;
            }
        }
        if (!has_bridge) { return true; }
        if (oter_str_id(name + "_center_under_north").is_valid()) {
            elevate_bridges(
                *this, bridge_points, name + "_road", name + "_under", name + "head_ground",
                name + "head_ramp", name + "_center_under", "road_ew", "road_ns");
        } else {
            elevate_bridges(*this, bridge_points, name + "_road", name + "_under",
                            name + "head_ground", name + "head_ramp", "", "road_ew", "road_ns");
        }
    }
    return true;
}

auto overmap::build_connection(
    const point_om_omt& source, const point_om_omt& dest, int z,
    const overmap_connection& connection, const bool must_be_unexplored,
    const cube_direction initial_dir) -> bool {
    return build_connection(
        connection, lay_out_connection(connection, source, dest, z, must_be_unexplored), z,
        initial_dir);
}

auto overmap::check_ot(
    const std::string& otype, ot_match_type match_type, const tripoint_om_omt& p) const -> bool {
    /// TODO: this check should be done by the caller. Probably.
    if (!inbounds(p)) { return false; }
    const oter_id& oter = ter(p);
    return is_ot_match(otype, oter, match_type);
}

auto overmap::check_overmap_special_type(
    const overmap_special_id& id, const tripoint_om_omt& location) const -> bool {
    // Try and find the special associated with this location.
    auto found_id = overmap_special_placements.find(location);

    // There was no special here, so bail.
    if (found_id == overmap_special_placements.end()) { return false; }

    // Return whether the found special was a match with our requested id.
    return found_id->second == id;
}

auto overmap::overmap_special_at(const tripoint_om_omt& p) const
    -> std::optional<overmap_special_id> {
    auto it = overmap_special_placements.find(p);

    if (it == overmap_special_placements.end()) { return std::nullopt; }

    return it->second;
}

auto om_direction::name(type dir) -> std::string {
    static const std::array<std::string, size + 1> names = {
        {translate_marker("invalid"), translate_marker("north"), translate_marker("east"),
         translate_marker("south"), translate_marker("west")}};
    return _(names[static_cast<size_t>(dir) + 1]);
}

// new x = (x-c.x)*cos() - (y-c.y)*sin() + c.x
// new y = (x-c.x)*sin() + (y-c.y)*cos() + c.y
// r1x = 0*x - 1*y = -1*y, r1y = 1*x + y*0 = x
// r2x = -1*x - 0*y = -1*x , r2y = x*0 + y*-1 = -1*y
// r3x = x*0 - (-1*y) = y, r3y = x*-1 + y*0 = -1*x
// c=0,0, rot90 = (-y, x); rot180 = (-x, y); rot270 = (y, -x)
/*
    (0,0)(1,0)(2,0) 90 (0,0)(0,1)(0,2)       (-2,0)(-1,0)(0,0)
    (0,1)(1,1)(2,1) -> (-1,0)(-1,1)(-1,2) -> (-2,1)(-1,1)(0,1)
    (0,2)(1,2)(2,2)    (-2,0)(-2,1)(-2,2)    (-2,2)(-1,2)(0,2)
*/

auto om_direction::rotate(point p, type dir) -> point {
    switch (dir) {
        case om_direction::type::invalid:
        case om_direction::type::last:
            debugmsg("Invalid overmap rotation (%d).", static_cast<int>(dir));
        // Intentional fallthrough.
        case om_direction::type::north:
            break; // No need to do anything.
        case om_direction::type::east:
            return point(-p.y, p.x);
        case om_direction::type::south:
            return point(-p.x, -p.y);
        case om_direction::type::west:
            return point(p.y, -p.x);
    }
    return p;
}

auto om_direction::rotate(const tripoint& p, type dir) -> tripoint {
    return tripoint(rotate({p.xy()}, dir), p.z);
}

auto om_direction::rotate_symbol(uint32_t sym, type dir) -> uint32_t {
    return rotatable_symbols::get(sym, static_cast<int>(dir));
}

auto om_direction::displace(type dir, int dist) -> point { return rotate({0, -dist}, dir); }

inline auto rotate_internal(om_direction::type dir, int step) -> om_direction::type {
    if (dir == om_direction::type::invalid) {
        debugmsg("Can't rotate an invalid overmap rotation.");
        return dir;
    }
    step = step % om_direction::size;
    return static_cast<om_direction::type>((static_cast<int>(dir) + step) % om_direction::size);
}

auto om_direction::add(type dir1, type dir2) -> om_direction::type {
    return rotate_internal(dir1, static_cast<int>(dir2));
}

auto om_direction::turn_left(type dir) -> om_direction::type {
    return rotate_internal(dir, -static_cast<int>(size) / 4);
}

auto om_direction::turn_right(type dir) -> om_direction::type {
    return rotate_internal(dir, static_cast<int>(size) / 4);
}

auto om_direction::turn_random(type dir) -> om_direction::type {
    return rng(0, 1) ? turn_left(dir) : turn_right(dir);
}

auto om_direction::opposite(type dir) -> om_direction::type {
    return rotate_internal(dir, static_cast<int>(size) / 2);
}

auto om_direction::random() -> om_direction::type { return static_cast<type>(rng(0, size - 1)); }

auto om_direction::are_parallel(type dir1, type dir2) -> bool {
    return dir1 == dir2 || dir1 == opposite(dir2);
}

auto om_direction::from_cube(cube_direction c, const std::string& error_msg) -> om_direction::type {
    switch (c) {
        case cube_direction::north:
            return om_direction::type::north;
        case cube_direction::east:
            return om_direction::type::east;
        case cube_direction::south:
            return om_direction::type::south;
        case cube_direction::west:
            return om_direction::type::west;
        case cube_direction::above:
        case cube_direction::below:
            debugmsg(error_msg);
        // fallthrough
        case cube_direction::last:
            return om_direction::type::invalid;
    }
    debugmsg("Invalid cube_direction");
    return om_direction::type::invalid;
}

auto overmap::random_special_rotation(
    const overmap_special& special, const tripoint_om_omt& p, const bool must_be_unexplored) const
    -> om_direction::type {
    std::vector<om_direction::type> rotations(om_direction::size);
    const auto first = rotations.begin();
    auto last = first;

    int top_score = 0; // Maximal number of existing connections (roads).
    // Try to find the most suitable rotation: satisfy as many connections as possible with the
    // existing terrain.
    for (om_direction::type r : om_direction::all) {
        int score = 0; // Number of existing connections when rotated by 'r'.
        bool valid = true;

        for (const auto& con : special.connections) {
            const tripoint_om_omt rp = p + om_direction::rotate(con.p, r);
            if (!inbounds(rp)) {
                valid = false;
                break;
            }
            const oter_id& oter = ter(rp);

            if (belongs_to_connection(con.connection, oter)) {
                ++score; // Found another one satisfied connection.
            } else if (!oter || con.existing || !con.connection->can_start_at(oter)) {
                valid = false;
                break;
            }
        }

        if (valid && score >= top_score) {
            if (score > top_score) {
                top_score = score;
                last = first; // New top score. Forget previous rotations.
            }
            *last = r;
            ++last;
        }

        if (!special.is_rotatable()) { break; }
    }

    // Pick first valid rotation at random.
    std::shuffle(first, last, rng_get_engine());
    const auto rotation = std::find_if(first, last, [&](om_direction::type elem) {
        return can_place_special(special, p, elem, must_be_unexplored);
    });

    return rotation != last ? *rotation : om_direction::type::invalid;
}

auto overmap::can_place_special(
    const overmap_special& special, const tripoint_om_omt& p, om_direction::type dir,
    const bool must_be_unexplored) const -> bool {
    assert(dir != om_direction::type::invalid);

    if (!special.id) { return false; }

    if (special.has_flag("GLOBALLY_UNIQUE")
        && get_overmapbuffer(dimension_id_).contains_unique_special(special.id)) {
        return false;
    }

    const std::vector<overmap_special_locations> fixed_terrains = special.required_locations();

    return std::all_of(
        fixed_terrains.begin(), fixed_terrains.end(), [&](const overmap_special_locations& elem) {
            const tripoint_om_omt rp = p + om_direction::rotate(elem.p, dir);

            if (!inbounds(rp, 1)) { return false; }

            if (must_be_unexplored) {
                // If this must be unexplored, check if we've already got a submap generated.
                const bool existing_submap = is_omt_generated(rp);

                // If there is an existing submap, this area has already been explored and this
                // isn't a valid placement.
                if (existing_submap) { return false; }
            }

            const oter_id& tid = ter(rp);

            return elem.can_be_placed_on(tid)
                || (rp.z() != 0 && tid == get_default_terrain(rp.z()));
        });
}

// checks around the selected point to see if the special can be placed there
auto overmap::place_special(
    const overmap_special& special, const tripoint_om_omt& p, om_direction::type dir,
    const city& cit, const bool must_be_unexplored, const bool force)
    -> std::vector<tripoint_om_omt> {
    assert(dir != om_direction::type::invalid);
    if (!force) { assert(can_place_special(special, p, dir, must_be_unexplored)); }

    if (special.has_flag("GLOBALLY_UNIQUE")) {
        get_overmapbuffer(dimension_id_).add_unique_special(special.id);
    }

    const bool grid = special.has_flag("ELECTRIC_GRID");
    const auto fluid_grid_enabled = special.has_flag("FLUID_GRID");
    auto* fluid_connections = fluid_grid_enabled ? &fluid_grid::connections_for(*this) : nullptr;

    special_placement_result result = special.place(*this, p, dir);
    joins_used.insert(result.joins_used.begin(), result.joins_used.end());

    // Combine fixed connections with mutable
    for (const overmap_special_connection& elem : special.connections) {
        const tripoint_om_omt rp = p + om_direction::rotate(elem.p, dir);
        cube_direction initial_dir = elem.initial_dir;
        if (initial_dir != cube_direction::last) { initial_dir = initial_dir + dir; }
        result.cons_used.push_back({elem.connection, {rp, initial_dir}});
    }

    // Place connection
    for (const placed_connection& elem : result.cons_used) {
        if (elem.connection) {
            const tripoint_om_omt rp = elem.where.p;
            if (!elem.connection->can_start_at(ter(rp))) { continue; }

            const cube_direction initial_dir = elem.where.dir;

            bool linked = false;
            if (elem.connection->get_layout() == overmap_connection_layout::city && cit) {
                // First, try to link to city, if layout allows that
                linked = build_connection(
                    cit.pos, rp.xy(), rp.z(), *elem.connection, must_be_unexplored, initial_dir);
            }
            if (!linked) {
                // Search for the closest one. It is slow, but only specials that a mission or an
                // item places after the generation come here.
                int attempts = 0;
                for (const tripoint_om_omt& p : closest_points_first(rp, OMAPX)) {
                    if (!inbounds(p)
                        || std::find(result.omts_used.begin(), result.omts_used.end(), p)
                               != result.omts_used.end()
                        || !check_ot(elem.connection->id->default_terrain.str(),
                                     ot_match_type::type, p)) {
                        continue;
                    }
                    if ((linked = build_connection(
                             p.xy(), rp.xy(), rp.z(), *elem.connection, must_be_unexplored,
                             initial_dir))
                        || ++attempts > 10) {
                        break;
                    }
                }
            }
            if (!linked && initial_dir != cube_direction::last) {
                // If nothing found, make a stub for a clean break, and also to connect other
                // specials here later on
                pf::directed_path<point_om_omt> stub;
                stub.nodes.emplace_back(
                    rp.xy(),
                    om_direction::opposite(om_direction::from_cube(
                        initial_dir, "Up and down connections not yet supported")));
                linked = build_connection(*elem.connection, stub, rp.z());
            }
        }
    }

    // Link grid and mapgens
    const int args_index = mapgen_arg_storage.size();
    mapgen_arg_storage.emplace_back();
    mapgen_args_init_flags_.push_back(0);
    for (const tripoint_om_omt& location : result.omts_used) {
        mapgen_args_index[location] = args_index;
        overmap_special_placements[location] = special.id;
        if (grid || fluid_connections) {
            for (size_t i = 0; i < six_cardinal_directions.size(); i++) {
                const tripoint_om_omt other = location + six_cardinal_directions[i];
                if (std::find(result.omts_used.begin(), result.omts_used.end(), other)
                    != result.omts_used.end()) {
                    if (grid) { electric_grid_connections[location].set(i, true); }
                    if (fluid_connections) { (*fluid_connections)[location].set(i, true); }
                }
            }
        }
    }

    // Place spawns.
    const overmap_special_spawns& spawns = special.get_monster_spawns();
    if (spawns.group) {
        const int pop = rng(spawns.population.min, spawns.population.max);
        const int rad = rng(spawns.radius.min, spawns.radius.max);
        add_mon_group(
            mongroup(spawns.group, project_combine(pos(), project_to<coords::sm>(p)), rad, pop));
    }

    // Place nested specials
    for (const auto& nested : special.get_nested_specials()) {
        const tripoint_rel_omt shift = om_direction::rotate(nested.first, dir);
        const tripoint_om_omt rp = p + shift;
        if (can_place_special(*nested.second, rp, dir, false)) {
            std::vector<tripoint_om_omt> nested_result =
                place_special(*nested.second, rp, dir, get_nearest_city(rp), false, false);
            for (const auto& nested_point : nested_result) {
                result.omts_used.push_back(nested_point + shift);
            }
        }
    }

    return result.omts_used;
}
// Inside empty rock spawn some ores maybe
void overmap::spawn_ores(const tripoint_abs_omt& p) {
    // One in 15 at lowest level, goes up as you get closer to surface. Dig deep!
    if (one_in(65 - abs(5 * p.z()))) {
        std::string depth;
        switch (p.z()) {
            case -1:
            case -2:
            case -3: {
                depth = "shallow";
                break;
            }
            case -4:
            case -5:
            case -6:
            case -7: {
                depth = "medium";
                break;
            }
            case -8:
            case -9:
            case -10: {
                depth = "deep";
                break;
            }
            default: {
                depth = "how";
            }
        }
        weighted_int_list<std::string> ores;
        // ore_depth_to_rate in overmap.h
        for (const auto& [k, v] : ore_depth_to_rate.at(depth)) { ores.add(k, v); }
        std::string chosen = ores.pick()->c_str();
        std::vector<std::string> directions{"_north", "_east", "_south", "_west"};
        auto& owning_omb = get_overmapbuffer(dimension_id_);
        tripoint_om_omt local_pos = owning_omb.get_om_global(p).local;
        const auto target_sub(project_to<coords::sm>(p));
        std::string note_text(chosen);
        std::ranges::replace(note_text, '_', ' ');
        add_note(local_pos, string_format("Signs of %s ore nearby.", note_text));
        if (!(MAPBUFFER_REGISTRY.get(dimension_id_).lookup_submap(target_sub))) {
            // No overmap to replace, set the terrain and bail.
            ter_set(local_pos, oter_id("omt_ore_vein_" + chosen + directions[rng(0, 3)]));
            return;
        }
        /* Theres already overmap there, crap, hacky replace time!
         * begin edited editmap code TODO: Should probably just make this a
         * function, if there is one, I couldnt find it. Bascially "regenerates" an OM tile.
         */
        map& here = get_map();
        owning_omb.ter_set(p, oter_id("omt_ore_vein_" + chosen + directions[rng(0, 3)]));
        mapbuffer generated_buffer;
        generated_buffer.set_dimension_id(dimension_id_);
        mapgen_constructor generated_map(generated_buffer);
        generated_map.generate(p, calendar::turn);

        here.set_transparency_cache_dirty(p.z());
        here.set_outside_cache_dirty(p.z());
        here.set_floor_cache_dirty(p.z());
        here.set_absorption_cache_dirty(p.z());
        here.set_pathfinding_cache_dirty(p.z());
        here.set_suspension_cache_dirty(p.z());

        here.clear_vehicle_cache();
        here.clear_vehicle_list(p.z());

        for (const auto offset :
             point_range<point_omt_sm>(point_omt_sm::zero(), point_omt_sm(1, 1))) {
            const auto dest_pos = target_sub + offset.raw();

            submap* destsm = MAPBUFFER_REGISTRY.get(dimension_id_).lookup_submap(dest_pos);
            submap* srcsm = generated_buffer.lookup_submap_in_memory(dest_pos);
            if (destsm == nullptr || srcsm == nullptr) { continue; }

            submap::swap(*destsm, *srcsm);

            for (auto& veh : destsm->vehicles) { veh->abs_sm_pos = dest_pos; }

            if (!destsm->spawns.empty()) { // trigger spawnpoints
                here.spawn_monsters(true);
            }
        }

        // Since we cleared the vehicle cache of the whole z-level (not just the generate map), we
        // add it back here
        for (const auto x : std::views::iota(0, here.getmapsize())) {
            for (const auto y : std::views::iota(0, here.getmapsize())) {
                const auto dest_pos = tripoint_bub_sm(x, y, p.z());
                const submap* destsm = here.get_mapbuffer().lookup_submap_in_memory(
                    map_local_to_abs(here, dest_pos));
                here.update_vehicle_list(destsm, p.z()); // update real map's vcaches
            }
        }

        here.reset_vehicle_cache();
        /* end edited editmap code*/
    }
}

// Points list maintaining custom order, and allowing fast removal by coordinates
struct specials_overlay {
    std::list<tripoint_om_omt> order;
    std::list<tripoint_om_omt>::iterator lookup[OMAPX][OMAPY];

    specials_overlay(std::vector<tripoint_om_omt>& points) {
        // Shuffle all points to randomly distribute specials across the overmap
        std::shuffle(points.begin(), points.end(), rng_get_engine());

        order = {std::make_move_iterator(points.begin()), std::make_move_iterator(points.end())};

        for (int x = 0; x < OMAPX; x++) {
            for (int y = 0; y < OMAPY; y++) { lookup[x][y] = order.end(); }
        }
        for (auto it = order.begin(); it != order.end(); it++) { lookup[it->x()][it->y()] = it; }
    }

    auto begin() -> std::list<tripoint_om_omt>::iterator { return order.begin(); }
    auto end() -> std::list<tripoint_om_omt>::iterator { return order.end(); }

    void erase_other(const std::list<tripoint_om_omt>::iterator& i, const tripoint_om_omt& pos) {
        if (!overmap::inbounds(pos) || i->raw() == pos.raw()) { return; }
        auto it = lookup[pos.x()][pos.y()];
        if (it != order.end()) {
            lookup[pos.x()][pos.y()] = order.end();
            order.erase(it);
        }
    }
    auto erase_this(const std::list<tripoint_om_omt>::iterator& i)
        -> std::list<tripoint_om_omt>::iterator {
        auto it = lookup[i->x()][i->y()];
        if (it != order.end()) {
            lookup[i->x()][i->y()] = order.end();
            return order.erase(it);
        }
        return i;
    }
};

auto overmap::place_special_custom(
    const overmap_special& special, std::vector<tripoint_om_omt>& points) -> int {
    std::unique_ptr<specials_overlay> target = std::make_unique<specials_overlay>(points);
    return place_special_attempt(special, 1, *target, true);
}

auto overmap::place_special_attempt(
    const overmap_special& special, const int max, specials_overlay& points,
    const bool must_be_unexplored) -> int {
    if (max < 1) { return 0; }

    const int RANGE = get_option<int>("SPECIALS_SPACING");

    // Check how many cities are suitable for this specials
    // and try to distribute specials between then
    bool need_city = special.requires_city();
    int max_per_city = INT_MAX;
    std::unordered_map<const city*, int> valid_city;
    if (need_city) {
        int valid_cities = 0;
        for (const auto& city : cities) {
            if (special.get_constraints().city_size.contains(city.size)) {
                valid_cities++;
                valid_city[&city] = 0;
            }
        }
        if (valid_cities < 1) { return 0; }
        max_per_city = std::ceil(static_cast<float>(max) / valid_cities);
    }

    int placed = 0;
    for (auto p = points.begin(); p != points.end();) {
        if (!special.get_constraints().allows_origin(*p)) {
            ++p;
            continue;
        }

        const city& nearest_city = get_nearest_city(*p);

        // City check is the fastest => it goes first.
        if (need_city) {
            if (!valid_city.contains(&nearest_city) || valid_city[&nearest_city] >= max_per_city
                || !special.can_belong_to_city(*p, nearest_city)) {
                p++;
                continue;
            }
        }

        // See if we can actually place the special there.
        const auto rotation = random_special_rotation(special, *p, must_be_unexplored);
        if (rotation == om_direction::type::invalid) {
            p++;
            continue;
        }
        std::vector<tripoint_om_omt> result =
            place_special(special, *p, rotation, nearest_city, false, must_be_unexplored);
        if (need_city) { valid_city[&nearest_city]++; }

        // Remove all used points from our candidates list
        if (RANGE == 0) {
            for (const auto& dest : result) {
                if (dest.z() == 0) { points.erase_other(p, dest); }
            }
        } else if (RANGE > 0) {
            tripoint_om_omt p_min = {INT_MAX, INT_MAX, 0};
            tripoint_om_omt p_max = {INT_MIN, INT_MIN, 0};
            for (const auto& dest : result) {
                if (dest.z() == 0) {
                    p_min.raw().x = std::min(p_min.x(), dest.x());
                    p_max.raw().x = std::max(p_max.x(), dest.x());
                    p_min.raw().y = std::min(p_min.y(), dest.y());
                    p_max.raw().y = std::max(p_max.y(), dest.y());
                }
            }
            const point_rel_omt shift(RANGE, RANGE);
            for (const tripoint_om_omt& dest :
                 tripoint_range<tripoint_om_omt>(p_min - shift, p_max + shift)) {
                points.erase_other(p, dest);
            }
        }

        // Sometimes points can be reused with different rotation, wa want to avoid
        // that for better dispertion - make sure current origin is removed even if
        // this special doesn't place any surface omt
        p = points.erase_this(p);

        if (++placed >= max) { break; }
    }
    return placed;
}

void overmap::place_nemesis(const tripoint_abs_omt p) {
    mongroup nemesis(GROUP_NEMESIS, project_to<coords::sm>(p), 1, 1);
    nemesis.horde = true;
    nemesis.horde_behaviour = "nemesis";
    add_mon_group(nemesis);
}

auto overmap::open(const dimension_id& dim_id) -> void {
    const auto ter_reader = [&](std::istream& fin) {
        overmap::unserialize(fin, string_format("overmap terrain %d.%d", loc.x(), loc.y()));
    };

    if (g->get_active_world()->read_overmap(dim_id.str(), loc, ter_reader)) {
        const auto plr_reader = [&](std::istream& fin) {
            overmap::
                unserialize_view(fin, string_format("overmap visibility %d.%d", loc.x(), loc.y()));
        };
        g->get_active_world()->read_overmap_player_visibility(dim_id.str(), loc, plr_reader);
    } else {
        generate(dim_id);
    }
}

// Note: this may throw io errors from std::ofstream
auto overmap::save(const dimension_id& dim_id) const -> void {
    if (load_failed) { return; }
    g->get_active_world()
        ->write_overmap_player_visibility(dim_id.str(), loc, [&](std::ostream& stream) {
            serialize_view(stream);
        });

    g->get_active_world()->write_overmap(dim_id.str(), loc, [&](std::ostream& stream) {
        serialize(stream);
    });
}

void overmap::save() const {
    // Legacy overload: delegates to the dim-aware version using the
    // currently-active dimension.  Not safe for background threads; use
    // save(dim_id) instead when calling from worker contexts.
    save(g_active_dimension_id);
}

void overmap::add_mon_group(const mongroup& group) {
    // Monster groups: the old system had large groups (radius > 1),
    // the new system transforms them into groups of radius 1, this also
    // makes the diffuse setting obsolete (as it only controls how the radius
    // is interpreted) - it's only used when adding monster groups with function.
    if (group.radius == 1) {
        zg.insert(std::pair<tripoint_om_sm, mongroup>(
            project_remain<coords::om>(group.abs_pos).remainder_tripoint, group));
        return;
    }
    // diffuse groups use a circular area, non-diffuse groups use a rectangular area
    const int rad = std::max<int>(0, group.radius);
    const double total_area = group.diffuse ? std::pow(rad + 1, 2) : (rad * rad * M_PI + 1);
    const double pop = std::max<int>(0, group.population);
    for (int x = -rad; x <= rad; x++) {
        for (int y = -rad; y <= rad; y++) {
            const int dist =
                group.diffuse
                    ? square_dist(point(x, y), point_zero)
                    : trig_dist(point(x, y), point_zero);
            if (dist > rad) { continue; }
            // Population on a single submap, *not* a integer
            double pop_here;
            if (rad == 0) {
                pop_here = pop;
            } else if (group.diffuse) {
                pop_here = pop / total_area;
            } else {
                // non-diffuse groups are more dense towards the center.
                // This computation is delicate, be careful and see
                // https://github.com/CleverRaven/Cataclysm-DDA/issues/26941
                pop_here = (static_cast<double>(rad - dist) / rad) * pop / total_area;
            }
            if (pop_here > pop || pop_here < 0) {
                dbg(DL::Error) << "overmap::add_mon_group: " << group.type.str()
                               << " - invalid population here: " << pop_here;
            }
            int p = std::max(0, static_cast<int>(std::floor(pop_here)));
            if (pop_here - p != 0) {
                // in case the population is something like 0.2, randomly add a
                // single population unit, this *should* on average give the correct
                // total population.
                const int mod = static_cast<int>(10000.0 * (pop_here - p));
                if (x_in_y(mod, 10000)) { p++; }
            }
            if (p == 0) { continue; }
            // Exact copy to keep all important values, only change what's needed
            // for a single-submap group.
            mongroup tmp(group);
            tmp.radius = 1;
            tmp.abs_pos += point(x, y);
            tmp.population = p;
            // This *can* create groups outside of the area of this overmap.
            // As this function is called during generating the overmap, the
            // neighboring overmaps might not have been generated and one can't access
            // them through the overmapbuffer as this would trigger generating them.
            // This would in turn to lead to a call to this function again.
            // To avoid this, the overmapbuffer checks the monster groups when loading
            // an overmap and moves groups with out-of-bounds position to another overmap.
            add_mon_group(tmp);
        }
    }
}

void overmap::for_each_npc(const std::function<void(npc&)>& callback) {
    for (auto& npc_ : npcs) { callback(*npc_); }
}

void overmap::for_each_npc(const std::function<void(const npc&)>& callback) const {
    for (auto& npc_ : npcs) { callback(*npc_); }
}

auto overmap::find_npc(const character_id& id) const -> shared_ptr_fast<npc> {
    for (const auto& npc_ : npcs) {
        if (npc_->getID() == id) { return npc_; }
    }
    return nullptr;
}

auto overmap::is_omt_generated(const tripoint_om_omt& loc) const -> bool {
    if (!inbounds(loc)) { return false; }

    // Location is local to this overmap, but we need global submap coordinates
    // for the mapbuffer lookup.
    tripoint_abs_sm global_sm_loc = project_to<coords::sm>(project_combine(pos(), loc));

    // TODO: fix point types
    const bool is_generated =
        MAPBUFFER_REGISTRY.get(dimension_id_).lookup_submap(global_sm_loc) != nullptr;

    return is_generated;
}

void overmap::set_electric_grid_connections(
    const tripoint_om_omt& p, const std::bitset<six_cardinal_directions.size()>& connections) {
    electric_grid_connections[p] = connections;
    for (size_t i = 0; i < six_cardinal_directions.size(); i++) {
        tripoint_om_omt other_p = p + six_cardinal_directions[i];
        tripoint_abs_omt other_p_global = project_combine(pos(), other_p);
        overmap_with_local_coords other =
            get_overmapbuffer(dimension_id_).get_om_global(other_p_global);
        size_t opposite_direction = i + ((i % 2) ? -1 : 1);
        other.om->electric_grid_connections[other.local][opposite_direction] = connections[i];
    }
}

auto overmap_specials::create_building_from(const oter_type_str_id& base) -> overmap_special_id {
    // TODO: Get rid of the hard-coded ids.
    static const overmap_location_id land("land");
    static const overmap_location_id swamp("swamp");

    overmap_special_terrain ter;
    ter.terrain = base.obj().get_first().id();
    ter.locations.insert(land);
    ter.locations.insert(swamp);

    overmap_special_id new_id("FakeSpecial_" + base.str());
    overmap_special new_special(new_id, ter);

    new_special.set_flag("ELECTRIC_GRID");

    return specials.insert(new_special).id;
}

namespace io {
template <> auto enum_to_string<ot_match_type>(ot_match_type data) -> std::string {
    switch (data) {
        // *INDENT-OFF*
        case ot_match_type::exact:
            return "EXACT";
        case ot_match_type::type:
            return "TYPE";
        case ot_match_type::prefix:
            return "PREFIX";
        case ot_match_type::contains:
            return "CONTAINS";
        // *INDENT-ON*
        case ot_match_type::num_ot_match_type:
            break;
    }
    debugmsg("Invalid ot_match_type");
    abort();
}
} // namespace io

constexpr tripoint_abs_omt overmap::invalid_tripoint;

auto oter_no_dir(const oter_id& oter) -> std::string {
    std::string base_oter_id = oter.id().c_str();
    size_t oter_len = base_oter_id.size();
    if (oter_len > 7) {
        if (base_oter_id.substr(oter_len - 6, 6) == "_south") {
            return base_oter_id.substr(0, oter_len - 6);
        } else if (base_oter_id.substr(oter_len - 6, 6) == "_north") {
            return base_oter_id.substr(0, oter_len - 6);
        }
    }
    if (oter_len > 6) {
        if (base_oter_id.substr(oter_len - 5, 5) == "_west") {
            return base_oter_id.substr(0, oter_len - 5);
        } else if (base_oter_id.substr(oter_len - 5, 5) == "_east") {
            return base_oter_id.substr(0, oter_len - 5);
        }
    }
    return base_oter_id;
}

auto oter_get_rotation_dir(const oter_id& oter) -> om_direction::type {
    for (const om_direction::type& rot : om_direction::all) {
        const std::string& rot_s = om_direction::get_suffix(rot);
        if (oter.id().str().ends_with(rot_s)) { return rot; }
    }
    return om_direction::type::invalid;
}

auto oter_get_rotations(const oter_id& oter) -> int {
    return om_direction::get_num_cw_rotations(oter_get_rotation_dir(oter));
}

auto oter_get_rotation_string(const oter_id& oter) -> const std::string& {
    return om_direction::get_suffix(oter_get_rotation_dir(oter));
}

auto belongs_to_connection(const overmap_connection_id& id, const oter_id& oter) -> bool {
    return is_ot_match(id->default_terrain.str(), oter, ot_match_type::type);
}
