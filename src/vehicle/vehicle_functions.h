#pragma once

#include "type_id.h"

class vehicle;
struct vehicle_part;

namespace vehicle_funcs {

/// Attempt to automatically reload a turret from vehicle cargo
///@param veh the vehicle containing the turret
///@param pt the turret part to reload
///@return true if reload was successful
auto try_autoload_turret(vehicle& veh, vehicle_part& pt) -> bool;

/// Process all autoloaders on the vehicle, reloading turrets at regular intervals
///@param veh the vehicle to process
void process_autoloaders(vehicle& veh);

/// One fuel choice of one engine in the "Control individual engines" menu.
struct engine_fuel_choice {
    /// Index into vehicle::engines.
    int engine = 0;
    itype_id fuel;
};

/// Check if the player can pick an engine fuel choice in the "Control individual engines" menu.
/// Returns true for the active choice, also without fuel, so the player can turn the engine off.
/// Returns true for an inactive choice only if the engine works and the vehicle has the fuel, or
/// the fuel does not run out (muscle, perpetual).
/// Example: an enabled gasoline engine with an empty tank gives true. The same engine gives false
/// when it is disabled.
auto can_select_engine_fuel(const vehicle& veh, const engine_fuel_choice& choice) -> bool;

/// Give the player remote control of the vehicle ("Take control of a vehicle" on a remote
/// vehicle controller). Stop the autopilot without brakes, to keep the current speed. Then start
/// the engines and turn on the cameras.
void start_remote_control(vehicle& veh);

} // namespace vehicle_funcs
