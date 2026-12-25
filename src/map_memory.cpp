#include "map_memory.h"

#include "cuboid_rectangle.h"
#include "debug.h"
#include "filesystem.h"
#include "fstream_utils.h"
#include "game.h"
#include "game/map_constants.h"
#include "math/line.h"
#include "map/map.h"
#include "translations.h"
#include "world.h"

#include <algorithm>
#include <chrono>
#include <exception>
#include <mutex>
#include <optional>
#include <ranges>
#include <utility>

const memorized_terrain_tile mm_submap::default_tile { "", 0, 0 };
const int mm_submap::default_symbol = 0;

namespace
{
auto edit_count = std::uint64_t { 0 };
auto owner_count = std::uint64_t { 0 };

/// What could not be read since tell_unreadable() last spoke.
struct unreadable_regions {
    std::vector<std::string> names;
    /// The save still has one of them, see map_memory::unread.
    bool is_kept = false;
};
auto unreadable = unreadable_regions {};
auto unreadable_lock = std::mutex {};

auto note_unreadable( const tripoint_abs_mmr &reg, const std::exception &err ) -> void
{
    const auto is_kept = dynamic_cast<const damaged_document *>( &err ) == nullptr;
    const auto lock = std::lock_guard( unreadable_lock );
    unreadable.names.push_back( string_format( "(%d,%d,%d): %s", reg.x(), reg.y(), reg.z(),
                                err.what() ) );
    unreadable.is_kept |= is_kept;
}

/// Tell the player about it. The message waits for input, and the engine then sends the client a map, which
/// reads the map memory. So call this only when the memory is complete and nothing holds a lock.
auto tell_unreadable() -> void
{
    auto lost = unreadable_regions {};
    {
        const auto lock = std::lock_guard( unreadable_lock );
        std::swap( lost, unreadable );
    }
    if( !lost.names.empty() ) {
        debugmsg( "Failed to load %d memory map regions, the first of them %s%s", lost.names.size(),
                  lost.names.front(), lost.is_kept ?
                  "\nWhat you see there is not saved until they can be read.  Every save tries it again." : "" );
    }
}

//FIXME: This is to fix old (mid 2022) saves. It can be removed at some point.
auto temp_remove_open_air( const shared_ptr_fast<mm_submap> &sm ) -> void
{
    if( sm->is_empty() ) {
        return;
    }
    for( const auto sm_ms : submap_tiles() ) {
        const memorized_terrain_tile &t = sm->tile( sm_ms );

        if( !t.tile.empty() && ( t.tile == "t_open_air" || t.tile == "t_open_air_rooved" ||
                                 t.tile == "t_open_air_rooved_outside" ) ) {
            sm->set_tile( sm_ms, mm_submap::default_tile );
        }
    }
}

/// Returns nothing if the save does not have the region. Throws damaged_document if it is damaged, and
/// other exceptions if the read failed.
auto read_region( const tripoint_abs_mmr &reg ) -> std::optional<mm_region>
{
    auto region = mm_region {};
    const auto loader = [&]( JsonIn & jsin ) {
        region.deserialize( jsin );
    };
    if( !g->get_active_world()->read_player_mm_omt( reg, loader ) ) {
        return std::nullopt;
    }
    for( auto &column : region.submaps ) {
        std::ranges::for_each( column, temp_remove_open_air );
    }
    return region;
}

/// The parts of a submap that was read late, and of the memory that was used until then.
struct late_submap {
    const mm_submap &old;
    tripoint_abs_sm pos;
    const std::set<tripoint_abs_ms> &cleared;
};

/// Add what the memory lacks. A square that was seen or cleared since is as it is now. Only the ground
/// below it can come from the save. clear_memorized_tile() clears the ground as well, but its caller
/// memorizes the new ground right after.
auto add_older( mm_submap &sm, const late_submap &late ) -> void
{
    const auto &old = late.old;
    if( old.is_empty() ) {
        return;
    }
    for( const auto p : submap_tiles() ) {
        const auto is_newer = sm.tile( p ) != mm_submap::default_tile ||
                              sm.terrain_tile( p ) != mm_submap::default_tile ||
                              sm.symbol( p ) != mm_submap::default_symbol ||
                              late.cleared.contains( project_combine( late.pos, p ) );
        if( sm.terrain_tile( p ) == mm_submap::default_tile &&
            old.terrain_tile( p ) != mm_submap::default_tile ) {
            sm.set_terrain_tile( p, old.terrain_tile( p ) );
        }
        if( is_newer ) {
            continue;
        }
        if( old.tile( p ) != mm_submap::default_tile ) {
            sm.set_tile( p, old.tile( p ) );
        }
        if( old.symbol( p ) != mm_submap::default_symbol ) {
            sm.set_symbol( p, old.symbol( p ) );
        }
    }
}
} // namespace

