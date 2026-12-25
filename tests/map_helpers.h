#pragma once
#ifndef CATA_TESTS_MAP_HELPERS_H
#    define CATA_TESTS_MAP_HELPERS_H

#    include "cata_utility.h"
#    include "coordinates.h"
#    include "type_id.h"

#    include <string>

class monster;
class time_point;

/// A caller that rebuilds every cache of every level itself passes `later`, which saves a build.
enum class cache_build : int { now, later };

void wipe_map_terrain();
void wipe_map_terrain(cache_build build);
void clear_creatures();
void clear_npcs();
void clear_fields(int zlevel);
void clear_items(int zlevel);
void clear_map();
void clear_map(cache_build build);
/// Makes the open air above the ground the uniform submaps the game generates for it, as
/// `clear_map` leaves every square written to.
auto make_open_air_uniform() -> void;
void clear_overmap();
void put_player_underground();
auto move_player_out_of_the_way() -> void;
auto spawn_test_monster(const std::string& monster_type, const tripoint_bub_ms& start) -> monster&;
void clear_vehicles();
void build_test_map(const ter_id& terrain);
void build_water_test_map(const ter_id& surface, const ter_id& mid, const ter_id& bottom);
void set_time(const time_point& time);
/// Gives the map its size and place back at the end of the scope. Loading a save sizes the map to
/// the reality bubble, and a case can load one of another size. Declare it after the cleanup that
/// clears the state, so that the map is whole again when that runs.
[[nodiscard]] auto keep_map_size() -> on_out_of_scope;

#endif // CATA_TESTS_MAP_HELPERS_H
