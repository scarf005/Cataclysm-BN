#include "catalua/monster_attack_bindings.h"

#include "ballistics.h"
#include "calendar.h"
#include "catalua/catalua_coord.h"
#include "catalua/lua_options.h"
#include "catalua/lua_tiles.h"
#include "catalua_bindings_utils.h"
#include "catalua_luna.h"
#include "catalua_luna_doc.h"
#include "character.h"
#include "character_martial_arts.h"
#include "coordinates.h"
#include "creature.h"
#include "debug.h"
#include "dispersion.h"
#include "explosion.h"
#include "fungal_effects.h"
#include "game.h"
#include "game/damage.h"
#include "game/monfaction.h"
#include "input.h"
#include "item.h"
#include "itype.h"
#include "iuse.h"
#include "iuse_actor.h"
#include "map/map.h"
#include "map/mapdata.h"
#include "map/utils/map_functions.h"
#include "martialarts.h"
#include "math/line.h"
#include "math/tileray.h"
#include "monattack.h"
#include "monster.h"
#include "mtype.h"
#include "output.h"
#include "projectile.h"
#include "rng.h"
#include "translations.h"
#include "type_id.h"
#include "ui_manager.h"
#include "units_angle.h"

#include <algorithm>
#include <array>
#include <iterator>
#include <memory>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

/// The options of Monster:throw_projectile.
auto throw_projectile(monster& thrower, const sol::table& opts, sol::this_state lua) -> sol::table {
    static constexpr auto known = std::to_array<std::string_view>(
        {"target", "damage", "range", "dispersion", "speed", "effects"});
    cata::reject_unknown_options("Monster:throw_projectile", opts, known);
    auto thrown = projectile{};
    thrown.speed = opts.get<int>("speed");
    thrown.range = opts.get<int>("range");
    thrown.impact = opts.get<const damage_instance&>("damage");
    if (const auto effects = opts.get<sol::optional<sol::table>>("effects")) {
        for (const auto& [index, effect] : *effects) {
            thrown.add_effect(ammo_effect_str_id(effect.as<std::string>()));
        }
    }
    const auto dealt = projectile_attack(
        thrown, thrower.bub_pos(), opts.get<tripoint_bub_ms>("target"),
        dispersion_sources{opts.get<double>("dispersion")}, &thrower);
    auto result = sol::state_view(lua).create_table();
    result["pos"] = dealt.end_point;
    result["damage"] = dealt.dealt_dam.total_damage();
    result["missed_by"] = dealt.missed_by;
    if (dealt.hit_critter != nullptr) { result["hit"] = dealt.hit_critter; }
    return result;
}

/// The options of Map:spread_field.
auto spread_field(map& here, const sol::table& opts) -> void {
    static constexpr auto known = std::to_array<std::string_view>(
        {"pos", "radius", "field", "min", "max", "skip_one_in", "walkable_within"});
    cata::reject_unknown_options("Map:spread_field", opts, known);
    const auto center = opts.get<tripoint_bub_ms>("pos");
    const auto field = opts.get<field_type_id>("field");
    const auto min = opts.get<int>("min");
    const auto max = opts.get<int>("max");
    const auto skip = opts.get<sol::optional<int>>("skip_one_in");
    const auto range = opts.get<sol::optional<int>>("walkable_within");
    for (const auto& p : here.points_in_radius(center, opts.get<int>("radius"))) {
        if (range && !(here.passable(p) && here.clear_path(center, p, *range, 1, 100))) {
            continue;
        }
        if (skip && one_in(*skip)) { continue; }
        here.add_field(p, field, rng(min, max));
    }
}

/// The options of Map:find_tiles.
auto find_tiles(map& here, const sol::table& opts) -> std::vector<tripoint_bub_ms> {
    static constexpr auto known = std::to_array<std::string_view>(
        {"pos", "radius", "terrain", "flag", "empty", "corner"});
    cata::reject_unknown_options("Map:find_tiles", opts, known);
    const auto terrain = opts.get<sol::optional<ter_str_id>>("terrain");
    const auto flag = opts.get<sol::optional<std::string>>("flag");
    const auto empty = opts.get_or("empty", false);
    const auto corner = opts.get_or("corner", false);
    auto found = std::vector<tripoint_bub_ms>{};
    std::ranges::copy_if(
        here.points_in_radius(opts.get<tripoint_bub_ms>("pos"), opts.get<int>("radius")),
        std::back_inserter(found), [&](const tripoint_bub_ms& p) -> bool {
            return (!terrain || here.ter(p) == *terrain)
                && (!flag || here.has_flag(*flag, p) || here.has_flag_furn_or_vpart(*flag, p))
                && (!corner || here.is_cornerfloor(p)) && (!empty || g->is_empty(p));
        });
    return found;
}

