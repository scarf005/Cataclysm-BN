#pragma once

/// Parts of loading the tileset that loading a world runs ahead of the tileset step proper.
/// Only available in builds with tiles; they do nothing while tiles are not in use.
namespace tileset_loading
{

/// Starts loading the tilesets in use (TILES and OVERMAP_TILES) on worker threads, except a
/// tileset that is loaded already. With a dynamic atlas and at least two workers, the base phase
/// of the TILES tileset is loaded on a worker; otherwise only the tilesheet images are decoded
/// there. That work is picked up by the tileset load.
auto start_ahead() -> void;
/// Waits for the work started ahead and drops what no tileset picked up.
auto discard_ahead() -> void;
/// Loads the tileset for the active world. load_tileset() then finds it loaded.
auto load_for_active_world() -> void;

} // namespace tileset_loading
