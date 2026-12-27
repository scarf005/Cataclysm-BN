#include "catalua/catalua_bindings_examine_tiles.h"

#include "active_tile_data.h"
#include "active_tile_data_def.h"
#include "activity/tile_work.h"
#include "activity_actor_definitions.h"
#include "activity_handlers.h"
#include "avatar.h"
#include "catalua/catalua_coord.h"
#include "catalua/lua_items.h"
#include "catalua/lua_options.h"
#include "catalua_bindings_utils.h"
#include "catalua_luna_doc.h"
#include "character.h"
#include "character_functions.h"
#include "construction.h"
#include "construction_partial.h"
#include "fungal_effects.h"
#include "game.h"
#include "game/bodypart.h"
#include "gates.h"
#include "iexamine.h"
#include "item.h"
#include "item/harvest.h"
#include "magic/magic.h"
#include "map/map.h"
#include "map/mapdata.h"
#include "map/utils/map_functions.h"
#include "map/utils/map_utils.h"
#include "mapgen/mapgen.h"
#include "monster.h"
#include "mutation.h"
#include "npc.h"
#include "player.h"
#include "player_activity.h"
#include "rng.h"
#include "trap.h"
#include "utils/detached_ptr.h"
#include "weather/weather.h"

#include <algorithm>
#include <array>
#include <memory>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

struct door_options {
    tripoint_bub_ms pos;
    Character& user;
    bool inside = false;
};

auto read_door_options(const std::string& function, const sol::table& opts) -> door_options {
    static constexpr auto known = std::to_array<std::string_view>({"pos", "user", "inside"});
    cata::reject_unknown_options(function, opts, known);
    return {.pos = opts.get<tripoint_bub_ms>("pos"),
            .user = opts.get<Character&>("user"),
            .inside = opts.get_or("inside", false)};
}

auto bash_tile(map& m, const sol::table& opts) -> bool {
    static constexpr auto known = std::to_array<std::string_view>({"pos", "strength", "by_player"});
    cata::reject_unknown_options("Map:bash_tile", opts, known);
    return m
        .bash(opts.get<tripoint_bub_ms>("pos"),
              bash_params{
                  .strength = opts.get<int>("strength"),
                  .silent = false,
                  .destroy = false,
                  .bash_floor = false,
                  .roll = static_cast<float>(rng_float(0, 1.0f)),
                  .bashing_from_above = false,
                  .caused_by_player = opts.get_or("by_player", false),
              })
        .success;
}

/// Whether the terrain breaks into something that a creature can cross.
auto can_bash_open(const map& m, const tripoint_bub_ms& pos, const int strength) -> bool {
    if (!m.impassable(pos) || !m.is_bashable_ter(pos)) { return false; }
    const auto& left = m.ter(pos).obj().bash.ter_set;
    return left
        && (left->movecost > 0 || left->has_flag(TFLAG_THIN_OBSTACLE)
            || left->has_flag(TFLAG_SMALL_PASSAGE))
        && m.bash_rating(strength, pos) > 0;
}

auto get_unfinished_construction(map& m, const tripoint_bub_ms& pos, sol::this_state state)
    -> sol::optional<sol::table> {
    const auto* const work = m.partial_con_at(pos);
    if (work == nullptr) { return sol::nullopt; }
    return sol::state_view(state)
        .create_table_with("construction", work->id.id(), "progress", work->counter / 100000);
}

auto take_unfinished_construction(map& m, const tripoint_bub_ms& pos, sol::this_state state)
    -> sol::table {
    auto* const work = m.partial_con_at(pos);
    if (work == nullptr) { return sol::state_view(state).create_table(); }
    auto components = work->components.clear();
    m.partial_con_remove(pos);
    return cata::to_lua_items(state, std::move(components));
}

auto start_tile_activity(Character& who, const sol::table& opts) -> void {
    static constexpr auto known = std::to_array<std::string_view>(
        {"type", "moves", "pos", "auto_resume"});
    cata::reject_unknown_options("Character:start_tile_activity", opts, known);
    auto act = tile_work::make({
        .type = opts.get<activity_id>("type"),
        .moves = opts.get<int>("moves"),
        .name = {},
        .pos = opts.get<tripoint_bub_ms>("pos"),
    });
    act->auto_resume = opts.get_or("auto_resume", false);
    who.assign_activity(std::move(act));
}

auto choose_seed(const std::vector<item*>& seeds, sol::optional<int> minimum)
    -> sol::optional<itype_id> {
    const auto entries = iexamine::get_seed_entries(seeds);
    const auto chosen = iexamine::query_seed(entries, minimum.value_or(1));
    if (chosen < 0 || chosen >= static_cast<int>(entries.size())) { return sol::nullopt; }
    return std::get<itype_id>(entries[chosen]);
}

} // namespace

