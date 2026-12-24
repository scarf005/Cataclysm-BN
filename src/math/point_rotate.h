#pragma once

#include "coordinates.h"
#include "math/point.h"

/** works like rotate but for submaps. */
auto rotate_point_sm(const tripoint_bub_ms& p, const tripoint_bub_ms& orig, int turns)
    -> tripoint_bub_ms;

class overmapbuffer;
auto get_rot_turns(const tripoint_abs_omt& here, const tripoint_abs_omt& there, overmapbuffer& omb)
    -> int;