/// The options of Map:get_cone.
auto get_cone(const map& here, const sol::table& opts) -> std::vector<tripoint_bub_ms> {
    static constexpr auto known = std::to_array<std::string_view>(
        {"from", "to", "range", "half_angle"});
    cata::reject_unknown_options("Map:get_cone", opts, known);
    const auto from = opts.get<tripoint_bub_ms>("from");
    const auto half_angle = opts.get<units::angle>("half_angle");
    const auto middle = coord_to_angle(from, opts.get<tripoint_bub_ms>("to"));
    auto cone = std::vector<tripoint_bub_ms>{};
    std::ranges::copy_if(
        here.points_in_radius(from, opts.get<int>("range")), std::back_inserter(cone),
        [&](const tripoint_bub_ms& p) -> bool {
            const auto turn = units::fabs(middle - coord_to_angle(from, p));
            return p != from && std::min(turn, 360_degrees - turn) <= half_angle;
        });
    return cone;
}

/// The options of Map:fungalize.
auto fungalize(map& here, const sol::table& opts) -> void {
    static constexpr auto known = std::to_array<std::string_view>(
        {"pos", "radius", "source", "spore_chance", "airborne", "skip_one_in"});
    cata::reject_unknown_options("Map:fungalize", opts, known);
    const auto center = opts.get<tripoint_bub_ms>("pos");
    auto* const source = opts.get_or<Creature*>("source", nullptr);
    const auto spore_chance = opts.get_or("spore_chance", 0.0);
    const auto airborne = opts.get_or("airborne", false);
    const auto skip = opts.get<sol::optional<int>>("skip_one_in");
    const auto reached_by_air = [&](const tripoint_bub_ms& p) -> bool {
        const auto dist = rl_dist(center, p);
        return dist > 0 && one_in(dist) && here.passable(p)
            && (dist == 1 || here.clear_path(center, p, 2, 1, 10));
    };
    auto fungus = fungal_effects(*g, here);
    for (const auto& p : here.points_in_radius(center, opts.get<int>("radius"))) {
        if (airborne && !reached_by_air(p)) { continue; }
        if (skip && one_in(*skip)) { continue; }
        fungus.fungalize(p, source, spore_chance);
    }
}

auto revive_corpse(map& here, item& corpse) -> monster* {
    const auto pos = corpse.bub_pos();
    if (!g->revive_corpse(pos, corpse)) { return nullptr; }
    here.i_rem(pos, &corpse);
    auto* const risen = g->critter_at<monster>(pos);
    if (!risen) { debugmsg("Misplaced or failed to revive a zombie corpse"); }
    return risen;
}

/// The options of Creature:pull_towards.
auto pull_towards(Creature& pulled, const sol::table& opts) -> void {
    static constexpr auto known = std::to_array<std::string_view>({"pos", "distance"});
    cata::reject_unknown_options("Creature:pull_towards", opts, known);
    // The map can shift during the pull, so keep the goal in absolute coordinates.
    const auto goal = bub_to_abs(opts.get<tripoint_bub_ms>("pos"));
    auto& here = get_map();
    for (auto left = opts.get<int>("distance"); left > 0; --left) {
        const auto from = pulled.bub_pos();
        auto step = tileray(coord_to_angle(from, abs_to_bub(goal)));
        step.advance();
        const auto to = from + tripoint_rel_ms(step.dx(), step.dy(), 0);
        if (!g->is_empty(to)) { break; }
        const auto* const who = pulled.as_character();
        if (who && who->in_vehicle) { here.unboard_vehicle(from); }
        pulled.setpos(to);
        if (pulled.is_avatar()) {
            g->invalidate_main_ui_adaptor();
            inp_mngr.pump_events();
            ui_manager::redraw_invalidated();
            refresh_display();
        }
    }
    // It may hang over an open floor now.
    here.creature_on_trap(pulled);
}

