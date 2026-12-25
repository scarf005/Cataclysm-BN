#pragma once

#include <optional>
#include <string>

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

/// All of a file. Throws if it cannot be read to its end.
auto whole_file(const std::string& path) -> std::string;
