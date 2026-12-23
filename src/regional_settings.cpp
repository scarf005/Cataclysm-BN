#include "regional_settings.h"

#include "all_enum_values.h"
#include "consistency_report.h"
#include "debug.h"
#include "utils/enum_conversions.h"
#include "int_id.h"
#include "json.h"
#include "mapgen/map_extras.h"
#include "options.h"
#include "overmap/overmap_special.h"
#include "utils/string_formatter.h"
#include "utils/string_id.h"
#include "translations.h"

#include <algorithm>
#include <initializer_list>
#include <map>
#include <memory>
#include <string>
#include <utility>

namespace
{

/// Only exp-server reads these members. Marks them as known, so that the strict check still reports
/// a misspelled one.
auto leave_to_server( const JsonObject &jo,
                      const std::initializer_list<const char *> names ) -> void
{
    std::ranges::for_each( names, [&]( const auto * name ) {
        if( jo.has_member( name ) ) { jo.get_raw( name ); }
    } );
}

constexpr auto server_region_members = {
    "river_scale", "isolated_city", "overmap_forest_settings", "overmap_feature_flag_settings",
    "field_coverage", "forest_mapgen_settings", "overmap_lake_settings"
};
constexpr auto server_city_members = {
    "city_size", "city_spacing", "shop_radius", "shop_sigma", "apartment_radius", "apartment_sigma",
    "park_radius", "park_sigma"
};

} // namespace

static void load_forest_trail_settings( const JsonObject &jo,
                                        forest_trail_settings &forest_trail_settings,
                                        const bool strict, const bool overlay )
{
    if( !jo.has_object( "forest_trail_settings" ) ) {
        if( strict ) {
            jo.throw_error( "\"forest_trail_settings\": { … } required for default" );
        }
    } else {
        JsonObject forest_trail_settings_jo = jo.get_object( "forest_trail_settings" );
        leave_to_server( forest_trail_settings_jo, {
            "chance", "border_point_chance", "minimum_forest_size", "random_point_min",
            "random_point_max", "random_point_size_scalar", "trailhead_chance", "trailhead_road_distance",
            "trail_center_variance", "trail_width_offset_min", "trail_width_offset_max",
            "clear_trail_terrain", "trail_terrain"
        } );
        if( !forest_trail_settings_jo.has_object( "trailheads" ) ) {
            if( !overlay ) {
                forest_trail_settings_jo.throw_error( "trailheads required" );
            }
        } else {
            for( const JsonMember member : forest_trail_settings_jo.get_object( "trailheads" ) ) {
                if( member.is_comment() ) {
                    continue;
                }
                forest_trail_settings.trailheads.add( overmap_special_id( member.name() ), member.get_int() );
            }
        }
    }
}

static void load_region_terrain_and_furniture_settings( const JsonObject &jo,
        region_terrain_and_furniture_settings &region_terrain_and_furniture_settings,
        const bool strict, const bool overlay )
{
    if( !jo.has_object( "region_terrain_and_furniture" ) ) {
        if( strict ) {
            jo.throw_error( "\"region_terrain_and_furniture\": { … } required for default" );
        }
    } else {
        JsonObject region_terrain_and_furniture_settings_jo =
            jo.get_object( "region_terrain_and_furniture" );

        if( !region_terrain_and_furniture_settings_jo.has_object( "terrain" ) ) {
            if( !overlay ) {
                region_terrain_and_furniture_settings_jo.throw_error( "terrain required" );
            }
        } else {
            for( const JsonMember region : region_terrain_and_furniture_settings_jo.get_object( "terrain" ) ) {
                if( region.is_comment() ) {
                    continue;
                }
                for( const JsonMember terrain : region.get_object() ) {
                    if( terrain.is_comment() ) {
                        continue;
                    }
                    region_terrain_and_furniture_settings.unfinalized_terrain[region.name()][terrain.name()] =
                        terrain.get_int();
                }
            }
        }

        if( !region_terrain_and_furniture_settings_jo.has_object( "furniture" ) ) {
            if( !overlay ) {
                region_terrain_and_furniture_settings_jo.throw_error( "furniture required" );
            }
        } else {
            for( const JsonMember template_furniture :
                 region_terrain_and_furniture_settings_jo.get_object( "furniture" ) ) {
                if( template_furniture.is_comment() ) {
                    continue;
                }
                for( const JsonMember furniture : template_furniture.get_object() ) {
                    if( furniture.is_comment() ) {
                        continue;
                    }
                    region_terrain_and_furniture_settings.unfinalized_furniture[template_furniture.name()][furniture.name()]
                        = furniture.get_int();
                }
            }
        }
    }
}

