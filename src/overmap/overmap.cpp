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
#include "fluid_grid.h"
#include "fstream_utils.h"
#include "game.h"
#include "game/dimension_world_type.h"
#include "game/world_type.h"
#include "init.h"
#include "json.h"
#include "map/map.h"
#include "map/mapbuffer.h"
#include "map/mapbuffer_registry.h"
#include "map_iterator.h"
#include "mapgen/mapgen.h"
#include "mapgen/mapgen_constructor.h"
#include "mapgen/mapgen_server.h"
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
#include "overmap_label.h"
#include "overmap_notes.h"
#include "overmap_place.h"
#include "overmap_special.h" // IWYU pragma: associated
#include "overmap_store.h"
#include "overmap_types.h"
#include "overmapbuffer.h"
#include "overmapbuffer_registry.h"
#include "regional_settings.h"
#include "rng.h"
#include "sdl/rotatable_symbols.h"
#include "text_snippets.h"
#include "translations.h"
#include "type_id.h"
#include "type_id_implement.h"
#include "utils/assign.h"
#include "utils/enum_conversions.h"
#include "utils/generic_factory.h"
#include "utils/string_formatter.h"
#include "utils/string_utils.h"
#include "world.h"
#include "worldfactory.h"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <coordinates.h>
#include <cstddef>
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
#include <sstream>
#include <tuple>
#include <vector>
#include <vehicle/vehicle.h>

static const efftype_id effect_pet("pet");

static const species_id ZOMBIE("ZOMBIE");

static const mongroup_id GROUP_ZOMBIE("GROUP_ZOMBIE");
static const mongroup_id GROUP_NEMESIS("GROUP_NEMESIS");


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

