#include "runtime_handlers.h"
#include "cursesdef.h"
#include "debug.h"
#include "init.h"
#include "game.h"
#include "map/mapbuffer.h"
#include "map/mapbuffer_registry.h"
#include "map/submap_load_manager.h"
#include "overmap/overmapbuffer.h"
#include "worldfactory.h"

[[ noreturn ]]
void exit_handler( int status )
{
    // A worker that still makes a map reads the data.
    submap_loader.discard_lazy_loads();
    // Before the data goes: emptying the maps tells an open world, and nothing here would catch a
    // server that refuses. Not in the destructor of a global: this thread has no connection to the
    // server by then.
    if( world_generator ) {
        world_generator->set_active_world( nullptr );
    }
    DynamicDataLoader::get_instance().unload_data();
    deinitDebug();
    g.reset();
    // Items look themselves up in a static list when they die, so they must not outlive main.
    MAPBUFFER_REGISTRY.for_each( []( const dimension_id &, mapbuffer & buf ) { buf.clear(); } );
    for_each_overmapbuffer( []( const dimension_id &, overmapbuffer & buf ) { buf.clear(); } );
    catacurses::endwin();
    exit( status );
}