void load_region_settings( const JsonObject &jo )
{
    leave_to_server( jo, server_region_members );
    regional_settings new_region;
    if( !jo.read( "id", new_region.id ) ) {
        jo.throw_error( "No 'id' field." );
    }
    bool strict = new_region.id == "default";
    if( !jo.read( "default_oter", new_region.default_oter ) && strict ) {
        jo.throw_error( "default_oter required for default ( though it should probably remain 'field' )" );
    }
    if( jo.has_array( "default_groundcover" ) ) {
        new_region.default_groundcover_str.reset( new weighted_int_list<ter_str_id> );
        for( JsonArray inner : jo.get_array( "default_groundcover" ) ) {
            if( new_region.default_groundcover_str->add( ter_str_id( inner.get_string( 0 ) ),
                    inner.get_int( 1 ) ) == nullptr ) {
                jo.throw_error( "'default_groundcover' must be a weighted list: an array of pairs [ \"id\", weight ]" );
            }
        }
    } else if( strict ) {
        jo.throw_error( "Weighted list 'default_groundcover' required for 'default'" );
    }

    load_forest_trail_settings( jo, new_region.forest_trail, strict, false );

    if( !jo.has_object( "map_extras" ) ) {
        if( strict ) {
            jo.throw_error( "\"map_extras\": { … } required for default" );
        }
    } else {
        for( const JsonMember zone : jo.get_object( "map_extras" ) ) {
            if( zone.is_comment() ) {
                continue;
            }
            JsonObject zjo = zone.get_object();
            map_extras extras( 0 );

            if( !zjo.read( "chance", extras.chance ) && strict ) {
                zjo.throw_error( "chance required for default" );
            }

            if( !zjo.has_object( "extras" ) ) {
                if( strict ) {
                    zjo.throw_error( "\"extras\": { … } required for default" );
                }
            } else {
                for( const JsonMember member : zjo.get_object( "extras" ) ) {
                    if( member.is_comment() ) {
                        continue;
                    }
                    extras.values.add( member.name(), member.get_int() );
                }
            }

            new_region.region_extras[zone.name()] = extras;
        }
    }

    if( !jo.has_object( "city" ) ) {
        if( strict ) {
            jo.throw_error( "\"city\": { … } required for default" );
        }
    } else {
        JsonObject cjo = jo.get_object( "city" );
        leave_to_server( cjo, server_city_members );
        const auto load_building_types = [&jo, &cjo, strict]( const std::string & type,
        building_bin & dest ) {
            if( !cjo.has_object( type ) && strict ) {
                jo.throw_error( "city: \"" + type + "\": { … } required for default" );
            } else {
                for( const JsonMember member : cjo.get_object( type ) ) {
                    if( member.is_comment() ) {
                        continue;
                    }
                    dest.add( overmap_special_id( member.name() ), member.get_int() );
                }
            }
        };
        load_building_types( "houses", new_region.city_spec.houses );
        load_building_types( "urban_houses", new_region.city_spec.urban_houses );
        load_building_types( "shops", new_region.city_spec.shops );
        load_building_types( "urban_shops", new_region.city_spec.urban_shops );
        load_building_types( "parks", new_region.city_spec.parks );
        if( cjo.has_member( "finales" ) ) {
            load_building_types( "finales", new_region.city_spec.finales );
        }
    }

    auto base_weather = base_weather_id();
    if( !jo.read( "base_weather", base_weather ) ) {
        if( jo.has_object( "weather" ) ) {
            jo.show_warning( "Legacy inline region weather is deprecated; use base_weather instead. Falling back to the default base weather." );
            // Consume the removed inline form so old mods fall back cleanly.
            jo.get_object( "weather" );
            new_region.weather = base_weathers::get( base_weather_id( "default" ) );
        } else if( strict ) {
            jo.throw_error( "\"base_weather\" required for default" );
        }
    } else {
        new_region.weather = base_weathers::get( base_weather );
    }

    // Unclear if required. C++ uninitialized values now concern me.
    new_region.region_effects = {};
    for( const auto effect_type : all_enum_values<region_effect_type>() ) {
        new_region.region_effects[effect_type] = {};
    }

    if( jo.has_array( "effects" ) ) {
        JsonArray effects = jo.get_array( "effects" );
        for( JsonObject effect_object : effects ) {
            auto effect_type = region_effect_type::generic;
            efftype_id effect_id( effect_object.get_string( "effect_id" ) );
            int one_in = 0;
            if( effect_object.has_int( "one_in" ) ) {
                one_in = effect_object.get_int( "one_in" );
            }
            if( effect_object.has_string( "effect_type" ) ) {
                if( effect_object.get_string( "effect_type" ) == "generic" ) {
                    effect_type = region_effect_type::generic;
                } else if( effect_object.get_string( "effect_type" ) == "night_time" ) {
                    effect_type = region_effect_type::night_time;
                } else if( effect_object.get_string( "effect_type" ) == "sunlight" ) {
                    effect_type = region_effect_type::sunlight;
                } else if( effect_object.get_string( "effect_type" ) == "surface" ) {
                    effect_type = region_effect_type::surface;
                } else if( effect_object.get_string( "effect_type" ) == "underground" ) {
                    effect_type = region_effect_type::underground;
                } else if( effect_object.get_string( "effect_type" ) == "underwater" ) {
                    effect_type = region_effect_type::underwater;
                } else if( effect_object.get_string( "effect_type" ) == "sleep" ) {
                    effect_type = region_effect_type::sleep;
                } else {
                    debugmsg( "Unknown effect type: %s", effect_object.get_string( "effect_type" ) );
                }
            }
            std::pair<efftype_id, int> effect( effect_id, one_in );
            new_region.region_effects[effect_type].emplace_back( effect );
        }
    }

    load_region_terrain_and_furniture_settings( jo, new_region.region_terrain_and_furniture, strict,
            false );

    jo.read( "display_oter", new_region.display_oter );

    region_settings_map[new_region.id] = new_region;
}