/// The first use action of this kind that an item type has, or null.
template <typename Actor>
auto find_use(const itype& type, const std::string& name) -> const Actor* {
    const auto* const use = type.get_use(name);
    return use ? dynamic_cast<const Actor*>(use->get_actor_ptr()) : nullptr;
}

auto blast_radius(const itype& type) -> sol::optional<int> {
    const auto* const bomb = find_use<explosion_iuse>(type, "explosion");
    if (!bomb) { return sol::nullopt; }
    // Flashbangs reach 8 tiles.
    const auto radius = std::max(
        {bomb->fields_radius, bomb->emp_blast_radius,
         bomb->explosion ? bomb->explosion.safe_range() / 2 : -1, bomb->do_flashbang ? 8 : -1});
    return radius < 0 ? sol::nullopt : sol::optional<int>(radius);
}

} // namespace

auto cata::detail::reg_monster_attacks(sol::usertype<furn_t>& ut) -> void {
    DOC("What is left of a planted furniture after something eats the plant. Nil if this holds no plant.");
    luna::set_fx(ut, "get_plant_base", [](const furn_t& f) -> sol::optional<furn_str_id> {
        return f.plant ? sol::optional<furn_str_id>(f.plant->base) : sol::nullopt;
    });
}

auto cata::detail::reg_monster_attacks(sol::usertype<item>& ut) -> void {
    DOC("How badly fire has burnt the item, 0 if it has not.");
    luna::set_fx(ut, "get_burnt", [](const item& it) -> int { return it.burnt; });
}

auto cata::detail::reg_monster_attacks(sol::usertype<itype>& ut) -> void {
    DOC("What this item turns into when it is used, such as a lit bomb, or nil. Keys: `target`, `charges`, how many it starts with, its maximum if the user sets a timer, and `target_charges`, the number in JSON even then, -1 if there is none.");
    DOC_RETURNS("{ target: ItypeId, charges: integer, target_charges: integer }?");
    luna::set_fx(
        ut, "get_transform",
        [](const itype& type, sol::this_state lua) -> sol::optional<sol::table> {
            const auto* const change = find_use<iuse_transform>(type, "transform");
            if (!change) { return sol::nullopt; }
            return sol::state_view(lua).create_table_with(
                "target", change->target, "charges",
                change->set_timer ? change->target->maximum_charges() : change->ammo_qty,
                "target_charges", change->ammo_qty);
        });
    DOC("How many tiles away the explosion of this lit bomb is dangerous. Nil if it is no lit bomb.");
    luna::set_fx(ut, "get_blast_radius", &blast_radius);
    DOC("The kind of monster that this item becomes when it is put on the ground, or nil.");
    luna::set_fx(ut, "get_placed_monster", [](const itype& type) -> sol::optional<mtype_id> {
        const auto* const placed = find_use<place_monster_iuse>(type, "place_monster");
        return placed ? sol::optional<mtype_id>(placed->mtypeid) : sol::nullopt;
    });
}

auto cata::detail::reg_monster_attacks(sol::usertype<mtype>& ut) -> void {
    DOC("The build of its body, such as `human` or `dog`.");
    luna::set_fx(ut, "get_body_type", [](const mtype& type) -> std::string {
        return type.bodytype;
    });
    DOC("The faction that monsters of this type start in.");
    luna::set_fx(ut, "get_default_faction", [](const mtype& type) -> mfaction_id {
        return type.default_faction;
    });
    DOC("The egg that this type lays. Null id if it lays none.");
    luna::set_fx(ut, "get_egg", [](const mtype& type) -> itype_id { return type.baby_egg; });
}

