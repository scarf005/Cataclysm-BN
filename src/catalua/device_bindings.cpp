#include "device_bindings.h"

#include "active_tile_data.h"
#include "active_tile_data_def.h"
#include "animation.h"
#include "artifact.h"
#include "avatar.h"
#include "avatar_functions.h"
#include "bionics.h"
#include "catalua/catalua_coord.h"
#include "catalua/lua_options.h"
#include "catalua_bindings_utils.h"
#include "catalua_luna_doc.h"
#include "character.h"
#include "color.h"
#include "game.h"
#include "game/bodypart.h"
#include "game_inventory.h"
#include "item.h"
#include "item/active_item_cache.h"
#include "itype.h"
#include "map/field.h"
#include "map/map.h"
#include "map/map_selector.h"
#include "map_iterator.h"
#include "mattack_common.h"
#include "monster.h"
#include "monstergenerator.h"
#include "player.h"
#include "skill.h"
#include "sounds.h"
#include "translations.h"
#include "utils/detached_ptr.h"
#include "utils/success_chance.h"
#include "vehicle/veh_type.h"
#include "vehicle/vehicle.h"
#include "vehicle/vehicle_part.h"
#include "vehicle/vehicle_selector.h"
#include "vehicle/vpart_position.h"
#include "vehicle/vpart_range.h"

#include <algorithm>
#include <array>
#include <memory>
#include <optional>
#include <ranges>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// veh_interact.cpp
void act_vehicle_siphon(vehicle* veh);

