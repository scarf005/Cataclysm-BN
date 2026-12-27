#pragma once

#include <memory>
#include <set>
#include <string>
#include <vector>

#include "catalua/catalua_icallback_actor.h"
#include "explosion.h"
#include "game/handling_constants.h"
#include "iuse.h"
#include "type_id.h"
#include "units.h"

struct itype;

/// Some Lua uses also supply data to C++ callers, including map loading and monster attacks.
/// Keep the concrete type when the item factory copies the use for another item.
template<typename Actor, typename Base = lua_iuse_actor>
struct typed_lua_use : Base {
    using Base::Base;
    auto clone() const -> std::unique_ptr<iuse_actor> override {
        return std::make_unique<Actor>( static_cast<const Actor &>( *this ) );
    }
};

struct iuse_transform : typed_lua_use<iuse_transform> {
    using typed_lua_use::typed_lua_use;
    itype_id target;
    bool active = false;
    bool set_timer = false;
    int ammo_qty = -1;
    auto load( const JsonObject &obj ) -> void override;
};

struct delayed_transform_iuse : typed_lua_use<delayed_transform_iuse, iuse_transform> {
    using typed_lua_use::typed_lua_use;
    auto time_to_do( const item &it ) const -> int;
};

struct set_transform_iuse : typed_lua_use<set_transform_iuse, iuse_transform> {
    using typed_lua_use::typed_lua_use;
    std::string flag;
    auto load( const JsonObject &obj ) -> void override;
};

struct set_transformed_iuse : typed_lua_use<set_transformed_iuse, iuse_transform> {
    using typed_lua_use::typed_lua_use;
    bool restricted = true;
    std::string dependencies;
    auto load( const JsonObject &obj ) -> void override;
    /// Wearing, removing and losing power bypass the menu's can_use check.
    auto bypass( player &p, item &it, bool t, const tripoint_bub_ms &pos ) const -> int {
        return use( p, it, t, pos );
    }
};

struct place_monster_iuse : typed_lua_use<place_monster_iuse> {
    using typed_lua_use::typed_lua_use;
    mtype_id mtypeid;
    auto load( const JsonObject &obj ) -> void override;
};

struct firestarter_actor : typed_lua_use<firestarter_actor> {
    using typed_lua_use::typed_lua_use;
    int moves_cost_fast = 100;
    bool need_sunlight = false;
    auto load( const JsonObject &obj ) -> void override;
    static auto resolve_firestarter_use( player &p, const tripoint_bub_ms &pos ) -> void;
    static auto sunlight_mod( const tripoint_bub_ms &pos ) -> float;
    auto light_mod( const tripoint_bub_ms &pos ) const -> float { return need_sunlight ? sunlight_mod( pos ) : 1.0f; }
};

/// NPCs and monster attacks need the blast range without triggering the use.
struct explosion_iuse : typed_lua_use<explosion_iuse> {
    using typed_lua_use::typed_lua_use;
    explosion_data explosion;
    int fields_radius = -1;
    int emp_blast_radius = -1;
    bool do_flashbang = false;
    auto load( const JsonObject &obj ) -> void override;
};

/// Inventory, NPCs and the reload command also use the fit and storage rules.
struct holster_actor : typed_lua_use<holster_actor> {
    using typed_lua_use::typed_lua_use;
    std::string holster_prompt;
    std::string holster_msg;
    units::volume max_volume;
    units::volume min_volume;
    units::mass max_weight = units::mass( -1, units::mass::unit_type{} );
    int multi = 1;
    int draw_cost = INVENTORY_HANDLING_PENALTY;
    std::vector<skill_id> skills;
    std::vector<std::string> flags;

    auto load( const JsonObject &obj ) -> void override;
    auto can_holster( const item &obj ) const -> bool;
    auto store( player &p, item &holster, detached_ptr<item> &&obj ) const -> detached_ptr<item>;
    auto max_stored_volume() const -> units::volume { return max_volume * multi; }
};

/// Reloading directly and through the use menu must select and split ammunition identically.
struct bandolier_actor : typed_lua_use<bandolier_actor> {
    using typed_lua_use::typed_lua_use;
    int capacity = 1;
    std::set<ammotype> ammo;
    int draw_cost = INVENTORY_HANDLING_PENALTY;

    auto load( const JsonObject &obj ) -> void override;
    auto is_valid_ammo_type( const itype &t ) const -> bool;
    auto can_store( const item &bandolier, const item &obj ) const -> bool;
    auto reload( player &p, item &obj ) const -> bool;
    auto max_stored_volume() const -> units::volume;
};
