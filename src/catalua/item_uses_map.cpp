#include "catalua/item_uses_map.h"

#include "avatar.h"
#include "catalua/catalua_coord.h"
#include "catalua/catalua_impl.h"
#include "catalua/lua_options.h"
#include "catalua_bindings_utils.h"
#include "catalua_hooks.h"
#include "catalua_luna_doc.h"
#include "coordinates.h"
#include "engine_client/engine_client_presentation.h"
#include "explosion.h"
#include "game.h"
#include "item.h"
#include "itype.h"
#include "magic/magic.h"
#include "magic/spellbook_callback.h"
#include "map/field_type.h"
#include "map/map.h"
#include "map/submap_load_manager.h"
#include "monster.h"
#include "mtype.h"
#include "overmap/discovery.h"
#include "overmap/overmap_ui.h"
#include "overmap/overmapbuffer.h"
#include "overmap/overmapbuffer_registry.h"
#include "player.h"
#include "popup.h"
#include "trap.h"
#include "type_id.h"
#include "ui.h"
#include "uistate.h"
#include "vehicle/vehicle.h"

#include <array>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace {

/// Makes the overmaps under a square area, one after another. They are made in rings from the
/// center outwards, so that each has neighbors for its roads and rivers to go on from.
auto generate_around(const tripoint_abs_omt& center, const int radius) -> void {
    const auto reach = point_rel_omt(radius, radius);
    const auto middle = project_to<coords::om>(center.xy());
    const auto first = project_to<coords::om>(center.xy() - reach);
    const auto last = project_to<coords::om>(center.xy() + reach);
    auto rings = std::map<int, std::vector<point_abs_om>>{};
    for (auto x = first.x(); x <= last.x(); ++x) {
        for (auto y = first.y(); y <= last.y(); ++y) {
            const auto place = point_abs_om(x, y);
            rings[manhattan_dist(middle, place)].push_back(place);
        }
    }
    // A worker that still loads a border could ask for an overmap that is only half made.
    submap_loader.drain_lazy_loads();
    auto& buffer = get_active_overmapbuffer();
    for (const auto& [distance, places] : rings) { buffer.generate(places); }
}

auto highlight(const sol::table& places) -> void {
    auto& highlighted = uistate.overmap_highlighted_omts;
    highlighted.clear();
    for (auto i = std::size_t{1}; i <= places.size(); ++i) {
        highlighted.insert(places.get<tripoint_abs_omt>(i));
    }
}

auto reveal_places(const sol::table& places) -> bool {
    auto found = overmap_notes::discovery(get_active_overmapbuffer());
    for (auto i = std::size_t{1}; i <= places.size(); ++i) {
        found.reveal({.center = places.get<tripoint_abs_omt>(i)});
    }
    return found.commit().count > 0;
}

auto query_spells(uilist& menu, const sol::table& spells) -> int {
    auto details = spellbook_callback{};
    for (auto i = std::size_t{1}; i <= spells.size(); ++i) {
        details.add_spell(spells.get<spell_id>(i));
    }
    menu.w_width_setup = 80;
    menu.w_height_setup = 24;
    menu.pad_left_setup = 38;
    menu.callback = &details;
    menu.query();
    menu.callback = nullptr;
    return menu.ret;
}

/// Puts a new vehicle on the map, from the options table of Map:place_vehicle.
auto place_vehicle(map& here, const sol::table& opts) -> sol::optional<wrapped_vehicle> {
    static constexpr auto known = std::to_array<std::string_view>(
        {"pos", "prototype", "fuel", "folds_into"});
    cata::reject_unknown_options("Map:place_vehicle", opts, known);
    constexpr auto undamaged = 0;
    auto* const veh = here.add_vehicle(
        vproto_id(opts.get<std::string>("prototype")), opts.get<tripoint_bub_ms>("pos"), 0_degrees,
        opts.get_or("fuel", 0), undamaged, false, false, true);
    if (veh == nullptr) { return sol::nullopt; }
    const auto folded = opts.get<sol::optional<itype_id>>("folds_into");
    if (folded && !veh->is_foldable()) {
        veh->tags.insert("convertible");
        veh->tags.insert("convertible:" + folded->str());
    }
    return wrapped_vehicle{.pos = veh->bub_ms_location(), .v = veh};
}