namespace {

const auto itype_battery = itype_id("battery");
const auto skill_computer = skill_id("computer");

/// The vehicle of a handle from Lua, or an error if it is gone.
auto vehicle_of(const wrapped_vehicle& wrapped) -> vehicle& {
    if (wrapped.v == nullptr) { throw std::runtime_error("the vehicle no longer exists"); }
    return *wrapped.v;
}

auto wrap(vehicle* veh) -> sol::optional<wrapped_vehicle> {
    return veh ? sol::optional<wrapped_vehicle>(
                     wrapped_vehicle{.pos = veh->bub_ms_location(), .v = veh})
               : sol::nullopt;
}

/// Draws the flash of an explosion, from the options table of gapi.show_explosion.
auto show_explosion(const sol::table& opts) -> void {
    static constexpr auto known = std::to_array<std::string_view>({"pos", "radius", "color"});
    cata::reject_unknown_options("gapi.show_explosion", opts, known);
    explosion_handler::draw_explosion(
        opts.get<tripoint_bub_ms>("pos"), opts.get<int>("radius"),
        color_from_string(opts.get<std::string>("color")), "explosion");
}

/// Runs `visit` for each item on the map, in vehicle cargo and on creatures, with where it is.
template <typename Visit> auto for_each_item_in_reach(const Visit& visit) -> void {
    auto& here = get_map();
    const auto visit_all = [&](auto& holder, const tripoint_bub_ms& pos) -> void {
        holder.visit_items([&](item* it) -> VisitResponse {
            visit(*it, pos);
            return VisitResponse::NEXT;
        });
    };
    for (const auto z : std::views::iota(-OVERMAP_DEPTH, OVERMAP_HEIGHT + 1)) {
        for (const auto& pos : here.points_on_zlevel(z)) {
            auto ground = map_cursor(pos);
            visit_all(ground, pos);
            const auto vp = here.veh_at(pos);
            const auto cargo = vp ? vp.part_with_feature("CARGO", false) : std::nullopt;
            if (cargo) {
                auto trunk = vehicle_cursor(vp->vehicle(), cargo->part_index());
                visit_all(trunk, pos);
            }
        }
    }
    for (auto& creature : g->all_creatures()) {
        const auto pos = creature.bub_pos();
        if (auto* const mon = creature.as_monster()) {
            visit_all(*mon, pos);
        } else {
            visit_all(*creature.as_character(), pos);
        }
    }
}

/// Uses every item in reach that waits for this radio signal, on behalf of `sender`.
auto send_radio_signal(Character& sender, const flag_id& signal) -> void {
    static const auto flag_RADIO_ACTIVATION = flag_id("RADIO_ACTIVATION");
    static const auto flag_RADIO_INVOKE_PROC = flag_id("RADIO_INVOKE_PROC");
    for_each_item_in_reach([&](item& it, const tripoint_bub_ms& pos) -> void {
        if (!it.has_flag(flag_RADIO_ACTIVATION) || !it.has_flag(signal)) { return; }
        auto beep = sound_event{
            .volume = 50,
            .origin = pos,
            .category = sounds::sound_t::alarm,
            .description = _("beep"),
            .id = "misc",
            .variant = "beep",
        };
        sounds::sound(beep);
        // Using the item can turn it into one without the flag.
        const auto acts_again = it.has_flag(flag_RADIO_INVOKE_PROC);
        it.type->invoke(*sender.as_player(), it, pos);
        // An empty item that is active goes off when it is next processed.
        if (acts_again) { it.ammo_unset(); }
    });
}

/// Puts a gun or tool mod on an item of the avatar. Returns false if the player keeps it loaded.
auto install_mod(item& target, item& mod) -> bool {
    auto& you = get_avatar();
    if (mod.is_gunmod()) {
        avatar_funcs::gunmod_add(you, target, mod);
        return true;
    }
    if (!mod.is_toolmod()) {
        throw std::invalid_argument(
            "Item:install_mod: the item is neither a gun mod nor a tool mod");
    }
    if (target.ammo_remaining() && !avatar_funcs::unload_item(you, target)) { return false; }
    avatar_funcs::toolmod_add(you, target, mod);
    return true;
}

/// Whether a tool has room for this mod and takes the ammo that the mod is for.
auto takes_toolmod(const item& tool, const item& mod) -> bool {
    static const auto flag_IS_UPS = flag_id("IS_UPS");
    static const auto flag_NO_RELOAD = flag_id("NO_RELOAD");
    static const auto flag_USE_UPS = flag_id("USE_UPS");
    if (!mod.is_toolmod()) { return false; }
    // A UPS mod is no use to a UPS, or to a tool that draws from one.
    if (mod.has_flag(flag_USE_UPS) && (tool.has_flag(flag_IS_UPS) || tool.has_flag(flag_USE_UPS))) {
        return false;
    }
    return tool.is_tool() && tool.toolmods().empty() && !tool.magazine_current()
        && !(tool.has_flag(flag_NO_RELOAD) && !mod.type->mod->magazine_adaptor.empty())
        && std::ranges::any_of(mod.type->mod->acceptable_ammo, [&](const ammotype& ammo) {
               return tool.ammo_types(false).contains(ammo);
           });
}

/// Rebuilds a folded vehicle on the map, from the options table of Map:unfold_vehicle.
auto unfold_vehicle(map& here, const sol::table& opts) -> sol::optional<wrapped_vehicle> {
    static constexpr auto known = std::to_array<std::string_view>({"pos", "name", "type", "parts"});
    cata::reject_unknown_options("Map:unfold_vehicle", opts, known);
    auto* const veh = here.add_vehicle(
        vproto_id("none"), opts.get<tripoint_bub_ms>("pos"), 0_degrees, 0, 0, false);
    if (veh == nullptr) { return sol::nullopt; }
    veh->name = opts.get<std::string>("name");
    veh->type = vproto_id(opts.get<std::string>("type"));
    if (!veh->restore(opts.get<std::string>("parts"))) {
        here.destroy_vehicle(veh);
        return sol::nullopt;
    }
    const auto floats = veh->can_float();
    const auto is_blocked = [&](const vpart_reference& part) -> bool {
        if (part.info().location != "structure" && !part.info().has_flag(VPFLAG_EXTENDABLE)) {
            return false;
        }
        const auto pos = part.pos();
        return (here.has_flag_ter(TFLAG_DEEP_WATER, pos) && !floats) || here.veh_at(pos)
            || here.impassable(pos);
    };
    const auto parts = veh->get_all_parts();
    if (std::any_of(parts.begin(), parts.end(), is_blocked)) {
        here.destroy_vehicle(veh);
        return sol::nullopt;
    }
    here.add_vehicle_to_cache(veh);
    return wrap(veh);
}

/// The place on a vehicle that holds one end of a cable.
struct cable_end {
    vehicle& veh;
    tripoint_mnt_veh mount;
};

auto cable_end_at(map& here, const tripoint_abs_ms& pos) -> cable_end {
    const auto vp = here.veh_at(pos);
    if (!vp) { throw std::runtime_error("there is no vehicle at this end of the cable"); }
    return {.veh = vp->vehicle(), .mount = vp->mount()};
}

auto make_cable_part(const cable_end& end, const item& cable) -> vehicle_part {
    return vehicle_part(vpart_id(cable.typeId().str()), end.mount, item::spawn(cable), &end.veh);
}

/// Joins two vehicles, from the options table of Map:link_vehicles.
auto link_vehicles(map& here, const sol::table& opts) -> void {
    static constexpr auto known = std::to_array<std::string_view>({"cable", "from", "to", "tow"});
    cata::reject_unknown_options("Map:link_vehicles", opts, known);
    const auto& cable = opts.get<item&>("cable");
    const auto from_pos = opts.get<tripoint_abs_ms>("from");
    const auto to_pos = opts.get<tripoint_abs_ms>("to");
    const auto from = cable_end_at(here, from_pos);
    const auto to = cable_end_at(here, to_pos);
    auto from_part = make_cable_part(from, cable);
    auto to_part = make_cable_part(to, cable);
    const auto tows = opts.get_or("tow", false);
    if (!tows) {
        from_part.target = {to_pos, to.veh.abs_ms_location()};
        to_part.target = {from_pos, from.veh.abs_ms_location()};
    }
    from.veh.install_part(from.mount, std::move(from_part));
    to.veh.install_part(to.mount, std::move(to_part));
    if (tows) { from.veh.tow_data.set_towing(&from.veh, &to.veh); }
}

/// Joins a vehicle to an electric grid, from the options table of Map:link_vehicle_to_grid.
auto link_vehicle_to_grid(map& here, const sol::table& opts) -> void {
    static constexpr auto known = std::to_array<std::string_view>(
        {"cable", "vehicle", "connector"});
    cata::reject_unknown_options("Map:link_vehicle_to_grid", opts, known);
    const auto connector_pos = opts.get<tripoint_abs_ms>("connector");
    auto* const connector = active_tiles::furn_at<vehicle_connector_tile>(connector_pos);
    if (!connector) { throw std::runtime_error("there is no grid connector at this end"); }
    const auto end = cable_end_at(here, opts.get<tripoint_abs_ms>("vehicle"));
    auto part = make_cable_part(end, opts.get<item&>("cable"));
    part.target = {connector_pos, connector_pos};
    part.set_flag(vehicle_part::targets_grid);
    connector->connected_vehicles.emplace_back(end.veh.abs_ms_location());
    end.veh.install_part(end.mount, std::move(part));
}

/// The active items near a tile, from the options table of Map:get_active_items_in_radius.
auto active_items_in_radius(const map& here, const sol::table& opts) -> std::vector<item*> {
    static constexpr auto known = std::to_array<std::string_view>({"pos", "radius", "kind"});
    cata::reject_unknown_options("Map:get_active_items_in_radius", opts, known);
    static constexpr auto kinds = std::to_array<std::pair<std::string_view, special_item_type>>({
        {"any", special_item_type::none},
        {"corpse", special_item_type::corpse},
        {"bionic_scannable_corpse", special_item_type::bionic_scannable_corpse},
        {"explosive", special_item_type::explosive},
    });
    const auto name = opts.get_or<std::string>("kind", "any");
    const auto* const kind =
        std::ranges::find(kinds, name, &std::pair<std::string_view, special_item_type>::first);
    if (kind == kinds.end()) {
        throw std::invalid_argument("Map:get_active_items_in_radius: unknown kind '" + name + "'");
    }
    return here.get_active_items_in_radius(
        opts.get<tripoint_bub_ms>("pos"), opts.get<int>("radius"), kind->second);
}

/// Adds to the stats of a character, from the options table of Character:mod_base_stats.
auto mod_base_stats(Character& who, const sol::table& opts) -> void {
    static constexpr auto known = std::to_array<std::string_view>(
        {"strength", "dexterity", "intelligence", "perception"});
    cata::reject_unknown_options("Character:mod_base_stats", opts, known);
    who.str_max += opts.get_or("strength", 0);
    who.dex_max += opts.get_or("dexterity", 0);
    who.int_max += opts.get_or("intelligence", 0);
    who.per_max += opts.get_or("perception", 0);
}

auto reg_item_methods(sol::state& lua) -> void {
    auto ut = lua.get<sol::usertype<item>>("Item");
    DOC("Turns the item back into what its type reverts to, such as a lit lamp into one that is "
        "off. Shows the message for that if `alert`. Returns false if it cannot revert.");
    DOC_PARAMS("user: Character?", "alert: boolean");
    luna::set_fx(ut, "revert", [](item& it, Character* who, const bool alert) -> bool {
        return it.revert(who, alert);
    });
    DOC("The items that it was made of, or that are in this corpse.");
    luna::set_fx(ut, "get_components", [](item& it) -> std::vector<item*> {
        return it.get_components().as_vector();
    });
    DOC("Protection from the environment that the item gives with a filter in it.");
    luna::set_fx(ut, "get_filtered_env_resist", &item::get_base_env_resist_w_filter);
    DOC("Pulls both ends of a cable loose and rolls it up.");
    luna::set_fx(ut, "reset_cable", [](item& it, Character& who) -> void { it.reset_cable(&who); });
    DOC("Lets the item do now what it does each turn. That can destroy it.");
    luna::set_fx(ut, "process_now", [](item& it, Character& who) -> void {
        it.attempt_detach([&who](detached_ptr<item>&& self) {
            return item::process(std::move(self), who.as_player(), who.bub_pos(), false, 1);
        });
    });
    DOC("Lets the monster that the item holds out, up to `radius` tiles away. Returns false if "
        "there is no room, and keeps it then.");
    luna::set_fx(
        ut, "release_monster",
        [](item& it, const tripoint_bub_ms& pos, sol::optional<int> radius) -> bool {
            return it.release_monster(pos, radius.value_or(0));
        });
    DOC("Puts the monster on a tile into the item.");
    luna::set_fx(ut, "contain_monster", [](item& it, const tripoint_bub_ms& pos) -> void {
        it.contain_monster(pos);
    });
    DOC("Whether it or a gun mod on it has a fault that one can mend.");
    luna::set_fx(ut, "needs_mending", [](const item& it) -> bool {
        return !it.faults.empty() || std::ranges::any_of(it.gunmods(), [](const item* mod) {
            return !mod->faults.empty();
        });
    });
    DOC("Whether this tool has room for a tool mod and uses the ammo that it is for.");
    luna::set_fx(ut, "takes_toolmod", &takes_toolmod);
    DOC("Lets the avatar put a gun mod or tool mod on this item. A tool is unloaded first. Returns "
        "false if the player does not want that.");
    luna::set_fx(ut, "install_mod", &install_mod);
}

auto reg_character_methods(sol::state& lua) -> void {
    auto ut = lua.get<sol::usertype<Character>>("Character");
    DOC("Adds to the stats that the character has without bonuses. Options: `strength`, "
        "`dexterity`, `intelligence` and `perception`.");
    luna::set_fx(ut, "mod_base_stats", &mod_base_stats);
    DOC("Updates the maximum hit points after a change of strength or traits.");
    luna::set_fx(ut, "recalc_hp", [](Character& who) -> void { who.recalc_hp(); });
    DOC("Takes away wounds, hunger, thirst, tiredness, pain, radiation, addictions and morale.");
    luna::set_fx(ut, "revert_environmental_effects", &Character::environmental_revert_effect);
    DOC("Dries every body part.");
    luna::set_fx(ut, "dry_body", [](Character& who) -> void {
        std::ranges::for_each(who.get_body(), [](auto& part) { part.second.set_wetness(0); });
    });
    DOC("Turns for which the character can hold their breath.");
    luna::set(ut, "oxygen", &Character::oxygen);
    DOC("The bionic that takes power through a cable, or nil.");
    luna::set_fx(ut, "get_cable_bionic", [](const Character& who) -> sol::optional<bionic_id> {
        const auto found = who.get_remote_fueled_bionic();
        return found.is_empty() ? sol::nullopt : sol::optional<bionic_id>(found);
    });
    DOC("Looks for what the cable of the character is plugged into, and draws power from that.");
    luna::set_fx(ut, "find_cable_power", [](Character& who) -> void { who.find_remote_fuel(); });
    DOC("Gives an item an inventory letter of its own.");
    luna::set_fx(ut, "assign_invlet", [](Character& who, item& it) -> void {
        who.inv_assign_empty_invlet(it, true);
    });
    DOC("Rolls how well the character breaks into the computer of a vehicle: below 0 is a failure. "
        "`best` returns the highest possible roll.");
    luna::set_fx(ut, "roll_vehicle_hack", [](const Character& who, const bool best) -> int {
        return success_chance::vehicle_hack({
            .computer = who.get_skill_level(skill_computer),
            .intelligence = who.int_cur,
            .best = best,
        });
    });
    DOC("Takes a body part away for good.");
    luna::set_fx(ut, "remove_body_part", [](Character& who, const bodypart_id& part) -> void {
        who.get_body().erase(part.id());
    });

    auto monster_ut = lua.get<sol::usertype<monster>>("Monster");
    DOC("Restarts a special attack at a random point of its cooldown.");
    luna::set_fx(
        monster_ut, "randomize_special",
        [](monster& mon, const std::string& attack) -> void { mon.reset_special_rng(attack); });
}

auto reg_map_methods(sol::state& lua) -> void {
    auto ut = lua.get<sol::usertype<map>>("Map");
    DOC("The active items on the ground and in vehicles near a tile. Options: `pos`, `radius`, and "
        "`kind`: `any`, `corpse`, `bionic_scannable_corpse` or `explosive`.");
    luna::set_fx(ut, "get_active_items_in_radius", &active_items_in_radius);
    DOC("Finds out again what the avatar sees, if the map changed since the last time.");
    luna::set_fx(ut, "refresh_visibility", [](map& here) -> void {
        if (here.visibility_caches_dirty()) {
            here.update_visibility_cache(get_avatar().bub_pos().z());
        }
    });
    DOC("How much of a gas filter the gases on a tile use up in a turn, in percent of a charge.");
    luna::set_fx(ut, "gas_absorption_at", [](const map& here, const tripoint_bub_ms& pos) -> int {
        auto total = 0;
        for (const auto& [_, entry] : here.field_at(pos)) {
            total += std::max(0, entry.get_gas_absorption_factor());
        }
        return total;
    });
    DOC("Rebuilds a vehicle from its serialized `parts`. Options: `pos`, `name`, `type`, the id of "
        "the vehicle prototype, and `parts`. Returns nil if there is no room.");
    DOC_RETURNS("WrappedVehicle?");
    luna::set_fx(ut, "unfold_vehicle", &unfold_vehicle);
    DOC("Puts a character on the seat or deck of the vehicle on a tile. Returns whether it has one.");
    luna::set_fx(
        ut, "board_vehicle_at", [](map& here, const tripoint_bub_ms& pos, Character& who) -> bool {
            if (!here.veh_at(pos).part_with_feature(VPFLAG_BOARDABLE, true)) { return false; }
            here.board_vehicle(pos, &who);
            return true;
        });
    DOC("Whether a cable can join a vehicle to the electric grid on this tile.");
    luna::set_fx(ut, "has_grid_connector_at", [](const map&, const tripoint_abs_ms& pos) -> bool {
        return active_tiles::furn_at<vehicle_connector_tile>(pos) != nullptr;
    });
    DOC("Joins the vehicles on two tiles with copies of a cable. Options: `cable`, the Item, `from` "
        "and `to`, both TripointAbsMs, and `tow` to let the first pull the second instead of "
        "sharing power.");
    luna::set_fx(ut, "link_vehicles", &link_vehicles);
    DOC("Joins a vehicle to an electric grid with a copy of a cable. Options: `cable`, the Item, "
        "`vehicle` and `connector`, both TripointAbsMs.");
    luna::set_fx(ut, "link_vehicle_to_grid", &link_vehicle_to_grid);
}

auto reg_vehicle_methods(sol::state& lua) -> void {
    auto ut = lua.get<sol::usertype<wrapped_vehicle>>("WrappedVehicle");
    DOC("Whether two handles stand for the same vehicle.");
    luna::set_fx(ut, "is_same", [](const wrapped_vehicle& lhs, const wrapped_vehicle& rhs) -> bool {
        return lhs.v == rhs.v;
    });
    DOC("Battery charge in the vehicle and in what is wired to it.");
    luna::set_fx(ut, "power_left", [](const wrapped_vehicle& wrapped) -> int {
        return vehicle_of(wrapped).fuel_left(itype_battery, true);
    });
    DOC("Whether an intact part has this flag, such as `CAMERA`.");
    luna::
        set_fx(ut, "has_part", [](const wrapped_vehicle& wrapped, const std::string& flag) -> bool {
            return vehicle_of(wrapped).has_part(flag);
        });
    DOC("The tile of a working part with this flag, such as `REMOTE_CONTROLS`, or nil.");
    luna::set_fx(
        ut, "find_part",
        [](const wrapped_vehicle& wrapped,
           const std::string& flag) -> sol::optional<tripoint_bub_ms> {
            const auto parts = vehicle_of(wrapped).get_avail_parts(flag);
            if (parts.empty()) { return sol::nullopt; }
            return parts.begin()->pos();
        });
    DOC("Whether the vehicle is running.");
    luna::set_fx(ut, "is_running", [](const wrapped_vehicle& wrapped) -> bool {
        return vehicle_of(wrapped).engine_on;
    });
    DOC("Whether the vehicle flies and is off the ground.");
    luna::set_fx(ut, "is_flying", [](const wrapped_vehicle& wrapped) -> bool {
        return vehicle_of(wrapped).is_flying_in_air();
    });
    DOC("Starts the engines that are switched on.");
    luna::set_fx(ut, "start_engines", [](wrapped_vehicle& wrapped) -> void {
        vehicle_of(wrapped).start_engines();
    });
    DOC("Stops the engines.");
    luna::set_fx(ut, "stop_engines", [](wrapped_vehicle& wrapped) -> void {
        vehicle_of(wrapped).stop_engines();
    });
    DOC("Turns the cameras on or off.");
    luna::set_fx(ut, "set_camera_on", [](wrapped_vehicle& wrapped, const bool on) -> void {
        auto& veh = vehicle_of(wrapped);
        veh.camera_on = on;
        veh.enable_refresh();
    });
    DOC("Opens the menu of the vehicle's controls, as from the tile `pos`.");
    luna::set_fx(
        ut, "use_controls", [](wrapped_vehicle& wrapped, const tripoint_bub_ms& pos) -> void {
            vehicle_of(wrapped).use_controls(pos);
        });
    DOC("Opens the window that shows the parts of the vehicle.");
    luna::set_fx(ut, "examine", [](wrapped_vehicle& wrapped) -> void {
        g->exam_vehicle(vehicle_of(wrapped));
    });
    DOC("Asks the player which tank to siphon, and where to put the liquid.");
    luna::set_fx(ut, "siphon", [](wrapped_vehicle& wrapped) -> void {
        act_vehicle_siphon(&vehicle_of(wrapped));
    });
    DOC("Makes the vehicle belong to a character.");
    luna::set_fx(ut, "set_owner", [](wrapped_vehicle& wrapped, const Character& who) -> void {
        vehicle_of(wrapped).set_owner(who);
    });
}

} // namespace