auto cata::detail::reg_map_tile_use(sol::usertype<map>& ut) -> void {
    DOC("What harvesting the plant on a tile can give in this season. Empty if there is nothing.");
    luna::set_fx(
        ut, "get_harvest_at",
        [](const map& m, const tripoint_bub_ms& p) -> std::vector<harvest_entry> {
            const auto& harvest = m.get_harvest(p);
            return harvest.is_null()
                     ? std::vector<harvest_entry>{}
                     : harvest->entries() | std::ranges::to<std::vector<harvest_entry>>();
        });
    DOC("Grows fungus and spores on the tiles around `pos`. `source` gets the kills.");
    luna::set_fx(ut, "release_spores_at", [](map& m, const tripoint_bub_ms& pos, Creature* source) {
        fungal_effects(*g, m).create_spores(pos, source);
    });
    DOC("Whether a character can open the door on a tile. Options: `pos`, `user`, and `inside`, whether from the inside.");
    luna::set_fx(ut, "can_open_door", [](const map& m, const sol::table& opts) -> bool {
        const auto door = read_door_options("Map:can_open_door", opts);
        return m.can_open_door(&door.user, door.pos, door.inside);
    });
    DOC("Opens the door on a tile. Takes the options of `can_open_door`. Returns whether it opened.");
    luna::set_fx(ut, "open_door", [](map& m, const sol::table& opts) -> bool {
        const auto door = read_door_options("Map:open_door", opts);
        return m.open_door(&door.user, door.pos, door.inside);
    });
    DOC("Whether someone who flies could go from one tile to the next one, such as down through open air.");
    luna::set_fx(
        ut, "can_fly_between",
        [](const map& m, const tripoint_bub_ms& from, const tripoint_bub_ms& to) -> bool {
            return m.valid_move(from, to, false, true);
        });
    DOC("Moves that climbing from one tile to another takes. Nil if nothing there gives a hold.");
    luna::set_fx(
        ut, "get_climbing_cost",
        [](const map& m, const tripoint_bub_ms& from,
           const tripoint_bub_ms& to) -> sol::optional<int> {
            const auto cost = map_funcs::climbing_cost(m, from, to);
            return cost ? sol::make_optional(*cost) : sol::nullopt;
        });
    DOC("Whether someone with this strength can break the closed terrain on a tile, such as a window, into something to pass through.");
    luna::set_fx(ut, "can_bash_open", &can_bash_open);
    DOC("Bashes a tile once, with the noise of it. Returns whether something broke.");
    DOC("Options: `pos`, `strength`, and `by_player`, whether the avatar does it.");
    luna::set_fx(ut, "bash_tile", &bash_tile);
    DOC("Lets the trap under a creature act on it, such as the fall from a ledge. The creature can avoid it unless `may_avoid` is false.");
    luna::set_fx(ut, "trigger_trap_under", [](map& m, Creature& who, sol::optional<bool> may_avoid) {
        m.creature_on_trap(who, may_avoid.value_or(true));
    });
    DOC("Turns deployed furniture back into its item, and puts that on `drop_pos`.");
    luna::set_fx(
        ut, "take_down_furniture",
        [](map&, const tripoint_bub_ms& pos, const tripoint_bub_ms& drop_pos) {
            map_funcs::take_down_deployed_furniture(pos, drop_pos);
        });
    DOC("The tiles of the same overmap terrain whose furniture has this flag.");
    luna::set_fx(
        ut, "find_furniture_in_omt",
        [](map& m, const tripoint_bub_ms& pos,
           const std::string& flag) -> std::vector<tripoint_bub_ms> {
            return m.find_furnitures_with_flag_in_omt(pos, flag);
        });
    DOC("The construction that waits on a tile, or nil. Keys: `construction`, a ConstructionId, and `progress` in percent.");
    luna::set_fx(ut, "get_unfinished_construction_at", &get_unfinished_construction);
    DOC("Gives up the construction on a tile. Returns the components that were in it.");
    DOC_RETURNS("Detached<Item>[]");
    luna::set_fx(ut, "take_unfinished_construction_at", &take_unfinished_construction);
}

