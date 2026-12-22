#pragma once

#include "coordinates.h"

class mapgen_constructor;

/// The map extra "mx_grove": one kind of tree takes the place of all trees and shrubs. The Rust
/// server decides which. Returns false, with the ground unchanged, if there is no tree or no
/// answer.
auto mx_grove(mapgen_constructor& m, const tripoint_abs_omt& abs_omt) -> bool;
