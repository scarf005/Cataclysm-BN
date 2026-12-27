#pragma once

#include <memory>
#include <set>
#include <string>
#include <vector>

#include "catalua/catalua_icallback_actor.h"
#include "color.h"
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

/**
 * This is a @ref iuse_actor for active items that explode when
 * their charges reaches 0.
 * It can be called each turn, it can make a sound each turn.
 */
class explosion_iuse : public iuse_actor
{
    public:
        // Structure describing the explosion + shrapnel
        // Ignored if its power field is < 0
        explosion_data explosion;

        // Those 2 values are forwarded to game::draw_explosion,
        // Nothing is drawn if radius < 0 (game::explosion might still draw something)
        int draw_explosion_radius = -1;
        nc_color draw_explosion_color = c_white;
        /** Call game::flashbang? */
        bool do_flashbang = false;
        bool flashbang_player_immune = false;
        /** Create fields of this type around the center of the explosion */
        int fields_radius = -1;
        field_type_id fields_type;
        int fields_min_intensity = 1;
        int fields_max_intensity = 0;
        /** Calls game::emp_blast if >= 0 */
        int emp_blast_radius = -1;
        /** Calls game::scrambler_blast if >= 0 */
        int scrambler_blast_radius = -1;
        /** Volume of sound each turn, -1 means no sound at all */
        units::sound sound_volume = -1_dB;
        std::string sound_msg;
        /** Message shown when the player tries to deactivate the item,
         * which is not allowed. */
        std::string no_deactivate_msg;

        explosion_iuse( const std::string &type = "explosion" ) : iuse_actor( type ) {}

        ~explosion_iuse() override = default;
        void load( const JsonObject &obj ) override;
        int use( player &, item &, bool, const tripoint_bub_ms & ) const override;
        std::unique_ptr<iuse_actor> clone() const override;
        void info( const item &, std::vector<iteminfo> & ) const override;

        /** Produces all the explosions from this actor */
        void trigger_explosion( const tripoint_bub_ms &p, Creature *source ) const;
};

/**
 * Holster a weapon
 */
class holster_actor : public iuse_actor
{
    public:
        /** Prompt to use when selecting an item */
        std::string holster_prompt;
        /** Message to show when holstering an item */
        std::string holster_msg;
        /** Maximum volume of each item that can be holstered */
        units::volume max_volume;
        /** Minimum volume of each item that can be holstered or 1/3 max_volume if unspecified */
        units::volume min_volume;
        /** Maximum weight of each item. If unspecified no weight limit is imposed */
        units::mass max_weight = units::mass( -1, units::mass::unit_type{} );
        /** Total number of items that holster can contain **/
        int multi = 1;
        /** Base cost of accessing/storing an item. Scales down to half of that with skills. */
        int draw_cost = INVENTORY_HANDLING_PENALTY;
        /** Guns using any of these skills can be holstered */
        std::vector<skill_id> skills;
        /** Items with any of these flags set can be holstered */
        std::vector<std::string> flags;

        /** Check if obj could be stored in the holster */
        bool can_holster( const item &obj ) const;

        /** Store an object in the holster */
        detached_ptr<item> store( player &p, item &holster, detached_ptr<item> &&obj ) const;

        holster_actor( const std::string &type = "holster" ) : iuse_actor( type ) {}

        ~holster_actor() override = default;
        void load( const JsonObject &obj ) override;
        int use( player &, item &, bool, const tripoint_bub_ms & ) const override;
        std::unique_ptr<iuse_actor> clone() const override;
        void info( const item &, std::vector<iteminfo> & ) const override;

        units::volume max_stored_volume() const;
};

/**
 * Store ammo and later reload using it
 */
class bandolier_actor : public iuse_actor
{
    public:
        /** Total number of rounds that can be stored **/
        int capacity = 1;

        /** What types of ammo can be stored? */
        std::set<ammotype> ammo;

        /** Base cost of accessing/storing an item. Scales down to half of that with skills. */
        int draw_cost = INVENTORY_HANDLING_PENALTY;

        /** Can this type of ammo ever be stored */
        bool is_valid_ammo_type( const itype & ) const;

        /** Check if obj could be stored in the bandolier */
        bool can_store( const item &bandolier, const item &obj ) const;

        /** Store ammo in the bandolier */
        bool reload( player &p, item &obj ) const;

        bandolier_actor( const std::string &type = "bandolier" ) : iuse_actor( type ) {}

        ~bandolier_actor() override = default;
        void load( const JsonObject &obj ) override;
        int use( player &, item &, bool, const tripoint_bub_ms & ) const override;
        std::unique_ptr<iuse_actor> clone() const override;
        void info( const item &, std::vector<iteminfo> & ) const override;

        std::string check() const override;
        units::volume max_stored_volume() const;
};