auto cata::detail::reg_character_tile_use(sol::usertype<Character>& ut) -> void {
    DOC("Whether the player chose what to examine, and did not walk into it.");
    luna::set_fx(ut, "is_examining_by_choice", [](Character& c) -> bool {
        return c.as_player()->manual_examine;
    });
    DOC("Whether the character flies now.");
    luna::set_fx(ut, "can_fly", [](Character& c) -> bool { return character_funcs::can_fly(c); });
    DOC("How much of the harm of a fall reaches the character. 1 is normal, and less is better.");
    luna::set_fx(ut, "fall_damage_mod", &Character::fall_damage_mod);
    DOC("Moves that a step takes which costs `base_cost` without traits, wounds and clothes.");
    luna::set_fx(ut, "run_cost", [](const Character& c, const int base_cost) -> int {
        return c.run_cost(base_cost);
    });
    DOC("Takes this much stamina, without training athletics.");
    luna::set_fx(ut, "burn_stamina", [](Character& c, const int amount) {
        c.mod_stamina(-amount, false);
    });
    DOC("Whether the character can pay for the use of a mutation. Warns if that would kill them.");
    luna::set_fx(
        ut, "can_pay_for_mutation", [](const Character& c, const trait_id& mutation) -> bool {
            return can_use_mutation_warn(mutation, c);
        });
    DOC("Takes the hunger, thirst and fatigue that using a mutation costs.");
    luna::set_fx(ut, "pay_for_mutation", &Character::mutation_spend_resources);
    DOC("Adds an effect even if the character is immune to it.");
    luna::set_fx(
        ut, "force_effect",
        [](Character& c, const efftype_id& effect, const time_duration& duration) {
            c.add_effect(effect, duration, bodypart_str_id::NULL_ID(), 0, true);
        });
    DOC("Whether there is enough light for fine work.");
    luna::set_fx(ut, "can_see_fine_details", [](const Character& c) -> bool {
        return character_funcs::can_see_fine_details(c);
    });
    DOC("Whether the character has the skills that a construction needs.");
    luna::set_fx(
        ut, "has_construction_skills",
        [](const Character& c, const construction_str_id& built) -> bool {
            return c.meets_skill_requirements(*built);
        });
    DOC("Goes on with the construction that waits on a tile.");
    luna::set_fx(ut, "continue_construction", [](Character& c, const tripoint_bub_ms& pos) {
        c.assign_activity(std::make_unique<player_activity>(
            std::make_unique<construction_activity_actor>(bub_to_abs(pos))));
    });
    DOC("Starts an activity of the base game that works on one tile.");
    DOC("Options: `type`, `moves` it takes, `pos`, and `auto_resume`, whether it goes on by itself after an interruption.");
    luna::set_fx(ut, "start_tile_activity", &start_tile_activity);
    DOC("Starts to turn the handle of the gate whose control is on a tile. The gate moves when that is done.");
    luna::set_fx(ut, "turn_gate_handle", [](Character& c, const tripoint_bub_ms& pos) {
        gates::toggle_gate(pos, c);
    });
    DOC("Starts to plant a seed on a tile.");
    luna::set_fx(
        ut, "plant_seed", [](Character& c, const tripoint_bub_ms& pos, const itype_id& seed) {
            iexamine::plant_seed(*c.as_player(), pos, seed);
        });
    DOC("Drops a harvest at the character's feet or in a vehicle there. Options: `seed` (ItypeId), `fruit_count` and `seed_count`.");
    luna::set_fx(ut, "drop_harvest", [](Character& who, const sol::table& opts) {
        static constexpr auto known = std::to_array<std::string_view>(
            {"seed", "fruit_count", "seed_count"});
        cata::reject_unknown_options("Character:drop_harvest", opts, known);
        for (auto& part : iexamine::get_harvest_items(
                 opts.get<itype_id>("seed").obj(), opts.get<int>("fruit_count"),
                 opts.get<int>("seed_count"), true)) {
            put_into_vehicle_or_drop(
                who, item_drop_reason::deliberate, std::move(part), who.bub_pos());
        }
    });
    DOC("Harvests the grown crop on a tile, as its seed says.");
    luna::set_fx(ut, "harvest_crop", [](Character& c, const tripoint_bub_ms& pos) {
        iexamine::harvest_plant(*c.as_player(), pos);
    });
    DOC("Asks whether and with what to fertilize a plant. Returns nil if the player does not want to or has nothing for it.");
    DOC_PARAMS("plant_name");
    luna::set_fx(
        ut, "choose_fertilizer",
        [](Character& c, const std::string& plant_name) -> sol::optional<itype_id> {
            const auto chosen = iexamine::choose_fertilizer(*c.as_player(), plant_name, true);
            return chosen.is_empty() ? sol::nullopt : sol::make_optional(chosen);
        });
    DOC("Uses one fertilizer of this type on the plant on a tile, which then grows faster.");
    luna::set_fx(
        ut, "fertilize_crop",
        [](Character& c, const tripoint_bub_ms& pos, const itype_id& fertilizer) {
            iexamine::fertilize_plant(*c.as_player(), pos, fertilizer);
        });
}