auto cata::detail::reg_monster_attacks(sol::usertype<Character>& ut) -> void {
    DOC("Lets go of the items that the character drags along.");
    luna::set_fx(ut, "stop_hauling", [](Character& c) -> void { c.stop_hauling(); });
    DOC("How much the ears are protected, in dB.");
    luna::set_fx(ut, "get_hearing_protection", [](const Character& c) -> int {
        return c.get_char_hearing_protection() + c.get_char_hearing_protection(true);
    });
    DOC("The texts of the martial art technique that breaks a grab with the weapon in hand, or nil if the character cannot use one.");
    DOC_RETURNS("{ player: string, npc: string }?");
    luna::set_fx(
        ut, "get_grab_break_texts",
        [](const Character& c, sol::this_state lua) -> sol::optional<sol::table> {
            const auto& weapon = c.primary_weapon();
            if (!c.can_use_grab_break_tec(weapon)) { return sol::nullopt; }
            const auto technique = c.martial_arts_data->get_grab_break_tec(weapon);
            return sol::state_view(lua).create_table_with(
                "player", _(technique.avatar_message), "npc", _(technique.npc_message));
        });
    DOC("Whether the martial art in use works with this kind of weapon.");
    luna::set_fx(ut, "style_has_weapon", [](const Character& c, const itype_id& weapon) -> bool {
        return c.martial_arts_data->selected_has_weapon(weapon);
    });
}

auto cata::detail::reg_monster_attacks(sol::usertype<Creature>& ut) -> void {
    DOC("Whether its hit points are used up, even if it has not died yet.");
    luna::set_fx(ut, "is_dead_state", [](const Creature& c) -> bool { return c.is_dead_state(); });
    DOC("Whether it is made of flesh, of insects too.");
    luna::set_fx(ut, "is_flesh", [](const Creature& c) -> bool {
        return c.made_of_any(Creature::cmat_flesh);
    });
    DOC("Pulls the creature over free tiles in a straight line, out of its vehicle too, and lets it fall at the end if there is no floor. Options: `pos`, where to, and `distance`, the most tiles it moves.");
    DOC_PARAMS("opts: { pos: TripointBubMs, distance: integer }");
    luna::set_fx(ut, "pull_towards", &pull_towards);
}