/// Emits a field, from the options table of Map:emit_field.
auto emit_field(map& here, const sol::table& opts) -> void {
    static constexpr auto known = std::to_array<std::string_view>({"pos", "source", "scale"});
    cata::reject_unknown_options("Map:emit_field", opts, known);
    here.emit_field(
        opts.get<tripoint_bub_ms>("pos"), opts.get<emit_id>("source"), opts.get_or("scale", 1.0f));
}

auto reg_map_methods(sol::state& lua) -> void {
    auto here = lua.get<sol::usertype<map>>("Map");
    DOC("Puts a new, undamaged vehicle on the map, unlocked and with its keys. Returns nil if it has no room.");
    DOC("Options: `pos`, `prototype`, the id of the vehicle in JSON, `fuel`, how full its tanks and batteries are in percent, 0 if left out, and `folds_into`, the item that it can be folded into if its parts cannot fold.");
    DOC_PARAMS(
        "opts: { pos: TripointBubMs, prototype: string, fuel: integer?, folds_into: ItypeId? }");
    luna::set_fx(here, "place_vehicle", &place_vehicle);
    DOC("Lets an emission from JSON put its fields on a tile once, as a monster or a furniture with this emission would. The field flows on to the tiles around when one is full.");
    DOC("Options: `pos`, `source` and `scale`, which multiplies the amount and is 1 if left out.");
    DOC_PARAMS("opts: { pos: TripointBubMs, source: FieldEmitId, scale: number? }");
    luna::set_fx(here, "emit_field", &emit_field);
    DOC("Sets off the trap on a tile, with this creature as its victim.");
    DOC_PARAMS("pos: TripointBubMs", "victim: Creature");
    luna::set_fx(
        here, "trigger_trap_at",
        [](const map& m, const tripoint_bub_ms& pos, Creature& victim) -> void {
            m.tr_at(pos).trigger(pos, &victim);
        });

    auto trap_type = lua.get<sol::usertype<trap>>("TrapRaw");
    DOC("How far the trap reaches from its middle, in tiles. 0 for a trap of one tile.");
    luna::set_fx(trap_type, "get_radius", [](const trap& tr) -> int {
        return tr.get_trap_radius();
    });
}

/// The unplaced monster stays owned here. Only its name crosses into the selection prompt.
auto deploy_monster(item& it, const sol::table& opts) -> monster* {
    const auto type = opts.get<mtype_id>("type");
    if (!type.is_valid()) { return nullptr; }
    const auto mon = make_shared_fast<monster>(type);
    mon->init_from_item(it);
    if (opts.get_or("no_drops", false)) {
        mon->no_extra_death_drops = true;
        it.deactivate();
    }
    cata::run_hooks("on_creature_spawn", [&](sol::table& params) {
        params["creature"] = mon.get();
    });
    cata::run_hooks("on_monster_spawn", [&](sol::table& params) { params["monster"] = mon.get(); });
    auto choose = opts.get<sol::protected_function>("choose");
    auto result = choose(mon->name());
    check_func_result(result);
    if (result.get_type() == sol::type::lua_nil) { return nullptr; }
    return g->place_critter_around(
        mon, result.get<tripoint_bub_ms>(), opts.get_or("around", false) ? 1 : 0);
}

} // namespace

auto cata::item_uses_map::reg_game_api(luna::userlib& lib) -> void {
    luna::set_fx(lib, "emp_blast", &explosion_handler::emp_blast);
    luna::set_fx(lib, "scrambler_blast", &explosion_handler::scrambler_blast);
    luna::set_fx(lib, "flashbang_at", [](const tripoint_bub_ms& pos, bool immune) {
        explosion_handler::flashbang(pos, immune, "explosion");
    });
    luna::set_fx(lib, "max_field_intensity", [](const field_type_str_id& id) {
        return id.is_valid() ? id->get_max_intensity() : 0;
    });
    DOC("Highlights these places on the overmap, and no others.");
    DOC_PARAMS("places: TripointAbsOmt[]");
    luna::set_fx(lib, "highlight_on_overmap", &highlight);
    DOC("Opens the overmap with this place in the center.");
    luna::set_fx(lib, "show_overmap", [](const tripoint_abs_omt& center) -> void {
        ui::omap::choose_point(center);
    });
}

