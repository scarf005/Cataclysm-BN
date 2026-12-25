#pragma once

class Character;
class monster;

namespace mount {

/// Both sides of a ride: `rider` sits on `ridden`, which is on the map.
auto join(Character& rider, monster& ridden) -> void;

/// Ends a ride: the rider left, or cannot share a square. `rider` may be gone.
/// A mech's gun leaves the rider with the mech.
auto part(Character* rider, monster& ridden) -> void;

} // namespace mount
