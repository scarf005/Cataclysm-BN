#pragma once

#include "enums.h"
#include "map/mapdata.h"
#include "memory_fast.h"
#include "utils/string_id.h"
#include "type_id.h"
#include "weather/weather_gen.h"
#include "weighted_list.h"

#include <map>
#include <memory>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

class JsonObject;

/// The buildings of one kind in a region. exp-server picks from them. finalize() makes the specials for
/// the ones that are plain overmap terrain, whose ids its overmaps contain.
class building_bin
{
    public:
        std::map<overmap_special_id, int> unfinalized_buildings;
        bool finalized = false;
        building_bin() = default;
        void add( const overmap_special_id &building, int weight );
        std::vector<std::string> all;
        void clear();
        void finalize();
};

struct city_settings {
    building_bin houses;
    building_bin urban_houses;
    building_bin shops;
    building_bin urban_shops;
    building_bin parks;
    building_bin finales;

    void finalize();
};

struct forest_trail_settings {
    building_bin trailheads;

    void finalize();
};

struct map_extras {
    unsigned int chance;
    weighted_int_list<std::string> values;

    map_extras() : chance( 0 ) {}
    map_extras( const unsigned int embellished ) : chance( embellished ) {}
};

struct region_terrain_and_furniture_settings {
    std::map<std::string, std::map<std::string, int>> unfinalized_terrain;
    std::map<std::string, std::map<std::string, int>> unfinalized_furniture;
    std::map<ter_id, weighted_int_list<ter_id>> terrain;
    std::map<furn_id, weighted_int_list<furn_id>> furniture;

    void finalize();
    ter_id resolve( const ter_id & ) const;
    furn_id resolve( const furn_id & ) const;
    region_terrain_and_furniture_settings() = default;
};

enum class region_effect_type : int {
    generic,
    sunlight,
    night_time,
    surface,
    underground,
    underwater,
    sleep,
    num_types
};

template<>
struct enum_traits<region_effect_type> {
    static constexpr auto last = region_effect_type::num_types;
};

/*
 * Spatially relevant overmap and mapgen variables grouped into a set of suggested defaults;
 * eventually region mapping will modify as required and allow for transitions of biomes / demographics in a smooth fashion
 */
struct regional_settings {
    std::string id;           //
    oter_str_id default_oter; // 'field'
    // When set, overmap tiles equal to default_oter are rendered using this otertype's
    // symbol/color/name instead. The stored tile ID remains default_oter for all mapgen logic.
    oter_str_id display_oter;
    weighted_int_list<ter_id> default_groundcover; // i.e., 'grass_or_dirt'
    shared_ptr_fast<weighted_int_list<ter_str_id>> default_groundcover_str;

    city_settings     city_spec;      // put what where in a city of what kind
    forest_trail_settings forest_trail;
    weather_generator weather;
    region_terrain_and_furniture_settings region_terrain_and_furniture;
    std::map<region_effect_type, std::vector<std::pair<efftype_id, int>>> region_effects;

    std::unordered_map<std::string, map_extras> region_extras;

    regional_settings() : id( "null" ), default_oter( "field" ) {
        default_groundcover.add( t_null, 0 );
    }
    void finalize();
};

using t_regional_settings_map = std::unordered_map<std::string, regional_settings>;
using t_regional_settings_map_citr = t_regional_settings_map::const_iterator;
extern t_regional_settings_map region_settings_map;

void check_regional_settings();

void load_region_settings( const JsonObject &jo );
void reset_region_settings();
void load_region_overlay( const JsonObject &jo );
void apply_region_overlay( const JsonObject &jo, regional_settings &region );
