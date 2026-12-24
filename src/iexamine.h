#pragma once

#include <list>
#include <optional>
#include <string>
#include <tuple>
#include <vector>

#include "calendar.h"
#include "coordinates.h"
#include "itype.h"
#include "ret_val.h"
#include "type_id.h"

class item;
struct map_data_common_t;
class player;

using seed_tuple = std::tuple<itype_id, std::string, int>;

namespace iexamine
{


void none( player &p, const tripoint_bub_ms &examp );

void gaspump( player &p, const tripoint_bub_ms &examp );
void vending( player &p, const tripoint_bub_ms &examp );
void toilet( player &p, const tripoint_bub_ms &examp );
auto fluid_grid_fixture( player &p, const tripoint_bub_ms &examp ) -> void;
void elevator( player &p, const tripoint_bub_ms &examp );
void rubble( player &p, const tripoint_bub_ms &examp );
void deployed_furniture( player &p, const tripoint_bub_ms &pos );
void safe( player &p, const tripoint_bub_ms &examp );
void gunsafe_el( player &p, const tripoint_bub_ms &examp );
void locked_object( player &p, const tripoint_bub_ms &examp );
void locked_object_pickable( player &p, const tripoint_bub_ms &examp );
void transform( player &p, const tripoint_bub_ms &pos );
void water_source( player &p, const tripoint_bub_ms &examp );
void clean_water_source( player &, const tripoint_bub_ms &examp );
void liquid_source( player &p, const tripoint_bub_ms &examp );
auto lua_examine( player &p, const tripoint_bub_ms &examp ) -> void;
void autoclave_empty( player &p, const tripoint_bub_ms & );
void fireplace( player &p, const tripoint_bub_ms &examp );
void keg( player &p, const tripoint_bub_ms &examp );
void reload_furniture( player &p, const tripoint_bub_ms &examp );
void use_furn_fake_item( player &p, const tripoint_bub_ms &examp );
void pay_gas( player &p, const tripoint_bub_ms &examp );
void translocator( player &p, const tripoint_bub_ms &examp );
void workbench( player &p, const tripoint_bub_ms &examp );
void dimensional_portal( player &p, const tripoint_bub_ms &examp );
void migo_nerve_cluster( player &p, const tripoint_bub_ms &examp );
void multicooker( player &p, const tripoint_bub_ms &pos );
void enchanter( player &p, const tripoint_bub_ms &pos );

detached_ptr<item> pour_into_keg( const tripoint_bub_ms &pos, detached_ptr<item> &&liquid );
std::optional<tripoint_bub_ms> getGasPumpByNumber( const tripoint_bub_ms &p, int number );
bool toPumpFuel( const tripoint_bub_ms &src, const tripoint_bub_ms &dst, int units );
/// Moves all fuel of the nearest tank to the pump that the player chose at the station's console.
/// Nothing if there is no tank, else whether it worked.
auto route_station_fuel( const tripoint_bub_ms &pos ) -> std::optional<bool>;
std::optional<tripoint_bub_ms> getNearFilledGasTank( const tripoint_bub_ms &center,
        int &gas_units );

bool has_keg( const tripoint_bub_ms &pos );

std::vector<detached_ptr<item>> get_harvest_items( const itype &type, int plant_count,
                             int seed_count, bool byproducts );

// Planting functions
std::vector<seed_tuple> get_seed_entries( const std::vector<item *> &seed_inv );
int query_seed( const std::vector<seed_tuple> &seed_entries, int min_req = 1 );
void plant_seed( player &p, const tripoint_bub_ms &examp, const itype_id &seed_id );
void harvest_plant( player &p, const tripoint_bub_ms &examp, bool from_activity = false );
void fertilize_plant( player &p, const tripoint_bub_ms &tile, const itype_id &fertilizer );
itype_id choose_fertilizer( player &p, const std::string &pname, bool ask_player );
ret_val<bool> can_fertilize( player &p, const tripoint_bub_ms &tile, const itype_id &fertilizer );

/// Starts to hack the lock on a tile with a tool or a bionic. Returns whether it started.
auto try_start_hacking( player &p, const tripoint_bub_ms &examp ) -> bool;

void power_portal( player &p, const tripoint_bub_ms &examp );
/** Generic dimensional portal (portal_tile active tile). */
void portal( player &p, const tripoint_bub_ms &examp );

} //namespace iexamine

using iexamine_function = void ( * )( player &, const tripoint_bub_ms & );
namespace iexamine
{
/// Whether examining `tile` runs the action of this name, written in C++ or in Lua.
auto has_action( const map_data_common_t &tile, const std::string &name ) -> bool;
} // namespace iexamine
iexamine_function iexamine_function_from_string( const std::string &function_name );
