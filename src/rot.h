#pragma once

#include "coordinates.h"

#include <cstddef>
#include <vector>

enum class temperature_flag : int;

class map;
class item;
class vehicle;
class mapbuffer;

namespace rot
{

/// Asks once for all outdoor temperatures that the food in some submaps missed. While the object
/// lives, item::update_rot() takes them from here. Make it before mapbuffer::actualize_submap().
/// An item that it does not know asks for itself. Inside another batch it does nothing.
class weather_batch
{
    public:
        weather_batch( mapbuffer &buffer, const std::vector<tripoint_abs_sm> &submaps );
        weather_batch( const weather_batch & ) = delete;
        auto operator=( const weather_batch & ) -> weather_batch & = delete;
        ~weather_batch();
    private:
        bool outermost;
};

} // namespace rot

namespace rot::temp
{

struct tile_flags {
    bool root_cellar = false;
    bool fridge = false;
    bool freezer = false;
};

/** Resolve the rot temperature modifier for map terrain/furniture storage. */
auto for_tile( const tile_flags &flags ) -> temperature_flag;

// TODO: Move to item_location method?
auto for_location( const map &m, const item &loc ) -> temperature_flag;
auto for_part( const vehicle &veh, size_t part, bool engine_heater_is_on ) -> temperature_flag;
/** Like the above, reading the engine heater state from @p veh. */
auto for_part( const vehicle &veh, size_t part ) -> temperature_flag;
/** Whether a running engine of @p veh heats its cargo. */
auto engine_heater_is_on( const vehicle &veh ) -> bool;

} // namespace rot::temp