void reset_region_settings()
{
    region_settings_map.clear();
}

/*
 Entry point for parsing "region_overlay" json objects.
 Will loop through and apply the overlay to each of the overlay's regions.
 */
void load_region_overlay( const JsonObject &jo )
{
    if( jo.has_array( "regions" ) ) {
        JsonArray regions = jo.get_array( "regions" );
        for( const std::string regionid : regions ) {
            if( regionid == "all" ) {
                if( regions.size() != 1 ) {
                    jo.throw_error( "regions: More than one region is not allowed when \"all\" is used" );
                }

                for( auto &itr : region_settings_map ) {
                    apply_region_overlay( jo, itr.second );
                }
            } else {
                auto itr = region_settings_map.find( regionid );
                if( itr == region_settings_map.end() ) {
                    jo.throw_error( "region: " + regionid + " not found in region_settings_map" );
                } else {
                    apply_region_overlay( jo, itr->second );
                }
            }
        }
    } else {
        jo.throw_error( "\"regions\" is required and must be an array" );
    }
}

void apply_region_overlay( const JsonObject &jo, regional_settings &region )
{
    leave_to_server( jo, server_region_members );
    auto base_weather = base_weather_id();
    if( jo.read( "base_weather", base_weather ) ) {
        region.weather = base_weathers::get( base_weather );
    } else if( jo.has_object( "weather" ) ) {
        show_warning_at_json_loc( jo.get_source_location(),
                                  "Legacy inline region overlay weather is deprecated; use base_weather instead. Keeping the current region weather." );
        // Consume the removed inline form so old overlays retain their current weather.
        jo.get_object( "weather" );
    }
    jo.read( "default_oter", region.default_oter );
    if( jo.has_array( "default_groundcover" ) ) {
        region.default_groundcover_str.reset( new weighted_int_list<ter_str_id> );
        for( JsonArray inner : jo.get_array( "default_groundcover" ) ) {
            if( region.default_groundcover_str->add( ter_str_id( inner.get_string( 0 ) ),
                    inner.get_int( 1 ) ) == nullptr ) {
                jo.throw_error( "'default_groundcover' must be a weighted list: an array of pairs [ \"id\", weight ]" );
            }
        }
    }

    load_forest_trail_settings( jo, region.forest_trail, false, true );

    for( const JsonMember zone : jo.get_object( "map_extras" ) ) {
        if( zone.is_comment() ) {
            continue;
        }
        JsonObject zonejo = zone.get_object();

        int tmpval = 0;
        if( zonejo.read( "chance", tmpval ) ) {
            region.region_extras[zone.name()].chance = tmpval;
        }

        for( const JsonMember member : zonejo.get_object( "extras" ) ) {
            if( member.is_comment() ) {
                continue;
            }
            region.region_extras[zone.name()].values.add_or_replace( member.name(), member.get_int() );
        }
    }

    JsonObject cityjo = jo.get_object( "city" );
    leave_to_server( cityjo, server_city_members );

    const auto load_building_types = [&cityjo]( const std::string & type, building_bin & dest ) {
        for( const JsonMember member : cityjo.get_object( type ) ) {
            if( member.is_comment() ) {
                continue;
            }
            dest.add( overmap_special_id( member.name() ), member.get_int() );
        }
    };
    load_building_types( "houses", region.city_spec.houses );
    load_building_types( "urban_houses", region.city_spec.urban_houses );
    load_building_types( "shops", region.city_spec.shops );
    load_building_types( "urban_shops", region.city_spec.urban_shops );
    load_building_types( "parks", region.city_spec.parks );
    if( cityjo.has_member( "finales" ) ) {
        load_building_types( "finales", region.city_spec.finales );
    }

    load_region_terrain_and_furniture_settings( jo, region.region_terrain_and_furniture, false, true );

    jo.read( "display_oter", region.display_oter );
}

