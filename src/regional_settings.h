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

struct ter_furn_id {
    ter_id ter;
    furn_id furn;
    ter_furn_id();
};

/*
 * template for random bushes and such.
 * supports occasional boost to a single ter/furn type (clustered blueberry bushes for example)
 * json: double percentages (region statistics)and str ids, runtime int % * 1mil and int ids
 */
struct groundcover_extra {
    // TODO: make into something more generic for other stuff (maybe)
    std::string                   default_ter_str;
    std::map<std::string, double> percent_str;
    std::map<std::string, double> boosted_percent_str;
    std::map<int, ter_furn_id>    weightlist;
    std::map<int, ter_furn_id>    boosted_weightlist;
    ter_id default_ter               = t_null;
    int mpercent_coverage         = 0; // % coverage where this is applied (*10000)
    int boost_chance              = 0;
    int boosted_mpercent_coverage = 0;
    int boosted_other_mpercent    = 1;

    ter_furn_id pick( bool boosted = false ) const;
    void finalize();
    groundcover_extra() = default;
};

struct forest_biome_component {
    std::map<std::string, int> unfinalized_types;
    weighted_int_list<ter_furn_id> types;
    int sequence = 0;
    int chance = 0;
    bool clear_types = false;

    void finalize();
    forest_biome_component() = default;
};

struct forest_biome_terrain_dependent_furniture {
    std::map<std::string, int> unfinalized_furniture;
    weighted_int_list<furn_id> furniture;
    int chance = 0;
    bool clear_furniture = false;

    void finalize();
    forest_biome_terrain_dependent_furniture() = default;
};

struct forest_biome {
    std::map<std::string, forest_biome_component> unfinalized_biome_components;
    std::vector<forest_biome_component> biome_components;
    std::map<std::string, int> unfinalized_groundcover;
    weighted_int_list<ter_id> groundcover;
    std::map<std::string, forest_biome_terrain_dependent_furniture>
    unfinalized_terrain_dependent_furniture;
    std::map<ter_id, forest_biome_terrain_dependent_furniture> terrain_dependent_furniture;
    int sparseness_adjacency_factor = 0;
    int item_group_chance = 0;
    int item_spawn_iterations = 0;
    item_group_id item_group;
    bool clear_components = false;
    bool clear_groundcover = false;
    bool clear_terrain_furniture = false;

    ter_furn_id pick() const;
    void finalize();
    forest_biome() = default;
};

struct forest_mapgen_settings {
    std::map<std::string, forest_biome> unfinalized_biomes;
    std::map<oter_id, forest_biome> biomes;

    void finalize();
    forest_mapgen_settings() = default;
};

struct forest_trail_settings {
    int trail_center_variance = 3;
    int trail_width_offset_min = 1;
    int trail_width_offset_max = 3;
    bool clear_trail_terrain = false;
    std::map<std::string, int> unfinalized_trail_terrain;
    weighted_int_list<ter_id> trail_terrain;
    building_bin trailheads;

    void finalize();
    forest_trail_settings() = default;
};

struct shore_extendable_overmap_terrain_alias {
    std::string overmap_terrain;
    ot_match_type match_type;
    oter_str_id alias;
};

struct overmap_lake_settings {
    int lake_depth = -5;
    std::vector<std::string> unfinalized_shore_extendable_overmap_terrain;
    std::vector<oter_id> shore_extendable_overmap_terrain;
    std::vector<shore_extendable_overmap_terrain_alias> shore_extendable_overmap_terrain_aliases;

    void finalize();
    overmap_lake_settings() = default;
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
    groundcover_extra field_coverage;
    forest_mapgen_settings forest_composition;
    forest_trail_settings forest_trail;
    weather_generator weather;
    overmap_lake_settings overmap_lake;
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
