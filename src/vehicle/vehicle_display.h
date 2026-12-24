#pragma once

#include "type_id.h"

#include <optional>
#include <string>

class vehicle;

/// A part as the native part list prints it: the name with its contents, between the marks of its
/// layer.
struct part_list_label {
    std::string name;
    std::string open;
    std::string close;
};

/// `detail`: fuel stores name their contents' amount.
auto part_list_label_of(const vehicle& veh, int part, bool detail) -> part_list_label;

/// Which way a fuel's amount is going, and when it gets there at this rate.
struct fuel_trend {
    std::string label;
    bool filling = false;
};

/// None while the amount of `fuel_type` in `veh` holds still.
auto fuel_trend_of(const vehicle& veh, const itype_id& fuel_type) -> std::optional<fuel_trend>;