auto cata::item_uses_map::reg_overmapbuffer(luna::userlib& lib) -> void {
    DOC("Makes all overmaps within a square radius. A search of a large area is much faster after this.");
    DOC_PARAMS("center: TripointAbsOmt", "radius: integer");
    luna::set_fx(lib, "generate_around", &generate_around);
    DOC("Reveals each of these places at once. Much faster than `reveal` for one after another. Returns true if any of them was new.");
    DOC_PARAMS("places: TripointAbsOmt[]");
    luna::set_fx(lib, "reveal_places", &reveal_places);
}

auto cata::item_uses_map::reg_methods(sol::state& lua) -> void {
    reg_map_methods(lua);
    reg_dimension_methods(lua);
    auto search = lua.get<sol::usertype<omt_find_params>>("OmtFindParams");
    DOC("Shows a text while the next search runs.");
    luna::set_fx(
        search, "show_while_searching",
        [](omt_find_params& params, const std::string& text) -> void {
            params.popup = make_shared_fast<throbber_popup>(text);
        });

    auto cast = lua.get<sol::usertype<spell>>("Spell");
    DOC("How many moves this character needs to cast the spell.");
    luna::set_fx(cast, "casting_time", [](const spell& sp, const Character& who) -> int {
        return sp.casting_time(who);
    });

    auto menu = lua.get<sol::usertype<uilist>>("UiList");
    DOC("Like `query`, for a menu with one entry for each of these spells: shows the details of the one under the cursor.");
    DOC_PARAMS("spells: SpellTypeId[]");
    luna::set_fx(menu, "query_spells", &query_spells);

    auto it = lua.get<sol::usertype<item>>("Item");
    DOC("Update the visible fuse timer for the client.");
    luna::set_fx(it, "record_fuse", [](const item& bomb, const tripoint_bub_ms& pos) {
        engine_client::presentation::record_activation(
            {.at = pos, .lit = bomb, .turns = bomb.charges});
    });
    luna::set_fx(it, "activated_by_avatar", [](const item& bomb) {
        return bomb.activated_by == &get_avatar();
    });
    DOC("Queue the full explosion from JSON, with its fragment effects and the original activator.");
    DOC_PARAMS("opts: { pos: TripointBubMs, blast: ExplosionData }");
    luna::set_fx(it, "detonate", [](const item& bomb, const sol::table& opts) {
        const auto& blast = opts.get<const explosion_data&>("blast");
        if (blast) {
            explosion_handler::
                explosion(opts.get<tripoint_bub_ms>("pos"), blast, bomb.activated_by);
        }
    });
    DOC("Initializes a monster from this item and runs spawn hooks before choosing its tile. Nil on invalid type, cancellation or failed placement.");
    DOC_PARAMS(
        "opts: { type: MonsterTypeId, no_drops: boolean, around: boolean, choose: fun(name: string): TripointBubMs? }");
    DOC_RETURNS("Monster?");
    luna::set_fx(it, "deploy_monster", &deploy_monster);
    auto monster_type = lua.get<sol::usertype<monster>>("Monster");
    DOC("Ammo slots in loading order, with the compatible rounds in order for each slot.");
    DOC_RETURNS("{ id: ItypeId, capacity: integer, rounds: ItypeId[] }[]");
    luna::set_fx(monster_type, "ammo_slots", [](const monster& mon, sol::this_state state) {
        auto lua = sol::state_view(state);
        auto slots = lua.create_table();
        for (const auto& [id, capacity] : mon.type->starting_ammo) {
            const auto items = mon.ammo_slot_items(id);
            auto rounds = lua.create_table(static_cast<int>(items.size()), 0);
            for (const auto& round : items) { rounds.add(itype_id(round)); }
            slots.add(
                lua.create_table_with("id", itype_id(id), "capacity", capacity, "rounds", rounds));
        }
        return slots;
    });
    DOC("Whether this character has used the item before, such as a map or a book.");
    luna::set_fx(it, "is_used_by", [](const item& used, const Character& who) -> bool {
        return used.already_used_by_player(*who.as_player());
    });
    DOC("Notes that this character has used the item.");
    luna::set_fx(it, "mark_used_by", [](item& used, const Character& who) -> void {
        used.mark_as_used_by_player(*who.as_player());
    });
}