auto cata::detail::reg_monster_attacks(sol::usertype<map>& ut) -> void {
    DOC("Whether the way is clear, including floors and vehicle windows.");
    DOC_PARAMS("opts: { from: TripointBubMs, to: TripointBubMs, range: integer }");
    luna::set_fx(ut, "physical_clear_path", [](const map& here, const sol::table& opts) {
        return map_funcs::physical_clear_path(
            {.m = here,
             .from = opts.get<tripoint_bub_ms>("from"),
             .to = opts.get<tripoint_bub_ms>("to"),
             .range = opts.get<int>("range")});
    });
    DOC("The tiles of a straight line, without its start, which avoids what blocks the sight if one can.");
    luna::set_fx(
        ut, "find_clear_path",
        [](const map& m, const tripoint_bub_ms& from, const tripoint_bub_ms& to)
            -> std::vector<tripoint_bub_ms> { return m.find_clear_path(from, to); });
    DOC("The name of what stands in the way on a tile, such as a vehicle part or a wall.");
    luna::set_fx(ut, "get_obstacle_name_at", [](map& m, const tripoint_bub_ms& p) -> std::string {
        return m.obstacle_name(p);
    });
    DOC("Whether one can see through a tile.");
    luna::set_fx(ut, "is_transparent", [](const map& m, const tripoint_bub_ms& p) -> bool {
        return m.is_transparent(p);
    });
    DOC("Whether a vehicle that stands at an angle blocks the sight between two adjacent tiles.");
    luna::set_fx(
        ut, "is_obscured_by_vehicle",
        [](const map& m, const tripoint_bub_ms& from, const tripoint_bub_ms& to) -> bool {
            return m.obscured_by_vehicle_rotation(from, to);
        });
    DOC("Lets acid eat at a tile. Returns whether something there stopped it.");
    luna::set_fx(ut, "hit_with_acid", [](map& m, const tripoint_bub_ms& p) -> bool {
        return m.hit_with_acid(p);
    });
    DOC("Lets fire burn a tile. Returns whether something there stopped it.");
    luna::set_fx(ut, "hit_with_fire", [](map& m, const tripoint_bub_ms& p) -> bool {
        return m.hit_with_fire(p);
    });
    DOC("Fills the tiles around a place with a field. Options: `pos`, `radius`, `field`, `min` and `max`, the limits of the random intensity of each tile, `skip_one_in` to leave out one tile in this many by chance, and `walkable_within` to fill only tiles that a clear straight line up to this long leads to.");
    DOC_PARAMS(
        "opts: { pos: TripointBubMs, radius: integer, field: FieldTypeIntId, min: integer, max: integer, skip_one_in: integer?, walkable_within: integer? }");
    luna::set_fx(ut, "spread_field", &spread_field);
    DOC("Whether a floor or the roof of a vehicle lies between two tiles on different levels.");
    luna::set_fx(
        ut, "has_floor_between",
        [](const map& m, const tripoint_bub_ms& from, const tripoint_bub_ms& to) -> bool {
            return map_funcs::physical_floor_between(m, from, to);
        });
    DOC("The tiles up to `radius` away from `pos` that match every other option: `terrain`, a TerId, `flag`, which the terrain, the furniture or a vehicle part has, `empty`, where a creature could stand, and `corner`, an open corner between walls.");
    DOC_PARAMS(
        "opts: { pos: TripointBubMs, radius: integer, terrain: TerId?, flag: string?, empty: boolean?, corner: boolean? }");
    luna::set_fx(ut, "find_tiles", &find_tiles);
    DOC("The tiles of a cone that starts at `from`, without that tile, and points to `to`. It reaches `range` tiles far and `half_angle` to each side.");
    DOC_PARAMS(
        "opts: { from: TripointBubMs, to: TripointBubMs, range: integer, half_angle: Angle }");
    luna::set_fx(ut, "get_cone", &get_cone);
    DOC("Bashes each of these tiles once, without a sound. Options: `tiles` and `strength`.");
    DOC_PARAMS("opts: { tiles: TripointBubMs[], strength: integer }");
    luna::set_fx(ut, "bash_tiles", [](map& m, const sol::table& opts) -> void {
        static constexpr auto known = std::to_array<std::string_view>({"tiles", "strength"});
        cata::reject_unknown_options("Map:bash_tiles", opts, known);
        const auto strength = opts.get<int>("strength");
        for (const auto& tile : cata::read_tiles(opts.get<sol::object>("tiles"))) {
            m.bash(tile, strength, true);
        }
    });
    DOC("Lets fungus take the tiles around a place and the creatures on them. Options: `pos`, `radius`, `source`, who gets the kills, `spore_chance` from 0 to 1 for a new spore on each tile, `airborne` if it spreads through the air, so that walls stop it, far tiles get less and `pos` stays as it is, and `skip_one_in` to leave out one tile in this many by chance.");
    DOC_PARAMS(
        "opts: { pos: TripointBubMs, radius: integer, source: Creature?, spore_chance: number?, airborne: boolean?, skip_one_in: integer? }");
    luna::set_fx(ut, "fungalize", &fungalize);
    DOC("Splashes a liquid such as blood around a place. Options: `pos`, `field`, `radius` and `intensity`.");
    DOC_PARAMS(
        "opts: { pos: TripointBubMs, field: FieldTypeIntId, radius: integer, intensity: integer }");
    luna::set_fx(ut, "add_splash", [](map& m, const sol::table& opts) -> void {
        static constexpr auto known = std::to_array<std::string_view>(
            {"pos", "field", "radius", "intensity"});
        cata::reject_unknown_options("Map:add_splash", opts, known);
        m.add_splash(opts.get<field_type_id>("field"), opts.get<tripoint_bub_ms>("pos"),
                     opts.get<int>("radius"), opts.get<int>("intensity"));
    });
    DOC("Pours a field over a place, which flows on to the tiles around when one is full. Options: `pos`, `field`, `amount` and `max_intensity`.");
    DOC_PARAMS(
        "opts: { pos: TripointBubMs, field: FieldTypeIntId, amount: integer, max_intensity: integer }");
    luna::set_fx(ut, "propagate_field", [](map& m, const sol::table& opts) -> void {
        static constexpr auto known = std::to_array<std::string_view>(
            {"pos", "field", "amount", "max_intensity"});
        cata::reject_unknown_options("Map:propagate_field", opts, known);
        m.propagate_field(opts.get<tripoint_bub_ms>("pos"), opts.get<field_type_id>("field"),
                          opts.get<int>("amount"), opts.get<int>("max_intensity"));
    });
    DOC("Lets a corpse on the ground rise again. Returns the monster, or nil if the corpse is too damaged.");
    DOC_RETURNS("Monster?");
    luna::set_fx(ut, "revive_corpse", &revive_corpse);
    DOC("Lets a lit bomb whose time is up go off on a tile. Options: `pos` and `item`, its ItypeId.");
    DOC_PARAMS("opts: { pos: TripointBubMs, item: ItypeId }");
    luna::set_fx(ut, "set_off_bomb", [](map&, const sol::table& opts) -> void {
        static constexpr auto known = std::to_array<std::string_view>({"pos", "item"});
        cata::reject_unknown_options("Map:set_off_bomb", opts, known);
        auto bomb = item::spawn(opts.get<itype_id>("item"), calendar::turn, 0);
        bomb->activate();
        item::process(std::move(bomb), nullptr, opts.get<tripoint_bub_ms>("pos"), false, 1);
    });
}

