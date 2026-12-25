#pragma once

#include <cstddef>
#include <string>

/// How much of the name of a character, world or template its files can have.
namespace file_name_limit {

/// A folder and what its file system takes. Windows counts UTF-16 units, the others bytes.
struct place {
    /// The whole path, with a separator at the end.
    std::string folder;
    std::size_t name;
    std::size_t path;
    bool utf16 = false;
};
auto on_disk(const std::string& folder) -> place;

/// The start of a name for which every file fits. That is all of a name that is short enough.
/// `world` is the folder of the world.
auto fitting_character(const std::string& name, const place& world) -> std::string;
auto fitting_world(const std::string& name, const place& saves) -> std::string;
auto fitting_template(const std::string& name, const place& templates) -> std::string;

struct memorial {
    std::string save_id;
    place memorials;
    place graveyard;
};
auto fitting_memorial(const std::string& name, const memorial& at) -> std::string;

/// Tells the player if not all of a name fits.
auto accepted(const std::string& name, const std::string& fitting) -> bool;
/// Whether a character of this world can be saved under the name. Tells the player if not.
auto character_accepted(const std::string& name, const std::string& world) -> bool;

} // namespace file_name_limit
