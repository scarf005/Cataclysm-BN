#include "runtime_handlers.h"
#include "cursesdef.h"
#include "debug.h"
#include "init.h"
#include "game.h"
#include "map/mapbuffer.h"
#include "map/mapbuffer_registry.h"
#include "map/submap_load_manager.h"
#include "overmap/overmapbuffer.h"

[[ noreturn ]]
void exit_handler( int status )
{
    // A worker that still makes a map reads the data.
    submap_loader.drain_lazy_loads();
    DynamicDataLoader::get_instance().unload_data();
    deinitDebug();
    g.reset();
    // Items look themselves up in a static list when they die, so they must not outlive main.
    MAPBUFFER_REGISTRY.for_each( []( const dimension_id &, mapbuffer & buf ) { buf.clear(); } );
    for_each_overmapbuffer( []( const dimension_id &, overmapbuffer & buf ) { buf.clear(); } );
    catacurses::endwin();
    exit( status );
}
