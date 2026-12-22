#pragma once

// Maximum move cost when handling an item.
static constexpr auto MAX_HANDLING_COST = 400;
// Move cost of accessing an item in inventory.
static constexpr auto INVENTORY_HANDLING_PENALTY = 100;
// Move cost of accessing an item lying on the map. TODO: Less if player is crouching.
static constexpr auto MAP_HANDLING_PENALTY = 80;
// Move cost of accessing an item lying on a vehicle.
static constexpr auto VEHICLE_HANDLING_PENALTY = 80;

// The maximum level recoil will ever reach.
// This corresponds to the level of accuracy of a "snap" or "hip" shot.
constexpr auto MAX_RECOIL = 3000.0;
