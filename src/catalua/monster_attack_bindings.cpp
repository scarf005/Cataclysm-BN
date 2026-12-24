#include "catalua/monster_attack_bindings.h"

#include "ballistics.h"
#include "catalua/catalua_coord.h"
#include "catalua/lua_options.h"
#include "catalua_bindings_utils.h"
#include "catalua_luna.h"
#include "catalua_luna_doc.h"
#include "character.h"
#include "character_martial_arts.h"
#include "coordinates.h"
#include "creature.h"
#include "dispersion.h"
#include "game/damage.h"
#include "map/map.h"
#include "monattack.h"
#include "monster.h"
#include "projectile.h"
#include "rng.h"
#include "type_id.h"

#include <array>
#include <string>
#include <string_view>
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

} // namespace

auto cata::detail::reg_monster_attacks(sol::usertype<Character>& ut) -> void {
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
}

auto cata::detail::reg_monster_attacks(sol::usertype<map>& ut) -> void {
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
}

auto cata::detail::reg_monster_attacks(sol::usertype<monster>& ut) -> void {
    DOC("Throws or spits something. Options: `target`, the tile it aims at, `damage`, `range` in tiles, `dispersion` in minutes of arc, `speed` in m/s, which makes it harder to dodge, and `effects`, a list of ammo effect ids. Returns a table with `pos`, where it ended, the `damage` it dealt, `missed_by` from 0 for a perfect hit to 1 for a miss, and `hit`, the creature that stopped it.");
    DOC_PARAMS(
        "opts: { target: TripointBubMs, damage: DamageInstance, range: integer, dispersion: number, speed: integer, effects: string[]? }");
    DOC_RETURNS("{ pos: TripointBubMs, damage: integer, missed_by: number, hit: Creature? }");
    luna::set_fx(ut, "throw_projectile", &throw_projectile);
    DOC("Lets the target of the monster throw it to the ground, if it knows how. Returns false if it does not.");
    luna::set_fx(ut, "thrown_by_target", [](monster& m) -> bool {
        return mattack::thrown_by_judo(&m);
    });
}
