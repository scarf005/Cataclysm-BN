#pragma once

#include <set>

class map;
class vehicle;

/// Takes every vehicle off the lists and caches of the map. Reads none of them, because they can
/// have left the memory already.
auto forget_vehicles(map& here) -> void;

/// Takes only these vehicles off the lists and the cached tiles of the map. Reads none of them.
auto forget_vehicles(map& here, const std::set<vehicle*>& leaving) -> void;
