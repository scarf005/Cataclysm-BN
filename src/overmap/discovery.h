#pragma once

#include "coordinates.h"
#include "type_id.h"

#include <functional>
#include <map>
#include <optional>
#include <string>
#include <unordered_map>

class overmap;
class overmapbuffer;

/// The overmap squares that a character has seen. exp-server owns them, as it owns the notes.
namespace overmap_notes {

struct reveal_area {
    tripoint_abs_omt center;
    /// Half the side of the square, or the radius of the circle when distances are round.
    int radius = 0;
    /// Which terrain to show. All of it when empty.
    std::function<auto(const oter_id&)->bool> filter = {};
};

struct discovered {
    /// How many squares changed.
    int count = 0;
    /// Some changes are lost, because the server refused them or an overmap did not load. The
    /// player was told, but only once for each overmap when the game made the changes by itself.
    bool refused = false;
};

/// Collects what one step of the game shows or hides, and asks the server once for each overmap.
/// The overmaps change only when the server has agreed. Keep one only for the length of a step.
class discovery {
public:
    explicit discovery(overmapbuffer& overmaps);
    /// Commits what is left, also when an error ends the step early.
    ~discovery();
    discovery(const discovery&) = delete;
    auto operator=(const discovery&) -> discovery& = delete;

    /// As overmapbuffer::seen, with the changes that wait here.
    auto seen(const tripoint_abs_omt& p) -> bool;
    /// Show or hide a square. An unseen rock may turn into an ore vein at once, also when the
    /// caller hides it.
    auto set(const tripoint_abs_omt& p, bool seen) -> void;
    /// The same without ore, for modes that lay out a whole overmap.
    auto mark(const tripoint_abs_omt& p, bool seen) -> void;
    /// Show the unseen squares of an area. Returns false if there were none.
    auto reveal(const reveal_area& area) -> bool;
    /// Send the changes. The next ones start a new collection.
    auto commit() -> discovered;

private:
    struct region {
        /// Why the overmap takes no changes.
        std::optional<std::string> closed;
        /// Why a change that was wanted is lost.
        std::optional<std::string> refused;
        /// The new value of each square, by its index in the overmap.
        std::unordered_map<int, bool> squares;
    };
    struct square_change;

    auto change(const tripoint_abs_omt& p, const square_change& wanted) -> void;
    auto region_of(overmap& om) -> region&;

    overmapbuffer& overmaps;
    std::map<point_abs_om, region> regions;
};

} // namespace overmap_notes