constexpr auto rotate(size_t line, om_direction::type dir) -> size_t {
    if (dir == om_direction::type::invalid) { return line; }
    // Bitwise rotation to the left.
    return (
        ((line << static_cast<size_t>(dir))
         | (line >> (om_direction::size - static_cast<size_t>(dir))))
        & om_direction::bits);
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

void overmap_spawns::deserialize(const JsonObject& jo) {
    mandatory(jo, false, "group", group);
    mandatory(jo, false, "population", population);
}

void overmap_static_spawns::deserialize(const JsonObject& jo) {
    overmap_spawns::deserialize(jo);
    mandatory(jo, false, "chance", chance);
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
    if (jo.has_array(jsonkey)) {
        for (JsonObject jio : jo.get_array(jsonkey)) { load_mapgen_of_terrain(jio, fmapkey); }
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

void overmap_special_terrain::deserialize(JsonIn& jsin) {
    const auto om = jsin.get_object();
    om.read("point", p);
    om.read("overmap", terrain);
    if (om.has_member("locations")) { om.get_raw("locations"); }
}

template <typename Tripoint> void pos_dir<Tripoint>::serialize(JsonOut& jsout) const {
    jsout.start_array();
    jsout.write(p);
    jsout.write(dir);
    jsout.end_array();
}

template <typename Tripoint> void pos_dir<Tripoint>::deserialize(JsonIn& jsin) {
    auto ja = jsin.get_array();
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

overmap_special::overmap_special(const overmap_special_id& i, const oter_str_id& building)
    : id(i),
      terrains_{{.p = tripoint_rel_omt::zero(), .terrain = building}},
      flags_{"ELECTRIC_GRID"} {}

auto overmap_special::requires_city() const -> bool {
    return constraints_.city_size.min > 0
        || constraints_.city_distance.max < std::max(OMAPX, OMAPY);
}

auto overmap_special::get_terrain_at(const tripoint_rel_omt& p) const -> const oter_str_id& {
    const auto found = std::ranges::find(terrains_, p, &overmap_special_terrain::p);
    return found == terrains_.end() ? oter_str_id::NULL_ID() : found->terrain;
}

auto overmap_special::preview_terrains() const -> std::vector<overmap_special_terrain> {
    auto result = terrains_;
    for (const auto& [offset, special] : nested_) {
        for (auto part : special->preview_terrains()) {
            part.p += offset.raw();
            result.push_back(std::move(part));
        }
    }
    std::erase_if(result, [](const auto& part) { return part.p.z() != 0; });
    return result;
}

auto overmap_special::footprint() const -> std::vector<tripoint_rel_omt> {
    auto result = tested_places_;
    if (result.empty()) {
        for (const auto& part : terrains_) { result.push_back(part.p); }
    }
    for (const auto& [offset, special] : nested_) {
        for (const auto& p : special->footprint()) { result.push_back(p + offset.raw()); }
    }
    return result;
}

void overmap_special::load_mutable(const JsonObject& jo) {
    const auto read_point = [](const JsonArray& from) {
        auto p = tripoint_rel_omt{};
        from.read(0, p, true);
        return p;
    };
    if (jo.has_member("check_for_locations")) {
        tested_places_.clear();
        for (const JsonArray part : jo.get_array("check_for_locations")) {
            tested_places_.push_back(read_point(part));
        }
    }
    // Two corners are enough for the bounds.
    for (const JsonObject part : jo.get_array("check_for_locations_area")) {
        part.get_raw("type");
        for (const auto* const corner : {"from", "to"}) {
            mandatory(part, false, corner, tested_places_.emplace_back());
        }
    }
    if (!was_loaded || jo.has_member("overmaps")) {
        pieces_.clear();
        for (const JsonMember piece : jo.get_object("overmaps")) {
            const auto part = piece.get_object();
            part.allow_omitted_members();
            pieces_.emplace(piece.name(), part.get_string("overmap"));
        }
    }
    mandatory(jo, was_loaded, "root", root_);
    terrains_.clear();
    if (const auto root = pieces_.find(root_); root != pieces_.end()) {
        terrains_.push_back({.p = tripoint_rel_omt::zero(), .terrain = root->second});
    }
}

void overmap_special::load(const JsonObject& jo, const std::string& src) {
    const auto strict = is_strict_enabled(src);
    // Marks what only exp-server reads as known, so that the strict check still finds a wrong name.
    for (const auto* const name :
         {"locations", "phases", "shared", "spawns", "overmap_origin", "dimensions",
          "absolute_spawn_loc", "joins"}) {
        if (jo.has_member(name)) { jo.get_raw(name); }
    }

    const auto old_subtype = subtype_;
    optional(jo, was_loaded, "subtype", subtype_, overmap_special_subtype::fixed);
    if (subtype_ != old_subtype) {
        terrains_.clear();
        tested_places_.clear();
    }
    if (jo.has_member("connections")) { has_connections_ = !jo.get_array("connections").empty(); }
    if (subtype_ == overmap_special_subtype::fixed) {
        mandatory(jo, was_loaded, "overmaps", terrains_);
    } else {
        load_mutable(jo);
    }

    if (jo.has_array("place_nested")) {
        nested_.clear();
        for (const JsonObject part : jo.get_array("place_nested")) {
            auto nested = std::pair<tripoint_rel_omt, overmap_special_id>{};
            mandatory(part, false, "point", nested.first);
            mandatory(part, false, "special", nested.second);
            nested_.insert(nested);
        }
    }

    // city_building is just an alias of overmap_special
    // TODO: This comparison is a hack. Separate them properly.
    if (jo.get_string("type", "") == "overmap_special") {
        mandatory(jo, was_loaded, "occurrences", constraints_.occurrences);
        assign(jo, "city_sizes", constraints_.city_size, strict);
        assign(jo, "city_distance", constraints_.city_distance, strict);
    } else {
        flags_.insert("ELECTRIC_GRID");
    }
    assign(jo, "rotate", rotatable_, strict);
    assign(jo, "flags", flags_, strict);
}
// *** BEGIN overmap FUNCTIONS ***
overmap::overmap(const point_abs_om& p, const dimension_id& dim_id): loc(p), dimension_id_(dim_id) {
    std::string rsettings_id = get_overmapbuffer(dimension_id_).current_region_type;
    // Only entering a dimension sets it.
    if (rsettings_id.empty()) {
        const auto type = world_type_of(dimension_id_);
        if (type.is_valid()) { rsettings_id = type->region_settings_id; }
    }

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
} // namespace

auto check_overmap_generation(const std::vector<mod_id>& mods) -> void {
    // Tools that only read the data, such as --check-mods, run without the server.
    if (test_mode && calculation::configured_server().port == 0) { return; }
    const auto answer =
        calculation::ask("overmap.check/1", {{"content", mapgen_server::content_of(mods)}});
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
        {
            const auto guard = std::lock_guard(*groups_mutex);
            load_failed = true;
            zg.clear();
        }
        // What was read before the fault would walk to the neighbours, which are saved. Once the
        // file is repaired, it would be in the world twice.
        npcs.clear();
        monster_map->clear();
        // A mission would look for a house in a city whose land may not be there.
        cities.clear();
        // The save keeps the claims but not this land, so the world would never have them.
        get_overmapbuffer(dim_id).release_unique_specials(claimed);
        debugmsg("overmap %s failed to load: %s", loc.to_string(), err.what());
    }
    claimed.clear();
}

void overmap::generate(const dimension_id& dim_id) {
    if (g->gametype() == special_game_type::DEFENSE) { return; }
    // Bounded pocket dimensions place their own specials.
    const auto* const dim = g->get_dimension_info(dim_id);
    if (dim && dim->pocket_info.has_value()) { return; }
    const auto type = world_type_of(dim_id);
    if (type.is_valid() && !type->generate_overmap) { return; }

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
    // If another thread placed a unique special of this answer in the meantime, exp-server makes
    // this overmap again and knows that special.
    auto is_done = false;
    while (!is_done) {
        calculation::demand(
            "overmap.generate/1",
            {{"content",
              mapgen_server::content_of(world_generator->active_world->info->active_mod_order)},
             {"region", settings->id},
             {"options", overmap_server::options()},
             {"seed", g->get_seed()},
             {"attempt", g->get_map_rerolls()},
             {"dimension", dim_id.str()},
             {"position", {loc.x(), loc.y()}},
             {"neighbors", neighbors},
             {"unique_specials", buffer.unique_specials()}},
            [&](const nlohmann::json& answer) {
                const auto names = answer.at("unique_specials").get<std::vector<std::string>>();
                auto wanted = std::vector<overmap_special_id>(names.begin(), names.end());
                if (!buffer.claim_unique_specials(wanted)) { return; }
                claimed = std::move(wanted);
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

    auto& cell = layer[p.z() + OVERMAP_DEPTH].terrain[p.x()][p.y()];
    if (cell == id) { return; }
    if (overmap_store::batching()) {
        if (store_session) { pending_tiles.emplace_back(p, id); }
    } else if (prepare_store()) {
        overmap_store::set(*this, {p, id});
    } else if (store_session) {
        pending_tiles.emplace_back(p, id);
    }
    cell = id;
}

auto overmap::set_local(const tripoint_om_omt& p, const oter_id& id) -> void {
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
    overmap_notes::change(notes_copy(), {.at = p, .change = {{"set", std::move(message)}}});
}

void overmap::mark_note_dangerous(const tripoint_om_omt& p, int radius, bool is_dangerous) {
    overmap_notes::change(
        notes_copy(),
        {.at = p, .change = {{"danger", {{"on", is_dangerous}, {"radius", radius}}}}});
}

void overmap::delete_note(const tripoint_om_omt& p) {
    overmap_notes::change(notes_copy(), {.at = p, .change = "delete"});
}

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

auto overmap::add_extra(const tripoint_om_omt& p, const string_id<map_extra>& id) -> bool {
    if (p.z() < -OVERMAP_DEPTH || p.z() > OVERMAP_HEIGHT) {
        debugmsg("Attempting to add a map extra to overmap for blank layer %d", p.z());
        return false;
    }
    return overmap_notes::place_extra(notes_copy(), {.at = p, .id = id});
}

void overmap::delete_extra(const tripoint_om_omt& p) {
    add_extra(p, string_id<map_extra>::NULL_ID());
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
    const auto guard = std::lock_guard(*groups_mutex);
    if (flush_store()) {
        auto bins = std::istringstream(overmap_store::decay(*this));
        auto input = JsonIn(bins);
        replace_groups(input);
        return;
    }
    mark_groups_dirty();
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

void overmap::clear_mon_groups() {
    const auto guard = std::lock_guard(*groups_mutex);
    mark_groups_dirty();
    zg.clear();
}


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

            if (!inbounds(pos)) { continue; }
            set_local(pos, new_id);
            if (store_eligible) { pending_tiles.emplace_back(pos, new_id.id()); }
        } else {
            debugmsg("oter_id migration defined from '%s' to invalid ter_id '%s'", old_id,
                     new_id.str());
            if (inbounds(pos) && store_eligible) {
                pending_tiles.emplace_back(pos, oter_id("omt_obsolete"));
            }
        }
    }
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
    const auto guard = std::lock_guard(*groups_mutex);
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

        mark_groups_dirty();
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
                    mark_groups_dirty();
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
    const auto guard = std::lock_guard(*groups_mutex);
    const auto it = std::ranges::find_if(zg, [](const auto& entry) {
        return entry.second.horde && entry.second.horde_behaviour == "nemesis";
    });
    if (it == zg.end()) { return; }
    auto& mg = it->second;

    // Decrease movement chance according to the terrain we're currently on.
    const auto local_pos = project_remain<coords::om>(mg.abs_pos).remainder_tripoint;
    const auto& walked_into = ter(project_to<coords::omt>(local_pos));
    auto movement_chance = 1;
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

        // fix_nemesis transfers ownership between overmaps after every group has moved.
        const auto key = project_remain<coords::om>(mg.abs_pos).remainder_tripoint;
        if (key == it->first) { return; }
        mark_groups_dirty();
        auto moved = zg.extract(it);
        moved.key() = key;
        zg.insert(std::move(moved));
    }
}

auto overmap::remove_nemesis() -> bool {
    const auto guard = std::lock_guard(*groups_mutex);
    for (std::multimap<tripoint_om_sm, mongroup>::iterator it = zg.begin(); it != zg.end();) {
        mongroup& mg = it->second;
        if (mg.horde_behaviour == "nemesis") {
            mark_groups_dirty();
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
    const auto guard = std::lock_guard(*groups_mutex);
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
            mark_groups_dirty();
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
    const auto guard = std::lock_guard(*groups_mutex);
    for (std::pair<const tripoint_om_sm, mongroup>& elem : zg) {
        mongroup& mg = elem.second;

        if (mg.horde_behaviour == "nemesis") {
            mark_groups_dirty();
            // If the horde is a nemesis, we set its target directly on the player.
            mg.set_target(p_abs_sm);
            mg.set_nemesis_target(p_abs_sm);
        }
    }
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

auto om_direction::turn_right(type dir) -> om_direction::type {
    return rotate_internal(dir, static_cast<int>(size) / 4);
}

namespace {

/// Whether a vehicle stands on an overmap square, also with only a part of it.
auto holds_vehicle(mapbuffer& buffer, const tripoint_abs_omt& p) -> bool {
    const auto corner = project_to<coords::sm>(p);
    const auto starts_on = [&](const point offset) {
        // Reads the whole square if it is not in the memory.
        const auto* const sm = buffer.lookup_submap(corner + offset);
        return sm != nullptr && !sm->vehicles.empty();
    };
    const auto submaps = {point_zero, point_east, point_south, point_south_east};
    if (std::ranges::any_of(submaps, starts_on)) { return true; }
    const auto options = mapbuffer_lookup_options{.mode = mapbuffer_lookup_mode::resident_only};
    const auto tiles =
        point_range<point_rel_ms>(point_rel_ms::zero(), point_rel_ms(2 * SEEX - 1, 2 * SEEY - 1));
    return std::ranges::any_of(tiles, [&](const point_rel_ms offset) {
        return buffer.veh_at(project_to<coords::ms>(p) + offset, options).has_value();
    });
}

} // namespace

// Inside empty rock spawn some ores maybe
void overmap::spawn_ores(const tripoint_abs_omt& p) {
    // One in 15 at lowest level, goes up as you get closer to surface. Dig deep!
    if (one_in(65 - abs(5 * p.z()))) {
        // The rock is made anew, and the vehicle would go with it. Someone dug here already, so
        // this is no longer the untouched rock that a vein can be found in.
        if (holds_vehicle(MAPBUFFER_REGISTRY.get(dimension_id_), p)) { return; }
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

    const auto saved = g->get_active_world()->read_overmap(dim_id.str(), loc, ter_reader);
    if (!saved) { generate(dim_id); }
    // Also for a new overmap: the server may hold notes that are not saved yet, and a damaged save
    // can lose an overmap and keep what the character saw of it. After a failed read the document
    // may still be good, so the overmap counts as not loaded and replaces nothing.
    read_notes();
    if (!store_eligible || load_failed) { return; }
    store_session = overmap_store::session();
    if (store_session && !g->get_active_world()->is_save_tx_active()) { register_store(saved); }
}

auto overmap::notes_copy() -> overmap_notes::copy {
    return {.dimension = dimension_id_, .pos = loc, .layers = layer, .load_failed = load_failed};
}

auto overmap::read_notes() -> void { overmap_notes::read(notes_copy()); }

// Note: this may throw io errors from std::ofstream
auto overmap::save(const dimension_id& dim_id) const -> void {
    if (load_failed) { return; }
    flush_store();
    overmap_notes::save_seen(dim_id, loc);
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
    const auto guard = std::lock_guard(*groups_mutex);
    // Monster groups: the old system had large groups (radius > 1),
    // the new system transforms them into groups of radius 1, this also
    // makes the diffuse setting obsolete (as it only controls how the radius
    // is interpreted) - it's only used when adding monster groups with function.
    // A dying group can reach radius zero and still have members.
    if (group.radius == 1 || (group.radius == 0 && group.dying)) {
        mark_groups_dirty();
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
    return specials
        .insert(overmap_special(
            overmap_special_id("FakeSpecial_" + base.str()), base.obj().get_first().id()))
        .id;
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
