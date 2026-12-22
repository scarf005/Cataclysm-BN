#pragma once

#include "utils/detached_ptr.h"

class avatar;
class Character;
class item;

/// Whether `who` can put `thing` into the inventory with nothing to decide: it fits by volume and
/// spills nothing.
auto stores_without_choice(const Character& who, const item& thing) -> bool;

/// Puts `thing` into the inventory of `who` for the moves that takes, after it has spilled what an
/// open container holds. Returns `thing` when the player keeps it from spilling.
auto store_in_inventory(Character& who, detached_ptr<item>&& thing) -> detached_ptr<item>;

/// `Character::unwield` without its question of where to: the weapon goes into the inventory.
/// False, and nothing has changed, when something refuses that. Only for a weapon that
/// `stores_without_choice`.
auto stow_weapon(Character& who) -> bool;
