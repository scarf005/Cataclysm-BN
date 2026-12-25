#pragma once

class map;

/// Takes every vehicle off the lists and caches of the map. Reads none of them, because they can
/// have left the memory already.
auto forget_vehicles(map& here) -> void;