auto cata::detail::reg_monster_attacks(sol::usertype<monster>& ut) -> void {
    DOC("Chance in percent that a magnetic pull succeeds at this distance.");
    DOC_PARAMS("base: integer", "distance: integer");
    luna::set_fx(ut, "metal_pull_chance", &mattack::pull_metal_weapon_success_chance);
    DOC("Takes the weapon out of the target's hand and keeps it.");
    luna::set_fx(ut, "take_weapon", [](monster& mon, Character& target) {
        if (!target.primary_weapon().is_null()) { mon.add_item(target.remove_primary_weapon()); }
    });
    DOC("Throws or spits something. Options: `target`, the tile it aims at, `damage`, `range` in tiles, `dispersion` in minutes of arc, `speed` in m/s, which makes it harder to dodge, and `effects`, a list of ammo effect ids. Returns a table with `pos`, where it ended, the `damage` it dealt, `missed_by` from 0 for a perfect hit to 1 for a miss, and `hit`, the creature that stopped it.");
    DOC_PARAMS(
        "opts: { target: TripointBubMs, damage: DamageInstance, range: integer, dispersion: number, speed: integer, effects: string[]? }");
    DOC_RETURNS("{ pos: TripointBubMs, damage: integer, missed_by: number, hit: Creature? }");
    luna::set_fx(ut, "throw_projectile", &throw_projectile);
    DOC("Lets the target of the monster throw it to the ground, if it knows how. Returns false if it does not.");
    luna::set_fx(ut, "thrown_by_target", [](monster& m) -> bool {
        return mattack::thrown_by_judo(&m);
    });
    DOC("Strikes a creature in melee, as in an ordinary attack.");
    luna::set_fx(ut, "melee_attack", [](monster& m, Creature& target) -> void {
        m.melee_attack(target);
    });
    DOC("Whether the monster can and would step on a tile next to it.");
    luna::set_fx(ut, "can_move_to", [](const monster& m, const tripoint_bub_ms& p) -> bool {
        return m.can_move_to(p);
    });
    DOC("Tries to push the monster on a tile out of the way. `boost` adds to the roll. Returns whether it did.");
    DOC_PARAMS("opts: { pos: TripointBubMs, boost: integer }");
    luna::set_fx(ut, "push_to", [](monster& m, const sol::table& opts) -> bool {
        static constexpr auto known = std::to_array<std::string_view>({"pos", "boost"});
        cata::reject_unknown_options("Monster:push_to", opts, known);
        return m.push_to(opts.get<tripoint_bub_ms>("pos"), opts.get<int>("boost"), 0);
    });
    DOC("Makes the monster pull this character along when it moves, while it has the effect `dragging`.");
    luna::set_fx(ut, "set_dragged_foe", [](monster& m, const Character& who) -> void {
        m.dragged_foe_id = who.getID();
    });
    DOC("Every type of ammo that the monster carries or has used up, always in the same order.");
    DOC_RETURNS("ItypeId[]");
    luna::set_fx(ut, "get_ammo_types", [](const monster& m, sol::this_state state) -> sol::table {
        auto ids = sol::state_view(state).create_table(static_cast<int>(m.ammo.size()), 0);
        for (const auto& id : m.ammo | std::views::keys) { ids.add(itype_id(id)); }
        return ids;
    });
    DOC("The volume of the monster at its present size.");
    luna::set_fx(ut, "get_volume", [](const monster& m) -> units::volume {
        return m.get_volume();
    });
}