auto cata::detail::reg_game_api_tile_use(luna::userlib& lib) -> void {
    DOC("A random number between two others, with fractions.");
    luna::set_fx(lib, "rng_float", sol::resolve<double(double, double)>(&rng_float));
    DOC("Asks which of these seeds to use. Requires at least `minimum` of a kind (default 1). Returns nil if the player chooses none.");
    luna::set_fx(lib, "choose_seed", &choose_seed);
    DOC("Whether plants can grow at a tile now.");
    luna::set_fx(lib, "is_warm_enough_to_plant", [](const tripoint_bub_ms& pos) -> bool {
        return warm_enough_to_plant(bub_to_abs(pos));
    });
    DOC("Moves the avatar this many levels up or down without stairs. Whoever goes down falls until something stops them.");
    luna::set_fx(lib, "change_level", [](const int levels) { g->vertical_move(levels, true); });
    DOC("Asks before the avatar goes to a dangerous tile. `text` has a `%s` for the dangers. Returns true if there are none.");
    luna::set_fx(
        lib, "confirm_dangerous_tile",
        [](const tripoint_bub_ms& pos, const std::string& text) -> bool {
            return g->prompt_dangerous_tile(pos, text, false);
        });
    DOC("Name of the body part that a wound on this part counts for, such as the arm for a hand. For texts like `You cut your %s`.");
    luna::set_fx(lib, "wounded_part_name", [](const bodypart_id& part) -> std::string {
        return body_part_name_accusative(part->main_part.id());
    });
    DOC("The battery on a tile, or nil. Keys: `stored` and `capacity` in kJ.");
    luna::set_fx(
        lib, "get_battery_at",
        [](const tripoint_bub_ms& pos, sol::this_state state) -> sol::optional<sol::table> {
            const auto* const battery = active_tiles::furn_at<battery_tile>(bub_to_abs(pos));
            if (battery == nullptr) { return sol::nullopt; }
            return sol::state_view(state).create_table_with(
                "stored", battery->get_resource(), "capacity", battery->max_stored);
        });
}

auto cata::detail::reg_trap(sol::state& lua) -> void {
    auto creatures = lua.get<sol::usertype<Creature>>("Creature");
    DOC_PARAMS("opts: { force: integer, pos: TripointBubMs }");
    luna::set_fx(creatures, "impact", [](Creature& who, const sol::table& opts) {
        return who.impact(opts.get<int>("force"), opts.get<tripoint_bub_ms>("pos"));
    });
    luna::set_fx(creatures, "is_avatar_mount", [](const Creature& who) {
        const auto& you = get_avatar();
        return you.is_mounted() && you.mounted_creature.get() == &who;
    });
    luna::set_fx(creatures, "add_msg_if_npc", [](Creature& who, const std::string& text) {
        who.add_msg_if_npc(text);
    });
#define UT_CLASS trap
    {
        DOC("A kind of trap as defined in JSON. Read-only. Get one by calling `obj()` on its id.");
        auto ut = luna::new_usertype<UT_CLASS>(lua, luna::no_bases, luna::no_constructor);

        SET_MEMB_RO(id);
        DOC("Translated name.");
        SET_FX(name);
        DOC("Whether this is no trap at all.");
        SET_FX(is_null);
        DOC("How hard it is to disarm. 0 always works, and 99 or more never does.");
        SET_FX(get_difficulty);
        DOC("How hard it is to dodge. 0 if it cannot be dodged.");
        SET_FX(get_avoidance);
        DOC_PARAMS("opts: { target: Creature, pos: TripointBubMs }");
        luna::set_fx(ut, "cast_at", [](const trap& t, const sol::table& opts) {
            if (!t.spell_data.id.is_valid()) { return false; }
            const auto& target = opts.get<Creature&>("target");
            const auto spell = t.spell_data.get_spell(0);
            auto dummy = npc{};
            dummy.spawn_at_sm(project_to<coords::sm>(target.abs_pos()));
            spell.cast_all_effects(dummy, target.bub_pos());
            spell.make_sound(opts.get<tripoint_bub_ms>("pos"), dummy);
            return true;
        });
        DOC_PARAMS("opts: { user: Character, pos: TripointBubMs }");
        luna::set_fx(ut, "regenerate", [](const trap& t, const sol::table& opts) {
            const auto pos = opts.get<tripoint_bub_ms>("pos");
            const auto omt = opts.get<Character&>("user").abs_omt_pos();
            if (!mapgen::run_update({.id = t.map_regen_target(), .pos = omt})) { return false; }
            get_map().set_seen_cache_dirty(pos);
            get_map().set_transparency_cache_dirty(pos.z());
            return true;
        });
        DOC("Whether a character sees a trap of this kind on a tile, or remembers it.");
        luna::set_fx(
            ut, "can_see",
            [](const UT_CLASS& t, const tripoint_bub_ms& pos, const Character& who) -> bool {
                return t.can_see(pos, who);
            });
    }
#undef UT_CLASS
}