auto mm_submap::edits() -> std::uint64_t { return edit_count; }
auto mm_submap::note_edit() -> void { ++edit_count; }

// MM_SIZE = g_mapsize * 2 (runtime; used inline where needed)

#define dbg(x) DebugLog((x),DC::MapMem)

mm_submap::mm_submap() = default;

mm_region::mm_region() : submaps {{ nullptr }} {}

bool mm_region::is_empty() const
{
    for( const auto &itt : submaps ) {
        for( const shared_ptr_fast<mm_submap> &it : itt ) {
            if( !it->is_empty() ) {
                return false;
            }
        }
    }
    return true;
}

map_memory::map_memory()
{
    replaced();
    clear_cache();
}

auto map_memory::revision() const -> memory_revision { return { .owner = owner, .edits = mm_submap::edits() }; }
auto map_memory::replaced() -> void { owner = ++owner_count; }

const memorized_terrain_tile &map_memory::get_tile( const tripoint_abs_ms &pos )
{
    const auto p = project_remain<coords::sm>( pos );
    const mm_submap &sm = get_submap( p.quotient_tripoint );
    return sm.tile( p.remainder );
}

bool map_memory::has_memory_for_autodrive( const tripoint_abs_ms &pos )
{
    // HACK: Map memory is not supposed to be used by ingame mechanics.
    //       It's just a graphical overlay, it memorizes tileset tiles and text symbols.
    //       Problem is, many cars' headlights won't cover every ground tile in front of them at night,
    //       and these dark tiles would be considered as possible obstacles.
    //       To work around it, we check for whether map memory has any data associated with the tile
    //       and then assume it's up to date, which works in 99% cases.
    //       Oh, and we don't want to use get_tile() and get_symbol() to avoid looking up the mm_submap twice.
    const auto p = project_remain<coords::sm>( pos );
    shared_ptr_fast<mm_submap> sm = fetch_submap( p.quotient_tripoint );
    return sm->tile( p.remainder ) != mm_submap::default_tile ||
           sm->terrain_tile( p.remainder ) != mm_submap::default_tile ||
           sm->symbol( p.remainder ) != mm_submap::default_symbol;
}

void map_memory::memorize_tile( const tripoint_abs_ms &pos, const std::string &ter,
                                const int subtile, const int rotation )
{
    const auto p = project_remain<coords::sm>( pos );
    mm_submap &sm = get_submap( p.quotient_tripoint );
    sm.set_tile( p.remainder, memorized_terrain_tile{ ter, subtile, rotation } );
}

int map_memory::get_symbol( const tripoint_abs_ms &pos )
{
    const auto p = project_remain<coords::sm>( pos );
    mm_submap &sm = get_submap( p.quotient_tripoint );
    return sm.symbol( p.remainder );
}

void map_memory::memorize_symbol( const tripoint_abs_ms &pos, const int symbol )
{
    const auto p = project_remain<coords::sm>( pos );
    mm_submap &sm = get_submap( p.quotient_tripoint );
    sm.set_symbol( p.remainder, symbol );
}

void map_memory::memorize_terrain_tile( const tripoint_abs_ms &pos, const std::string &ter,
                                        const int subtile, const int rotation )
{
    const auto p = project_remain<coords::sm>( pos );
    mm_submap &sm = get_submap( p.quotient_tripoint );
    sm.set_terrain_tile( p.remainder, memorized_terrain_tile{ ter, subtile, rotation } );
}

