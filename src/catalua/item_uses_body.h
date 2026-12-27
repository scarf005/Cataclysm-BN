#pragma once

#include "catalua_sol_fwd.h"

struct use_function;

/// What the item uses for doses, implants, gun parts, inscriptions and sewing need.
namespace cata::item_uses_body {

/// What an NPC needs to know about a medicine while searching an inventory.
struct treatment {
    bool safe = false;
    bool bandage = false;
    bool disinfect = false;
    bool bleed = false;
    bool bite = false;
    bool infect = false;
};

auto describe(const use_function& use) -> treatment;

/// Adds methods to types that are registered already.
auto reg_methods(sol::state& lua) -> void;

} // namespace cata::item_uses_body
