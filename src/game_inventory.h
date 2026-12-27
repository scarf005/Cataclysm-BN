#pragma once

#include <functional>
#include <list>
#include <map>
#include <string>
#include <utility>
#include <vector>
#include <optional>

#include "coordinates.h"
#include "item_handling_util.h"
#include "pickup_token.h"

struct tripoint;

class avatar;
class item;
class player;
class Character;

using item_filter = std::function<bool( const item & )>;

namespace game_menus
{

namespace inv
{
// item selector for all items in @you's inventory.
item *titled_menu( avatar &you, const std::string &title,
                   const std::string &none_message = "" );
// item selector for items in @you's inventory with a filter
item *titled_filter_menu( const item_filter &filter, avatar &you,
                          const std::string &title, const std::string &none_message = "", int radius = -1 );

/**
* @name Customized inventory menus
*
* The functions here execute customized inventory menus for specific game situations.
* Each menu displays only related inventory (or nearby) items along with context dependent information.
* More functions will follow. TODO: update all 'inv_for...()' functions to return @ref item_location instead of
* plain int and move them here.
* @return Either location of the selected item or null location if none was selected.
*/
/*@{*/

void common( avatar &you );
void compare( player &p, const std::optional<tripoint_rel_ms> &offset );
void compare( const item &left, const item &right );
/** Assign (or reassign from existing) letter to item in character's inventory. */
void reassign_letter( Character &who, item &it, int invlet );
/** Prompt to assign (or clear) letter to item in character's inventory. */
void prompt_reassign_letter( Character &who, item &it );
void swap_letters( player &p );

/**
 * Select items to drop.
 * @return A list of pairs of item_location, quantity.
 */
drop_locations multidrop( player &p );
std::vector<pickup::pick_drop_selection> pickup_from_tile( player &p,
        const tripoint_bub_ms &target );
std::vector<pickup::pick_drop_selection> pickup_nearby( player &p );

/** Consuming an item. */
item *consume( player &p );
/** Consuming a food item via a custom menu. */
item *consume_food( player &p );
/** Consuming a drink item via a custom menu. */
item *consume_drink( player &p );
/** Consuming a medication item via a custom menu. */
item *consume_meds( player &p );
/** Choosing a container for liquid. */
item *container_for( avatar &you, const item &liquid, int radius = 0 );
/** Item disassembling menu. */
item *disassemble( player &p );
/** Gunmod installation menu. */
item *gun_to_modify( player &p, const item &gunmod );
/** Book reading menu. */
item *read( player &pl );
/** Menu for stealing stuff. */
item *steal( avatar &you, player &victim );
/** Item activation menu. */
item *use( avatar &you );
/** Item wielding/unwielding menu. */
item *wield( avatar &you );
/** Item wielding/unwielding menu. */
item *holster( player &p, item &holster );
/// What a menu of given items shows.
struct listed_menu_options {
    /// The items to show, each with the reason why it cannot be chosen, or an empty text.
    std::map<const item *, std::string> denials;
    std::string title;
    std::string hint = {};
    /// Shown instead of the menu if there is no such item.
    std::string none_message = {};
    /// How far away items may lie. With -1, only items that the character has.
    int radius = -1;
    /// Whether to show how much damage each item does.
    bool weapon_columns = false;
};
/// Lets the player choose one of the given items. Returns nullptr if the player chooses none.
auto listed_menu( player &p, const listed_menu_options &opts ) -> item *; // *NOPAD*
/** Choose item to wear. */
item *wear( player &p );
/** Choose item to take off. */
item *take_off( avatar &you );
/** Item cut up menu. */
item *salvage( player &p );
/// The tool supplies a filter and the four columns of the repair menu.
struct repair_menu {
    item_filter show;
    std::function < auto( const item & ) -> std::vector<std::string >> columns;
    std::string hint;
    std::string none;
};
auto repair( player &p, const repair_menu &menu ) -> item *; // *NOPAD*
/** Bionic install menu. */
item *install_bionic( player &p, player &patient, bool surgeon = false );
/** Bionic uninstall menu. */
item *uninstall_bionic( player &p, player &patient );
/**Autoclave sterilize menu*/
item *sterilize_cbm( player &p );
/*@}*/

} // namespace inv

} // namespace game_menus


