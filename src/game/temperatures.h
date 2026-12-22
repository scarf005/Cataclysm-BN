#pragma once

#include "units_temperature.h"

// Temperature constants.
namespace temperatures {

/// Average annual temperature used for climate, weather and temperature calculation.
constexpr auto annual_average = 6_c;

// temperature at which something starts is considered HOT.
constexpr auto hot = 38_c;

// the "normal" temperature midpoint between cold and hot.
constexpr auto normal = 21_c;

// Temperature inside an active fridge
constexpr auto fridge = 2_c;

// Temperature at which things are considered "cold".
constexpr auto cold = 5_c;

// Temperature inside an active freezer.
constexpr auto freezer = -5_c;

// Temperature in which water freezes.
constexpr auto freezing = 0_c;

// Arbitrary constant for root cellar temperature
constexpr auto root_cellar = annual_average;
} // namespace temperatures
