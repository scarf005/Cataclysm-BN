#pragma once

#include <optional>
#include <string>

class avatar;
class item;

/// What the native item lists say about an action of the item menu (`examine_item_menu`), so that
/// every menu of an item refuses the same things in the same words.
namespace item_menu {

struct verdict {
    /// Whether the native list of the action holds the item at all.
    bool listed = false;
    /// Why the list does not let the item be chosen; empty when it does.
    std::string denial = {};
};

/// The verdict of the native list that the INVENTORY_ITEM action `action` has, such as "Read" for
/// READ; none for an action without such a list.
auto verdict_of(avatar& you, const std::string& action, const item& it) -> std::optional<verdict>;

/// Why `it` cannot be reloaded now, as the native reload says it; none when it can.
auto reload_refusal(const avatar& you, item& it) -> std::optional<std::string>;

/// Takes `it` in hand or inventory for a use, as choosing it from the native use list does, unless
/// it can be used from where it lies. Returns the item to use, which obtaining may have replaced.
auto take_for_use(avatar& you, item& it) -> item&;

/// Shows the native description of `it` until a key closes it.
auto show_info(const item& it) -> void;

} // namespace item_menu