auto map_memory::get_terrain_tile( const tripoint_abs_ms &pos ) -> const memorized_terrain_tile
& // *NOPAD*
{
    const auto p = project_remain<coords::sm>( pos );
    mm_submap &sm = get_submap( p.quotient_tripoint );
    return sm.terrain_tile( p.remainder );
}

auto map_memory::note_cleared( const tripoint_abs_ms &pos ) -> void
{
    if( const auto region = unread.find( project_to<coords::mmr>( pos ) ); region != unread.end() ) {
        region->second.insert( pos );
    }
}

void map_memory::clear_memorized_overlay( const tripoint_abs_ms &pos )
{
    const auto p = project_remain<coords::sm>( pos );
    mm_submap &sm = get_submap( p.quotient_tripoint );
    note_cleared( pos );
    sm.set_symbol( p.remainder, mm_submap::default_symbol );
    sm.set_tile( p.remainder, mm_submap::default_tile );
}

void map_memory::clear_memorized_tile( const tripoint_abs_ms &pos )
{
    const auto p = project_remain<coords::sm>( pos );
    mm_submap &sm = get_submap( p.quotient_tripoint );
    note_cleared( pos );
    sm.set_symbol( p.remainder, mm_submap::default_symbol );
    sm.set_tile( p.remainder, mm_submap::default_tile );
    sm.set_terrain_tile( p.remainder, mm_submap::default_tile );
}

auto map_memory::remembers_submap( const tripoint_abs_sm &pos ) -> bool
{
    return !get_submap( pos ).is_empty();
}

auto map_memory::memorized_positions() const -> std::vector<tripoint_abs_ms>
{
    auto result = std::vector<tripoint_abs_ms> {};
    for( const auto &[sm_pos, sm] : submaps ) {
        if( !sm || sm->is_empty() ) { continue; }
        for( const auto y : std::views::iota( 0, SEEY ) ) {
            for( const auto x : std::views::iota( 0, SEEX ) ) {
                const auto local = point_sm_ms( x, y );
                if( sm->tile( local ) != mm_submap::default_tile ||
                    sm->terrain_tile( local ) != mm_submap::default_tile ||
                    sm->symbol( local ) != mm_submap::default_symbol ) {
                    result.push_back( project_combine( sm_pos, local ) );
                }
            }
        }
    }
    return result;
}

bool map_memory::prepare_region( const tripoint_abs_ms &p1, const tripoint_abs_ms &p2 )
{
    assert( p1.z() == p2.z() );
    assert( p1.x() <= p2.x() && p1.y() <= p2.y() );

    const auto sm_p1 = project_to<coords::sm>( p1 ) + point_north_west;
    const auto sm_p2 = project_to<coords::sm>( p2 ) + point_south_east;

    const auto sm_size = sm_p2.xy() - sm_p1.xy();
    inclusive_rectangle<point_abs_sm> rect( cache_pos.xy(), cache_pos.xy() + cache_size );
    if( rect.contains( sm_p1.xy() ) && rect.contains( sm_p2.xy() ) ) {
        return false;
    }

    dbg( DL::Info ) << "Preparing memory map for area: pos: " << sm_p1 << " size: " << sm_size;

    // A read can show a message, and the client gets a map meanwhile. So the old cache stays until then.
    auto fresh = std::vector<shared_ptr_fast<mm_submap>> {};
    fresh.reserve( sm_size.x() * sm_size.y() * ( OVERMAP_HEIGHT - -OVERMAP_DEPTH + 1 ) );

    for( int z = -OVERMAP_DEPTH; z <= OVERMAP_HEIGHT; z++ ) {
        for( int dy = 0; dy < sm_size.y(); dy++ ) {
            for( int dx = 0; dx < sm_size.x(); dx++ ) {
                fresh.push_back( fetch_submap( tripoint_abs_sm( sm_p1.xy(), z ) + point_rel_sm( dx, dy ) ) );
            }
        }
    }
    cache_pos = sm_p1;
    cache_size = sm_size;
    cached.swap( fresh );
    tell_unreadable();
    return true;
}