void forest_trail_settings::finalize()
{
    trailheads.finalize();
}

void region_terrain_and_furniture_settings::finalize()
{
    for( auto const &template_pr : unfinalized_terrain ) {
        const ter_str_id template_tid( template_pr.first );
        if( !template_tid.is_valid() ) {
            debugmsg( "Tried to add invalid regional template terrain %s to region_terrain_and_furniture terrain.",
                      template_tid.c_str() );
            continue;
        }
        for( auto const &actual_pr : template_pr.second ) {
            const ter_str_id tid( actual_pr.first );
            if( !tid.is_valid() ) {
                debugmsg( "Tried to add invalid regional terrain %s to region_terrain_and_furniture terrain template %s.",
                          tid.c_str(), template_tid.c_str() );
                continue;
            }
            terrain[template_tid.id()].add( tid.id(), actual_pr.second );
        }
    }

    for( auto const &template_pr : unfinalized_furniture ) {
        const furn_str_id template_fid( template_pr.first );
        if( !template_fid.is_valid() ) {
            debugmsg( "Tried to add invalid regional template furniture %s to region_terrain_and_furniture furniture.",
                      template_fid.c_str() );
            continue;
        }
        for( auto const &actual_pr : template_pr.second ) {
            const furn_str_id fid( actual_pr.first );
            if( !fid.is_valid() ) {
                debugmsg( "Tried to add invalid regional furniture %s to region_terrain_and_furniture furniture template %s.",
                          fid.c_str(), template_fid.c_str() );
                continue;
            }
            furniture[template_fid.id()].add( fid.id(), actual_pr.second );
        }
    }
}

ter_id region_terrain_and_furniture_settings::resolve( const ter_id &tid ) const
{
    ter_id result = tid;
    auto region_list = terrain.find( result );
    while( region_list != terrain.end() ) {
        result = *region_list->second.pick();
        region_list = terrain.find( result );
    }
    return result;
}

furn_id region_terrain_and_furniture_settings::resolve( const furn_id &fid ) const
{
    furn_id result = fid;
    auto region_list = furniture.find( result );
    while( region_list != furniture.end() ) {
        result = *region_list->second.pick();
        region_list = furniture.find( result );
    }
    return result;
}

void regional_settings::finalize()
{
    if( default_groundcover_str != nullptr ) {
        for( const auto &pr : *default_groundcover_str ) {
            default_groundcover.add( pr.obj.id(), pr.weight );
        }

        default_groundcover_str.reset();
        city_spec.finalize();
        forest_trail.finalize();
        region_terrain_and_furniture.finalize();
        get_options().add_value( "DEFAULT_REGION", id, no_translation( id ) );
    }
}

void city_settings::finalize()
{
    houses.finalize();
    urban_houses.finalize();
    shops.finalize();
    urban_shops.finalize();
    parks.finalize();
    if( !finales.unfinalized_buildings.empty() ) {
        finales.finalize();
    }
}

void building_bin::add( const overmap_special_id &building, int weight )
{
    if( finalized ) {
        debugmsg( "Tried to add special %s to a finalized building bin", building.c_str() );
        return;
    }

    unfinalized_buildings[ building ] = weight;
}

void building_bin::clear()
{
    finalized = false;
    unfinalized_buildings.clear();
    all.clear();
}

void building_bin::finalize()
{
    if( finalized ) {
        debugmsg( "Tried to finalize a finalized bin (that's a code-side error which can't be fixed with jsons)" );
        return;
    }
    for( const std::pair<const overmap_special_id, int> &pr : unfinalized_buildings ) {
        if( !pr.first.is_valid() ) {
            // First, try to convert oter to special
            oter_type_str_id converted_id( pr.first.str() );
            if( !converted_id.is_valid() ) {
                debugmsg( "Tried to add city building %s, but it is neither a special nor a terrain type",
                          pr.first.c_str() );
                continue;
            } else {
                all.emplace_back( pr.first.str() );
            }
            overmap_specials::create_building_from( converted_id );
        }
    }

    finalized = true;
}

void check_regional_settings()
{
    for( auto const& [region_id, region] : region_settings_map ) {
        consistency_report rep;

        for( auto const& [extras_group, extras] : region.region_extras ) {
            for( auto const& [extra_id, extra_weight] : extras.values ) {
                string_id<map_extra> id( extra_id );
                if( !id.is_valid() ) {
                    rep.warn( "defines unknown map extra '%s'", id );
                }
            }
        }

        if( !rep.is_empty() ) {
            debugmsg( rep.format( "region_settings", region_id ) );
        }
    }
}
