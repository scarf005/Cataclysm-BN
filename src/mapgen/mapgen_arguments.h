#pragma once

#include "coordinates.h"
#include "type_id.h"
#include "utils/cata_variant.h"

#include <optional>
#include <string>
#include <unordered_map>

class JsonIn;
class JsonOut;

/// Values for the parameters of map generation by name.
struct mapgen_arguments {
    std::unordered_map<std::string, cata_variant> map;

    void serialize(JsonOut&) const;
    void deserialize(JsonIn&);
};

/// A special on an overmap whose squares share mapgen arguments.
struct special_placement {
    overmap_special_id id;
    point_abs_om overmap;
    /// Its index in the storage of the overmap.
    int number = 0;
    /// Empty until the first of its squares has a map.
    std::optional<mapgen_arguments> args;
};
