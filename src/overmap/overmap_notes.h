#pragma once

#include "coordinates.h"
#include "type_id.h"
#include "utils/string_id.h"

#include <nlohmann/json.hpp>
#include <optional>
#include <span>
#include <string>

class map_extra;
struct map_layer;
class world;

/// exp-server owns what a character has seen of the open world: the notes, the marks, the land and
/// the map extras. It also writes the seen documents. An overmap keeps a copy for display and
/// questions, and changes it only with what an answer says.
namespace overmap_notes {

/// What one overmap keeps.
struct copy {
    const dimension_id& dimension;
    point_abs_om pos;
    /// All levels, the deepest first.
    std::span<map_layer> layers;
    /// The overmap did not load, so it is never saved.
    bool load_failed = false;
};

struct change_request {
    tripoint_om_omt at;
    /// `{"set": text}`, `{"danger": {"on": bool, "radius": integer}}` or `"delete"`.
    nlohmann::json change;
};

/// Take all of it for all levels from the server. Throws if it cannot read them.
auto read(const copy& notes) -> void;

/// Hold one around a change that a person asked for, so a refused one is shown to them. The game
/// makes the other changes by itself, some many times in one walk, and those are only logged.
class person_request {
public:
    person_request();
    ~person_request();
    person_request(const person_request&) = delete;
    auto operator=(const person_request&) -> person_request& = delete;

private:
    bool outer;
};

/// Ask the server for a change. A refused one leaves the copy as it was, and is shown to the player
/// if a person_request is held. Any thread may call it.
auto change(const copy& notes, const change_request& wanted) -> void;

struct extra_request {
    tripoint_om_omt at;
    /// Null takes the extra away.
    string_id<map_extra> id;
};

/// Ask the server to put a map extra on a square, or to take it away. A refused request leaves the
/// copy as it was. Returns whether the server accepted it. Game thread only: a map job leaves its
/// extras for the thread that takes the map.
auto place_extra(const copy& notes, const extra_request& wanted) -> bool;

/// Make the changed overmaps that the world has not got, at the start of a save of all overmaps. A
/// saved one that is not loaded stays so.
auto write_unsaved() -> void;

/// Ask the server to write the whole seen document of this character for one overmap with the open
/// save. The server has every field once this character has read them. Does nothing for an overmap
/// that was never read, or last for another character.
auto save_seen(const dimension_id& dimension, const point_abs_om& pos) -> void;

/// Ask for the seen documents that the changes of this character need and this save lacks, right
/// before its commit. The server refuses a save without them. A save of a part of the world lacks
/// them, and drawing the map during a save can show new land. The overmaps still count as changed:
/// the commit can fail, and the terrain can wait for the next save of all overmaps.
auto complete_save(const world& saving) -> void;

/// The documents of a character have a new name. Both names are as in a request.
auto rename_character(const std::string& from, const std::string& to) -> void;

/// A new game drops the overmaps of a failed start. Make the server forget the notes of this
/// character in `dimension` that are not saved.
auto discard(const dimension_id& dimension) -> void;

/// The server dropped its unsaved notes of one dimension, or of all with no argument.
auto forget_changed(const std::optional<dimension_id>& dimension = std::nullopt) -> void;

/// A change that a client asks for with `exp.overmap.note`.
struct client_change {
    /// Empty for the dimension of the player.
    std::string dimension;
    tripoint_abs_omt at;
    /// As in change_request.
    nlohmann::json change;
};

/// Make it as the overmap screen does. Gives the reason when nothing changed, and then shows the
/// player no message. Game thread only.
auto apply(const client_change& wanted) -> std::optional<std::string>;

/// exp-server gives a client the notes of one character in one dimension. Tell it whose, or
/// nobody's with no game loaded, when that has changed. Game thread only.
auto tell_viewer() -> void;

/// The world is about to close, so nobody plays in it any more.
auto forget_viewer(const world& closing) -> void;

} // namespace overmap_notes
