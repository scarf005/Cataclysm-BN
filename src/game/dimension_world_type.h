#pragma once

#include "type_id.h"

/// The world type of a dimension, also of one that nobody has entered yet. A portal, a power link
/// or the map screen can ask for overmaps of any dimension, wherever the player is.
auto world_type_of(const dimension_id& dimension) -> world_type_id;
