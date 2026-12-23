#include "map/scent_block.h"

scent_block::scent_block(const tripoint_bub_sm& sub, scent_map& scents)
    // NOLINTNEXTLINE(cata-use-named-point-constants)
    : origin(project_to<coords::ms>(sub) + point(-1, -1)),
      scents(scents),
      modification_count(0) {
    for (int x = 0; x < SEEX + 2; ++x) {
        for (int y = 0; y < SEEY + 2; ++y) { assignment[x][y] = {NONE, 0}; }
    }
}