namespace cata::device_bindings {

auto reg_game_api(luna::userlib& lib) -> void {
    DOC("Draws the flash of an explosion without doing any damage. Options: `pos`, `radius` and "
        "`color`, such as `light_cyan`.");
    luna::set_fx(lib, "show_explosion", &show_explosion);
    DOC("A skill at random.");
    luna::set_fx(lib, "random_skill", []() -> skill_id { return Skill::random_skill(); });
    DOC("Uses every item in the loaded part of the world that waits for a radio signal, such as "
        "`RADIOSIGNAL_1`, wherever it is. The sender counts as its user.");
    luna::set_fx(lib, "send_radio_signal", &send_radio_signal);
    DOC("Lets the avatar control a vehicle from afar, or no vehicle if it is nil.");
    DOC_PARAMS("vehicle: WrappedVehicle?");
    luna::set_fx(
        lib, "set_remote_vehicle", [](const sol::optional<wrapped_vehicle>& wrapped) -> void {
            g->setremoteveh(wrapped ? &vehicle_of(*wrapped) : nullptr);
        });
    DOC("How far the view is from the avatar.");
    luna::set_fx(lib, "get_view_offset", []() -> tripoint_rel_ms {
        return get_avatar().view_offset;
    });
    DOC("Moves the view away from the avatar.");
    luna::set_fx(lib, "set_view_offset", [](const tripoint_rel_ms& offset) -> void {
        get_avatar().view_offset = offset;
    });
    DOC("Lets the avatar choose how to mend a fault of an item, and start on it.");
    luna::set_fx(lib, "mend_item", [](item& it) -> void {
        avatar_funcs::mend_item(get_avatar(), it);
    });
    DOC("Lets the player choose the gun that gets a gun mod. Returns nil if none was chosen.");
    DOC_RETURNS("Item?");
    luna::set_fx(lib, "choose_gun_for_mod", [](const item& mod) -> item* {
        return game_menus::inv::gun_to_modify(get_avatar(), mod);
    });
    DOC("Runs a special attack from a tile where no monster stands, such as `GROWPLANTS`.");
    luna::set_fx(
        lib, "run_monster_attack",
        [](const std::string& attack, const tripoint_bub_ms& pos) -> bool {
            auto attacker = monster(mtype_id::NULL_ID(), pos);
            return MonsterGenerator::generator().run_attack(attack, attacker);
        });
}

auto reg_methods(sol::state& lua) -> void {
    reg_item_methods(lua);
    reg_character_methods(lua);
    reg_map_methods(lua);
    reg_vehicle_methods(lua);
}

} // namespace cata::device_bindings
