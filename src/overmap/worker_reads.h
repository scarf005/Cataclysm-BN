#pragma once

#include "coordinates.h"

class overmapbuffer;

/// A mapgen worker asked for an overmap that is not there or not complete. It never reads or
/// generates one itself. Whoever runs the worker drops the work and does it again on the game
/// thread. It is not a std::exception, so that no handler of errors takes it for one.
struct overmap_not_ready {
    point_abs_om pos;
};

/// Call it on the game thread before a worker gets the square at `pos`. It loads or generates every
/// overmap that the worker can read for that square.
auto prepare_worker_reads(overmapbuffer& buffer, const tripoint_abs_omt& pos) -> void;