shared_ptr_fast<mm_submap> map_memory::fetch_submap( const tripoint_abs_sm &sm_pos )
{
    shared_ptr_fast<mm_submap> sm = find_submap( sm_pos );
    if( sm ) {
        return sm;
    }
    sm = load_submap( sm_pos );
    if( sm ) {
        return sm;
    }
    return allocate_submap( sm_pos );
}

shared_ptr_fast<mm_submap> map_memory::allocate_submap( const tripoint_abs_sm &sm_pos )
{
    // Since all save/load operations are done on regions of submaps,
    // we need to allocate the whole region at once.
    const auto reg = project_to<coords::mmr>( sm_pos );

    dbg( DL::Info ) << "Allocated mm_region " << reg << " [" << project_to<coords::sm>( reg ) << "]";

    for( size_t y = 0; y < MM_REG_SIZE; y++ ) {
        for( size_t x = 0; x < MM_REG_SIZE; x++ ) {
            const auto pos = project_combine( reg, point_mmr_sm( x, y ) );
            submaps.insert( std::make_pair( pos, make_shared_fast<mm_submap>() ) );
        }
    }

    return find_submap( sm_pos );
}

shared_ptr_fast<mm_submap> map_memory::find_submap( const tripoint_abs_sm &sm_pos )
{
    auto sm = submaps.find( sm_pos );
    if( sm == submaps.end() ) {
        return nullptr;
    } else {
        return sm->second;
    }
}

shared_ptr_fast<mm_submap> map_memory::load_submap( const tripoint_abs_sm &sm_pos )
{
    if( test_mode ) {
        return nullptr;
    }

    const auto reg = project_to<coords::mmr>( sm_pos );

    auto region = std::optional<mm_region> {};
    try {
        region = read_region( reg );
    } catch( const std::exception &err ) {
        note_unreadable( reg, err );
        // The server keeps a copy of a damaged region, so that one may be replaced. A message of this read
        // may have let another read put the region here.
        if( dynamic_cast<const damaged_document *>( &err ) == nullptr && !submaps.contains( sm_pos ) ) {
            unread.try_emplace( reg );
        }
        return nullptr;
    }
    if( !region ) {
        return nullptr;
    }

    dbg( DL::Info ) << "Loaded mm_region " << reg << " [" << project_to<coords::sm>( reg ) << "]";

    for( size_t y = 0; y < MM_REG_SIZE; y++ ) {
        for( size_t x = 0; x < MM_REG_SIZE; x++ ) {
            const auto pos = project_combine( reg, point_mmr_sm( x, y ) );
            submaps.insert( std::make_pair( pos, region->submaps[x][y] ) );
        }
    }

    // A message of the read may have let another read put the region here first.
    return find_submap( sm_pos );
}

mm_submap &map_memory::get_submap( const tripoint_abs_sm &sm_pos )
{
    // First, try fetching from cache.
    // If it's not in cache (or cache is absent), go the long way.
    if( cache_pos != tripoint_abs_sm::zero() ) {
        int zoffset = ( sm_pos.z() + OVERMAP_DEPTH ) * cache_size.y() * cache_size.x();
        const point_rel_sm idx = ( sm_pos - cache_pos ).xy();
        if( idx.x() > 0 && idx.y() > 0 && idx.x() < cache_size.x() && idx.y() < cache_size.y() ) {
            return *cached[idx.y() * cache_size.x() + idx.x() + zoffset];
        }
    }
    // The submaps count their owners without care for threads, so several threads may look one up
    // only one after the other. The submap itself stays where it is.
    static auto lookups = std::mutex {};
    auto *found = static_cast<mm_submap *>( nullptr );
    {
        const auto lock = std::lock_guard( lookups );
        found = fetch_submap( sm_pos ).get();
    }
    tell_unreadable();
    return *found;
}

