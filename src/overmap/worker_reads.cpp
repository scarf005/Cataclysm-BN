#include "worker_reads.h"

#include "overmapbuffer.h"

auto prepare_worker_reads(overmapbuffer& buffer, const tripoint_abs_omt& pos) -> void {
    // What a worker reads for one square:
    // - 3 squares around: the monster density that mapgen sends to the server. The neighbours that
    //   the server gets and the levels above and below lie inside this.
    // A sign or graffiti also reads the cities of the saved overmaps around. mapgen_server stops
    // the worker if one of those is not in memory, so they are not loaded for every square. Placed
    // specials, their arguments, extras and fluid grids are in the square's own overmap.
    static constexpr auto terrain_reach = 3;
    for (const auto dx : {-terrain_reach, terrain_reach}) {
        for (const auto dy : {-terrain_reach, terrain_reach}) {
            buffer.get(project_to<coords::om>(pos.xy() + point_rel_omt(dx, dy)));
        }
    }
}
