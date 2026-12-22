#pragma once

#include <functional>
#include <optional>
#include <string>
#include <vector>

class avatar;
class item;

namespace examine_item_menu
{

enum class menu_pos_t {
    left,
    right
};

bool run(
    item &loc,
    const std::function<int()> &func_pos_x,
    const std::function<int()> &func_width,
    menu_pos_t menu_pos
);

/** Hint value used to decide action text color. */
enum class hint_rating : int {
    /** Item should display as gray (action impossible) */
    cant,
    /** Item should display as red (action impossible at the moment) */
    iffy,
    /** Item should display as green (action possible at the moment) */
    good,
    /** Item should display as bright red (kill list) */
    blood
};

/// One action the item menu offers.
struct menu_entry {
    /// Its id in the INVENTORY_ITEM input context.
    std::string action;
    hint_rating hint = hint_rating::good;
    /// Runs the action. Returns false when the menu it was chosen from stays open.
    std::function < auto() -> bool > on_select;
    /// A number the menu shows behind the name.
    std::optional<int> number = std::nullopt;
};

/// What the item menu offers for @p itm, in its order. The entries refer to both arguments.
auto menu_entries( avatar &you, item &itm ) -> std::vector<menu_entry>;

hint_rating rate_action_use( const avatar &you, const item &it );
hint_rating rate_action_read( const avatar &you, const item &it );
hint_rating rate_action_eat( const avatar &you, const item &it );
hint_rating rate_action_wear( const avatar &you, const item &it );
hint_rating rate_action_change_side( const avatar &you, const item &it );
hint_rating rate_action_takeoff( const avatar &you, const item &it );
hint_rating rate_action_unload( const avatar &you, const item &it );
hint_rating rate_action_reload( const avatar &you, const item &it );
hint_rating rate_action_mend( const avatar &you, const item &it );
// Needs non-const reference to validate crafting inventory
hint_rating rate_action_disassemble( avatar &you, const item &it );
hint_rating rate_action_salvage( avatar &you, const item &it );

} // namespace examine_item_menu