void map_memory::load( const tripoint_abs_ms &pos )
{
    clear_cache();
    replaced();

    const int mm_size = g_mapsize * 2;
    const auto sm = project_to<coords::sm>( pos );
    const auto start = sm - tripoint( mm_size / 2, mm_size / 2, 0 );
    dbg( DL::Info ) << "[LOAD] Loading memory map around " << sm << ". Loading submaps within "
                    << start << "->" << start + tripoint( mm_size, mm_size, 0 );
    for( int dy = 0; dy < mm_size; dy++ ) {
        for( int dx = 0; dx < mm_size; dx++ ) {
            fetch_submap( start + tripoint( dx, dy, 0 ) );
        }
    }
    tell_unreadable();
    dbg( DL::Info ) << "[LOAD] Done.";
}

auto map_memory::read_unread() -> void
{
    // A locked database can make each read wait for seconds, and then the next save goes on.
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds( 1 );
    const auto regions = unread | std::views::keys | std::ranges::to<std::vector>();
    for( const auto &reg : regions ) {
        if( std::chrono::steady_clock::now() > deadline ) {
            return;
        }
        auto old = std::optional<mm_region> {};
        try {
            old = read_region( reg );
        } catch( const damaged_document &err ) {
            note_unreadable( reg, err );
        } catch( const std::exception &err ) {
            dbg( DL::Warn ) << "Map memory is still not readable: " << err.what();
            continue;
        }
        const auto waited = unread.extract( reg );
        if( !old || waited.empty() ) {
            continue;
        }
        for( size_t y = 0; y < MM_REG_SIZE; y++ ) {
            for( size_t x = 0; x < MM_REG_SIZE; x++ ) {
                const auto pos = project_combine( reg, point_mmr_sm( x, y ) );
                if( const auto sm = find_submap( pos ) ) {
                    add_older( *sm, { .old = *old->submaps[x][y], .pos = pos, .cleared = waited.mapped() } );
                }
            }
        }
    }
}

auto map_memory::save() -> bool
{
    read_unread();
    dbg( DL::Info ) << "N submaps to save: " << submaps.size();

    // Since mm_submaps are always allocated in regions,
    // we are certain that each region will be filled.
    std::map<tripoint_abs_mmr, mm_region> regions;
    for( auto &it : submaps ) {
        const auto reg = project_to<coords::mmr>( it.first );
        const auto within_reg = project_remain<coords::mmr>( it.first ).remainder;
        regions[reg].submaps[within_reg.x()][within_reg.y()] = it.second;
    }

    bool result = true;

    for( auto &it : regions ) {
        const auto &regp = it.first;
        mm_region &reg = it.second;
        if( !reg.is_empty() && !unread.contains( regp ) ) {
            const auto writer = [&]( std::ostream & fout ) -> void {
                fout << serialize_wrapper( [&]( JsonOut & jsout )
                {
                    reg.serialize( jsout );
                } );
            };

            const bool res = g->get_active_world()->write_player_mm_omt( regp, writer );
            result = result & res;
        }
    }

    dbg( DL::Info ) << "[SAVE] Done.";

    return result;
}

void map_memory::forget_far( const tripoint_abs_ms &pos )
{
    clear_cache();
    replaced();
    const auto center = project_to<coords::sm>( pos ).xy();
    const auto rect_keep = half_open_rectangle<point_abs_sm>( center - point( g_mapsize, g_mapsize ),
                           center + point( g_mapsize, g_mapsize ) );
    std::erase_if( submaps, [&]( const auto & entry ) {
        const auto start = project_to<coords::sm>( project_to<coords::mmr>( entry.first ) ).xy();
        const auto end = start + point_rel_sm( MM_REG_SIZE, MM_REG_SIZE );
        return !half_open_rectangle<point_abs_sm>( start, end ).overlaps( rect_keep );
    } );
    std::erase_if( unread, [&]( const auto & region ) {
        return !submaps.contains( project_to<coords::sm>( region.first ) );
    } );
    // The save itself may have found a damaged region.
    tell_unreadable();
}

void map_memory::clear()
{
    clear_cache();
    replaced();
    submaps.clear();
    unread.clear();
    dbg( DL::Info ) << "[CLEAR] Done.";
}

void map_memory::clear_cache()
{
    cached.clear();
    cache_pos = tripoint_abs_sm::zero();
    cache_size = point_rel_sm::zero();
}
