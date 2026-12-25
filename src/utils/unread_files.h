#pragma once

#include <iosfwd>
#include <optional>
#include <string>
#include <vector>

// Files that are there, but that the game could not read or make sense of, such as its settings
// while another program holds them. What the game has instead replaces such a file only beside a
// copy of it. exp-server does the same for the files of an open world.

auto note_unread_file(const std::string& path) -> void;
auto forget_unread_file(const std::string& path) -> void;
auto is_unread_file(const std::string& path) -> bool;

/// Call it before writing. Reads a noted file again and keeps a copy of it. Throws if it cannot.
auto keep_unread_file(const std::string& path) -> void;
/// Moves a damaged file to where keep_unread_file() would copy it, and returns that place. If it
/// cannot, the file stays and is noted.
auto set_aside_damaged_file(const std::string& path) -> std::optional<std::string>;

/// Call it after a reader of JSON. JsonIn::read() returns false at damage, and a reader that does
/// not look at that keeps an empty list. Throws if the text breaks off or the reader left some of
/// it.
auto check_read_to_end(std::istream& in, const std::string& path) -> void;

/// Tells the player why a world is not loaded. The engine ends after that if it was started for
/// this world, and exp-server then shows the end of what is on stderr as the reason.
auto tell_why_not_loaded(const std::string& reason, const std::vector<std::string>& files) -> void;
/// What goes to stderr. exp-server shows the last eight lines, and an error in the middle of a file
/// quotes several, so the names of the files come last.
auto reason_for_server(const std::string& reason, const std::vector<std::string>& files)
    -> std::string;

/// All of a file. Throws if it cannot be read to its end.
auto whole_file(const std::string& path) -> std::string;
