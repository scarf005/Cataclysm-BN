#pragma once

#include "calendar.h"
#include "catalua_sol_fwd.h"
#include "coordinates.h"
#include "type_id.h"
#include <filesystem>
#include <iosfwd>
#include <memory>
#include <span>
#include <string>
#include <vector>

class avatar;
class addiction;
class Character;
class Creature;
class lua_monster_callback_actor;
class Item_factory;
class item;
class map;
class mapgen_constructor;
class monster;
class player;
class player_activity;
class world;

namespace cata
{
struct lua_state;
struct lua_state_deleter {
    void operator()( lua_state *state ) const;
};

bool has_lua();
int get_lua_api_version();
std::string get_lapi_version_string();
void startup_lua_test();
auto generate_lua_docs( const std::filesystem::path &script_path,
                        const std::filesystem::path &to ) -> bool;
void show_lua_console();
void reload_lua_code();
void debug_write_lua_backtrace( std::ostream &out );

bool save_world_lua_state( const world *world, const std::string &path );
bool load_world_lua_state( const world *world, const std::string &path );

std::unique_ptr<lua_state, lua_state_deleter> make_wrapped_state();

void init_global_state_tables( lua_state &state, const std::vector<mod_id> &modlist );
void set_mod_being_loaded( lua_state &state, const mod_id &mod );
void clear_mod_being_loaded( lua_state &state );
void run_mod_preload_script( lua_state &state, const mod_id &mod );
void run_mod_finalize_script( lua_state &state, const mod_id &mod );
void run_mod_main_script( lua_state &state, const mod_id &mod );
void run_on_game_load_hooks( lua_state &state );
void run_on_game_save_hooks( lua_state &state );
void run_on_every_x_hooks( lua_state &state );
/// Whether `game.examine_functions` has this name.
auto has_lua_examine( const std::string &callback_id ) -> bool;
auto run_lua_examine( const std::string &callback_id, player &who,
                      const tripoint_bub_ms &pos ) -> void;
/// Whether `game.itrap_functions` has a function for this `action` of a trap.
auto has_lua_trap( const std::string &action ) -> bool;
struct lua_trap_options {
    const std::string &action;
    /// Null if an item set the trap off.
    Creature *who;
    tripoint_bub_ms pos;
};
/// Returns whether the trap went off.
auto run_lua_trap( const lua_trap_options &opts ) -> bool;
/// Whether an examine action of Lua would do something here, by the function of the same name in
/// `game.examine_checks`. False if there is none.
auto can_run_lua_examine( const std::string &callback_id, player &who,
                          const tripoint_bub_ms &pos ) -> bool;
/// Whether `game.monster_death_functions` has a function with this id.
auto has_lua_death( const std::string &id ) -> bool;
/// Runs what a monster does when it dies.
auto run_lua_death( const std::string &id, monster &dying ) -> void;
struct lua_harvest_options {
    /// Name in `game.harvest_functions` (without the "lua:" prefix).
    std::string callback_id;
    player &who;
    const tripoint_bub_ms &pos;
    item &seed;
    /// True when a farm-zone activity harvests the plant.
    bool from_activity = false;
};
/// The callback replaces the hardcoded harvest and must replace the grown
/// plant furniture.
auto run_lua_harvest( const lua_harvest_options &opts ) -> void;
auto run_lua_addiction_withdrawal( const std::string &callback_id, Character &who,
                                   const addiction &add ) -> void;
/// Runs the `on_construction_complete` hooks, then `on_complete` from
/// `game.construction_functions[id]` if it is set for this construction.
auto run_lua_construction_complete( const construction_id &built, Character &who,
                                    const tripoint_abs_ms &pos ) -> void;
/// Whether `game.activity_functions` has a function with this key.
auto has_lua_activity_callback( const std::string &callback_id ) -> bool;
/// The callback given to `assign_lua_activity`, else the one that the activity type names in JSON.
auto get_lua_activity_on_finish( const player_activity &act ) -> std::string;
auto get_lua_activity_on_turn( const player_activity &act ) -> std::string;
/// Runs `on_turn` or `on_finish`. Returns true if the function did, which means for `on_finish` that
/// the activity goes on.
auto run_lua_activity_callback( const std::string &callback_id, player &who,
                                player_activity &act ) -> bool;
/// Lets the player choose what to do with these items, with the menu in `game.menu_functions[menu_id]`.
auto run_lua_item_menu( const std::string &menu_id, avatar &who,
                        const std::vector<item *> &items ) -> void;
auto get_lua_callback( lua_state &state, const std::string table_name,
                       const std::string &callback_id ) -> sol::protected_function;
void run_on_mapgen_postprocess_hooks( lua_state &state, mapgen_constructor &m,
                                      const tripoint_abs_omt &p,
                                      const time_point &when );

/** Single item passed to run_on_mapgen_postprocess_hooks_batch(). */
struct mapgen_hook_batch_item {
    tripoint_abs_omt omt_pos;
    time_point when;
    /// The hooks of this tile draw from an engine with this seed.
    unsigned int seed;
};

/**
 * Batch variant of run_on_mapgen_postprocess_hooks().
 *
 * Amortises Lua table allocation and hook-table lookup over the whole batch:
 * the params table is created once, params["map"] is set once (the pointer
     * remains valid while bind_existing_submaps() rebinds the underlying data),
 * and the hook table is resolved once.  The results table is omitted entirely
 * because on_mapgen_postprocess callers discard the return value.
 *
     * All items must belong to the same bound dimension of constructor.
     */
void run_on_mapgen_postprocess_hooks_batch( lua_state &state, mapgen_constructor &constructor,
        std::span<const mapgen_hook_batch_item> items );

/** Return true if at least one on_mapgen_postprocess hook is registered. */
bool has_mapgen_postprocess_hooks( lua_state &state );
void reg_lua_icallback_actors( lua_state &state, Item_factory &ifactory );
void resolve_extra_lua_callbacks();

} // namespace cata
