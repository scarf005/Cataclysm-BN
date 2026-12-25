#pragma once

#include <string>

/// The name under which a file is given to the system. Windows takes no whole path of 260 UTF-16
/// units without the prefix `\\?\`, so a long one gets it. Elsewhere the path is unchanged.
auto long_path(const std::string& path) -> std::string;
