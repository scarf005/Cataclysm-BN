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
struct furn_t;
struct map_data_common_t;
class player;

using seed_tuple = std::tuple<itype_id, std::string, int>;

namespace iexamine
{

void none( player &p, const tripoint_bub_ms &examp );

void deployed_furniture( player &p, const tripoint_bub_ms &pos );
auto lua_examine( player &p, const tripoint_bub_ms &examp ) -> void;
void autoclave_empty( player &p, const tripoint_bub_ms & );
void use_furn_fake_item( player &p, const tripoint_bub_ms &examp );
void workbench( player &p, const tripoint_bub_ms &examp );
void migo_nerve_cluster( player &p, const tripoint_bub_ms &examp );
void enchanter( player &p, const tripoint_bub_ms &pos );

detached_ptr<item> pour_into_keg( const tripoint_bub_ms &pos, detached_ptr<item> &&liquid );

/// How much a fluid grid tank can hold. Nothing if the furniture is none.
auto fluid_grid_tank_capacity( const furn_t &furn ) -> std::optional<units::volume>;
/// How much liquid the furniture on a tile can hold as a keg or tank.
auto get_keg_capacity( const tripoint_bub_ms &pos ) -> units::volume;
/// Asks the player before a liquid spoils the water of a grid. True at once if it does not.
auto confirm_fluid_grid_contamination( const tripoint_abs_omt &pos_abs_omt,
                                       const itype_id &liquid_type ) -> bool;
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
