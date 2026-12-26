#include "action_time_scale.h"
#include "activity_handlers.h"
#include "avatar.h"
#include "bionics.h"
#include "cached_options.h"
#include "calendar.h"
#include "catalua/lua_items.h"
#include "catalua/lua_options.h"
#include "catalua_bindings.h"
#include "catalua_bindings_utils.h"
#include "catalua_luna.h"
#include "catalua_luna_doc.h"
#include "character.h"
#include "character_functions.h"
#include "enchantments/enchanter.h"
#include "flag.h"
#include "game/bodypart.h"
#include "game_inventory.h"
#include "handle_liquid.h"
#include "inventory.h"
#include "item.h"
#include "item/digital_media.h"
#include "item/fault.h"
#include "item/harvest.h"
#include "item/material.h"
#include "itype.h"
#include "iuse.h"
#include "iuse_actor.h"
#include "locations.h"
#include "magic/magic.h"
#include "map/field_type.h"
#include "map/map.h"
#include "map/mapdata.h"
#include "map_iterator.h"
#include "monster.h"
#include "mtype.h"
#include "npc.h"
#include "overmap/discovery.h"
#include "overmap/omdata.h"
#include "overmap/overmapbuffer.h"
#include "player_activity.h"
#include "reload/reload.h"
#include "reload/reload_ui.h"
#include "requirements.h"
#include "rng.h"
#include "skill.h"
#include "text_snippets.h"
#include "type_id.h"
#include "utils/success_chance.h"
#include "vehicle/vehicle.h"
#include "vehicle/vpart_position.h"

#include <algorithm>
#include <array>
#include <climits>
#include <iterator>
#include <map>
#include <optional>
#include <queue>
#include <ranges>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

LUNA_VAL(repair_item_actor, "RepairTool")

namespace {

const auto skill_computer = skill_id("computer");

/// The Lua type of a class that another file has registered, to add functions to it.
template <typename T> auto known_usertype(sol::state& lua) -> sol::usertype<T> {
    return lua[luna::detail::luna_traits<T>::name];
}

auto reg_activity(sol::state& lua) -> void {
    auto ut = known_usertype<player_activity>(lua);
    DOC("A number that the game stored when it started the activity, such as 1 for butchery that has to choose its next corpse.");
    luna::set(ut, "index", &player_activity::index);
    DOC("How many targets the activity has, with those that no longer exist.");
    luna::set_fx(ut, "target_count", [](const player_activity& act) -> int {
        return static_cast<int>(act.targets.size());
    });
    DOC("The last target, which is the next one to work on, or nil if there is none or it no longer exists.");
    DOC_RETURNS("Item?");
    luna::set_fx(ut, "last_target", [](const player_activity& act) -> item* {
        return act.targets.empty() || !act.targets.back() ? nullptr : &*act.targets.back();
    });
    DOC("The target at this place of the list, counted from 1. Nil if there is none or it no longer exists.");
    DOC_RETURNS("Item?");
    luna::set_fx(ut, "get_target", [](const player_activity& act, const int place) -> item* {
        const auto index = static_cast<size_t>(place - 1);
        return index >= act.targets.size() || !act.targets[index] ? nullptr : &*act.targets[index];
    });
    DOC("Whether the last target was destroyed, for example because it rotted away. It is not if it is only out of reach.");
    luna::set_fx(ut, "lost_last_target", [](const player_activity& act) -> bool {
        return !act.targets.empty() && act.targets.back().is_destroyed();
    });
    DOC("Leaves out the last target from now on.");
    luna::set_fx(ut, "drop_last_target", [](player_activity& act) -> void {
        if (!act.targets.empty()) { act.targets.pop_back(); }
    });
    DOC("Adds items to work on. The activity takes the last one first.");
    // By value: only then does sol take a Lua table as well as a list from another binding.
    luna::set_fx(ut, "add_targets", [](player_activity& act, std::vector<item*> items) -> void {
        std::ranges::for_each(items, [&act](item* it) { act.targets.emplace_back(it); });
    });
    DOC("Gives the activity this many moves of work, at the speed that the character has now. Forgets its tools.");
    DOC_PARAMS("user", "moves");
    luna::set_fx(ut, "plan_work", [](player_activity& act, Character& who, const int moves) -> void {
        act.get_tools_mut().clear();
        act.speed.calc_all_moves(who);
        act.moves_left = moves;
        act.moves_total = moves;
    });
    DOC("Game time that the rest of the work takes at the normal speed.");
    luna::set_fx(ut, "time_left", [](const player_activity& act) -> time_duration {
        return time_duration::from_turns(
            action_time_scale::activity_turns_for_progress(act.moves_left));
    });
    DOC("Does the work of this turn, times `share`, however fast the character is. For activities with `special`, which get no work done otherwise.");
    DOC_PARAMS("share");
    luna::set_fx(ut, "advance", [](player_activity& act, const float share) -> void {
        act.moves_left -= share * action_time_scale::activity_progress_per_tick();
    });
    DOC("Spends the moves of the character on the work, of which each does `share` times as much as usual. For activities with `special`.");
    DOC_PARAMS("user", "share");
    luna::set_fx(
        ut, "work_with_moves", [](player_activity& act, Character& who, const float share) -> void {
            const auto work = static_cast<int>(
                action_time_scale::activity_progress_from_actor_moves(who) * share);
            if (work <= act.moves_left) {
                act.moves_left -= work;
                who.moves = 0;
                return;
            }
            who.moves -=
                action_time_scale::actor_moves_for_activity_progress(who, act.moves_left / share);
            act.moves_left = 0;
        });
    DOC("Looks nearby for something to burn on the tile of the activity, and brings it there.");
    DOC_PARAMS("user");
    luna::set_fx(ut, "bring_fuel", [](player_activity& act, Character& who) -> void {
        try_fuel_fire(act, *who.as_player(), true);
    });
}

/// A list among the options, or an empty one if it is left out.
template <typename T>
auto list_option(const sol::table& opts, const std::string& name) -> std::vector<T> {
    const auto list = opts.get<sol::object>(name);
    return list.valid() ? list.as<std::vector<T>>() : std::vector<T>{};
}

/// Lets the avatar pour a liquid. NPCs spill it.
auto pour_or_spill(Character& who, detached_ptr<item>&& liquid) -> void {
    if (who.is_npc()) {
        drop_on_map(who, item_drop_reason::deliberate, std::move(liquid), who.bub_pos());
    } else {
        liquid_handler::handle_all_liquid(std::move(liquid), PICKUP_RANGE);
    }
}

/// Puts new items at the feet of the character, or asks where to pour them.
auto drop_new_items(Character& who, const sol::table& opts) -> void {
    static constexpr auto known = std::to_array<std::string_view>(
        {"type", "count", "rot", "flags", "faults", "mtype", "vars", "pour"});
    cata::reject_unknown_options("Character:drop_new_items", opts, known);

    const auto& type = opts.get<itype_id>("type").obj();
    const auto count = opts.get<int>("count");
    if (count <= 0) { return; }
    const auto is_liquid = type.phase == LIQUID;
    const auto one_stack = is_liquid || type.count_by_charges();
    auto made =
        one_stack ? item::spawn(&type, calendar::turn, count) : item::spawn(&type, calendar::turn);
    if (const auto kind = opts.get<sol::optional<mtype_id>>("mtype"); kind && !one_stack) {
        made->set_mtype(&kind->obj());
    }
    if (const auto rot = opts.get<sol::optional<time_duration>>("rot"); rot && made->goes_bad()) {
        made->set_rot(*rot);
    }
    for (const auto& flag : list_option<flag_id>(opts, "flags")) { made->set_flag(flag); }
    for (const auto& flaw : list_option<fault_id>(opts, "faults")) { made->faults.emplace(flaw); }
    if (const auto vars = opts.get<sol::optional<sol::table>>("vars")) {
        for (const auto& [name, value] : *vars) {
            made->set_var(name.as<std::string>(), value.as<std::string>());
        }
    }

    const auto pos = who.bub_pos();
    if (is_liquid) {
        if (opts.get_or("pour", false)) {
            pour_or_spill(who, std::move(made));
        } else {
            drop_on_map(who, item_drop_reason::deliberate, std::move(made), pos);
        }
        return;
    }
    auto& here = get_map();
    if (!one_stack) {
        for (auto copies = 1; copies < count; ++copies) {
            here.add_item_or_charges(pos, item::spawn(*made));
        }
    }
    here.add_item_or_charges(pos, std::move(made));
}

/// Lets a character load an item that is not in the world yet, and hands it over if they do.
auto reload_new_item(Character& who, const sol::table& opts) -> bool {
    static constexpr auto known = std::to_array<std::string_view>({"item", "prompt"});
    cata::reject_unknown_options("Character:reload_new_item", opts, known);
    auto& it = opts.get<detached_ptr<item>&>("item");
    const auto chosen =
        reload_ui::select_ammo(*who.as_player(), *it, {.prompt = opts.get_or("prompt", false)});
    if (!chosen) { return false; }
    who.assign_activity(activity_id("ACT_RELOAD"), chosen.moves(), chosen.qty());
    who.activity->targets.emplace_back(&*it);
    who.activity->targets.emplace_back(chosen.ammo);
    who.i_add(std::move(it));
    return true;
}

auto reg_character_work(sol::state& lua) -> void {
    auto ut = known_usertype<Character>(lua);
    DOC("Whether the character can put ammo into an item now, or has the linkage that an ammo belt needs.");
    DOC_PARAMS("item: Item");
    luna::set_fx(ut, "can_reload", [](const Character& who, const item& it) -> bool {
        return who.can_reload(it);
    });
    DOC("Lets the character choose ammo for an item that is not in the world yet, such as one from `gapi.create_item`. If they do, they get the item and start to load it. Returns whether they did. An NPC takes the best ammo without a menu.");
    DOC("Options: `item`, and `prompt`, which shows the menu even if there is only one choice.");
    DOC_PARAMS("opts: { item: Detached<Item>, prompt: boolean? }");
    luna::set_fx(ut, "reload_new_item", &reload_new_item);
    DOC("The best level of a tool quality that the character has on them or nearby, or nil if no tool has it.");
    DOC_RETURNS("integer?");
    luna::set_fx(
        ut, "best_quality", [](Character& who, const quality_id& quality) -> sol::optional<int> {
            const auto best =
                std::max(who.max_quality(quality), who.crafting_inventory().max_quality(quality));
            return best == INT_MIN ? sol::nullopt : sol::make_optional(best);
        });
    DOC("Makes new items and puts them at the feet of the character.");
    DOC("Options: `type`, `count`, `rot`, a TimeDuration, `flags` and `faults`, lists of ids, `mtype` for items that are parts of a monster, `vars`, texts by name, and `pour`, which asks the avatar where a liquid goes.");
    luna::set_fx(ut, "drop_new_items", &drop_new_items);
    DOC("Rolls whether the character falls asleep now.");
    luna::set_fx(ut, "roll_can_sleep", [](Character& who) -> bool {
        return character_funcs::roll_can_sleep(who);
    });
    DOC("Lights the tile with the fire that the character has started.");
    luna::set_fx(ut, "light_fire", [](Character& who, const tripoint_bub_ms& pos) -> void {
        firestarter_actor::resolve_firestarter_use(*who.as_player(), pos);
    });
    DOC("The device at hand that can show this digital file, or nil.");
    DOC_RETURNS("Item?");
    luna::set_fx(ut, "get_reader_for", [](const Character& who, const item& file) -> item* {
        const auto reader = digital_reader_for(who, file);
        return reader ? &reader->get() : nullptr;
    });
    DOC("The character learns from a book what one reading of it gives, and reads on if there is more to learn.");
    luna::set_fx(ut, "finish_reading", [](Character& who, item& book) -> void {
        if (auto* const reader = who.as_npc()) {
            reader->finish_read(&book);
        } else if (auto* const you = who.as_avatar()) {
            you->do_read(&book);
        }
    });
    DOC("Uses a medicine with a `heal` action on a body part and uses up what that takes. Returns false if the item has no such action.");
    DOC("Options: `item`, or what holds the medicine, and `part`, a BodyPartTypeId.");
    luna::set_fx(ut, "treat_part", [](Character& who, const sol::table& opts) -> bool {
        static constexpr auto known = std::to_array<std::string_view>({"item", "part"});
        cata::reject_unknown_options("Character:treat_part", opts, known);
        auto& holder = opts.get<item&>("item");
        auto* const medicine = holder.get_usable_item("heal");
        const auto* const use = medicine ? medicine->get_use("heal") : nullptr;
        const auto* const heal =
            use ? dynamic_cast<const heal_actor*>(use->get_actor_ptr()) : nullptr;
        if (!heal) { return false; }
        auto& healer = *who.as_player();
        who.consume_charges(
            holder,
            heal->finish_using(healer, healer, *medicine, opts.get<bodypart_str_id>("part")));
        return true;
    });
    DOC("Ends the surgery that puts a bionic in, for better or worse.");
    DOC("Options: `bionic`, a BionicDataId, `difficulty`, `success`, the margin of the roll, which is below 0 for a failure, `skill`, and `installer`, a name.");
    luna::set_fx(ut, "finish_bionic_install", [](Character& who, const sol::table& opts) -> void {
        static constexpr auto known = std::to_array<std::string_view>(
            {"bionic", "difficulty", "success", "skill", "installer"});
        cata::reject_unknown_options("Character:finish_bionic_install", opts, known);
        const auto bionic = opts.get<bionic_id>("bionic");
        who.perform_install(
            bionic, bionic->upgraded_bionic, opts.get<int>("difficulty"), opts.get<int>("success"),
            opts.get<int>("skill"), opts.get<std::string>("installer"), bionic->canceled_mutations);
    });
    DOC("Ends the surgery that takes a bionic out, for better or worse.");
    DOC("Options: `bionic`, a BionicDataId, `difficulty`, `success`, the margin of the roll, which is below 0 for a failure, and `skill`.");
    luna::set_fx(ut, "finish_bionic_removal", [](Character& who, const sol::table& opts) -> void {
        static constexpr auto known = std::to_array<std::string_view>(
            {"bionic", "difficulty", "success", "skill"});
        cata::reject_unknown_options("Character:finish_bionic_removal", opts, known);
        who.perform_uninstall(
            opts.get<bionic_id>("bionic"), opts.get<int>("difficulty"), opts.get<int>("success"),
            opts.get<int>("skill"));
    });
    DOC("Whether the character can try to turn a robot into an ally: it is near, not friendly yet, and can be hacked.");
    luna::set_fx(ut, "can_override_robot", [](Character& who, const monster& robot) -> bool {
        return iuse::robotcontrol_can_target(who.as_player(), robot);
    });
    DOC("Walks to a tile next to `pos` and then starts an activity. Returns false if there is no way.");
    DOC_PARAMS("pos", "activity");
    luna::set_fx(
        ut, "walk_next_to",
        [](Character& who, const tripoint_bub_ms& pos, const activity_id& activity) -> bool {
            const auto route = route_adjacent(*who.as_player(), pos);
            if (route.empty()) { return false; }
            who.set_destination(route, std::make_unique<player_activity>(activity));
            return true;
        });
    DOC("Enchants an item with what a piece of furniture offers, and uses up the components. Returns false if they are not at hand.");
    DOC("Options: `item`, `furniture`, a FurnId, and `enchanter`, the id of the offer.");
    luna::set_fx(ut, "enchant_item", [](Character& who, const sol::table& opts) -> bool {
        static constexpr auto known = std::to_array<std::string_view>(
            {"item", "furniture", "enchanter"});
        cata::reject_unknown_options("Character:enchant_item", opts, known);
        return enchanter::enchant_item(
            who,
            {.target = opts.get<item&>("item"),
             .furniture = opts.get<furn_str_id>("furniture"),
             .enchanter_id = opts.get<std::string>("enchanter")});
    });
    DOC("Puts an item at the feet of the character. Asks the avatar where a liquid goes.");
    luna::set_fx(ut, "put_down", [](Character& who, detached_ptr<item>& it) -> void {
        if (it->made_of(LIQUID)) {
            pour_or_spill(who, std::move(it));
        } else {
            get_map().add_item_or_charges(who.bub_pos(), std::move(it));
        }
    });
}

auto reg_npc_work(sol::state& lua) -> void {
    auto ut = known_usertype<npc>(lua);
    DOC("Goes back to what the NPC did before the activity, and forgets its other activities.");
    luna::set_fx(ut, "revert_after_activity", &npc::revert_after_activity);
    DOC("The animal that the NPC wants to ride, or nil.");
    DOC_RETURNS("Monster?");
    luna::set_fx(ut, "get_chosen_mount", [](const npc& who) -> monster* {
        return who.chosen_mount.lock().get();
    });
    DOC("The NPC no longer wants to ride an animal.");
    luna::set_fx(ut, "forget_chosen_mount", [](npc& who) -> void { who.chosen_mount.reset(); });
}

/// How to mend a fault of an item, or nothing if the fault has no such method.
auto get_mending(const item& target, const sol::table& opts, const sol::this_state lua)
    -> sol::optional<sol::table> {
    static constexpr auto known = std::to_array<std::string_view>({"fault", "method"});
    cata::reject_unknown_options("Item:get_mending", opts, known);
    const auto flaw = opts.get<fault_id>("fault");
    const auto* const method =
        flaw.is_valid() ? flaw->find_mending_method(opts.get<std::string>("method")) : nullptr;
    if (!method) { return sol::nullopt; }
    const auto to_optional = [](const std::optional<fault_id>& other) {
        return other ? sol::make_optional(*other) : sol::nullopt;
    };
    return sol::state_view(lua).create_table_with(
        "requirement", &method->requirements.obj(), "message", method->success_msg.translated(),
        "leaves", to_optional(method->fault_left_on(target)), "also_mends",
        to_optional(method->also_mends));
}

auto to_text(const repair_item_actor::attempt_hint result) -> std::string {
    switch (result) {
        case repair_item_actor::AS_SUCCESS:
            return "success";
        case repair_item_actor::AS_RETRY:
            return "retry";
        case repair_item_actor::AS_FAILURE:
            return "failure";
        case repair_item_actor::AS_DESTROYED:
            return "destroyed";
        case repair_item_actor::AS_CANT_USE_TOOL:
            return "cannot_use_tool";
        case repair_item_actor::AS_CANT_YET:
            return "too_hard";
        case repair_item_actor::AS_CANT:
            break;
    }
    return "impossible";
}

/// What a repair of an item would do, its chances and its materials.
auto plan_repair(
    const repair_item_actor& tool, const sol::table& opts, const sol::this_state lua_state)
    -> sol::table {
    static constexpr auto known = std::to_array<std::string_view>({"user", "item"});
    cata::reject_unknown_options("RepairTool:plan", opts, known);
    auto& who = opts.get<Character&>("user");
    const auto& target = opts.get<item&>("item");
    auto lua = sol::state_view(lua_state);
    const auto& user = *static_cast<const player*>(&who);
    auto action = tool.default_action(target, who.get_skill_level(tool.used_skill));
    const auto teaches = action != repair_item_actor::RT_NOTHING;
    const auto [success, damage] = tool.repair_chance(user, target, action);
    if (success <= 0.0f) { action = repair_item_actor::RT_PRACTICE; }
    const auto& nearby = who.crafting_inventory();
    auto counts = std::map<itype_id, int>{};
    for (const auto& material : tool.get_valid_materials(target)) {
        const auto& part = material->repaired_with();
        counts[part] =
            item::count_by_charges(part)
                ? (nearby.has_charges(part, 1) ? nearby.charges_of(part) : 0)
                : (nearby.has_amount(part, 1, false, is_crafting_component)
                       ? nearby.amount_of(part, false)
                       : 0);
    }
    auto materials = lua.create_table();
    for (const auto& [part, count] : counts) {
        materials.add(lua.create_table_with("item", part, "nearby", count));
    }
    return lua.create_table_with(
        "action", repair_item_actor::action_description(action), "teaches", teaches, "success",
        success, "damage", damage, "needed", tool.get_material_amt_needed(target, true),
        "materials", materials);
}

auto reg_snippets(sol::state& lua) -> void {
    DOC("Short texts that the data keeps by category.");
    auto lib = luna::begin_lib(lua, "snippets");
    DOC("A random translated text of a category, or an empty text if it has none.");
    DOC_PARAMS("category");
    luna::set_fx(lib, "random", [](const std::string& category) -> std::string {
        return SNIPPET.random_from_category(category).value_or(translation()).translated();
    });
    luna::finalize_lib(lib);
}

auto reg_repair(sol::state& lua) -> void {
    auto ut = luna::new_usertype<repair_item_actor>(lua, luna::no_bases, luna::no_constructor);
    DOC("The skill that the repair needs and trains.");
    luna::set(ut, "skill", sol::readonly(&repair_item_actor::used_skill));
    DOC("Moves of one attempt.");
    luna::set(ut, "moves", sol::readonly(&repair_item_actor::move_cost));
    DOC("Whether the character can use this tool, which says why not.");
    DOC_PARAMS("user", "tool");
    luna::set_fx(
        ut, "can_use",
        [](const repair_item_actor& r, const Character& who, const item& tool) -> bool {
            return r.can_use_tool(*static_cast<const player*>(&who), tool, true);
        });
    DOC("Whether this tool can repair an item.");
    DOC("Options: `user`, `item`, and `say`, which tells why not.");
    luna::set_fx(ut, "can_repair", [](const repair_item_actor& r, const sol::table& opts) -> bool {
        static constexpr auto known = std::to_array<std::string_view>({"user", "item", "say"});
        cata::reject_unknown_options("RepairTool:can_repair", opts, known);
        return r.can_repair_target(
            *opts.get<Character&>("user").as_player(), opts.get<item&>("item"),
            opts.get_or("say", false));
    });
    DOC("Tries once to repair an item, and uses up the materials.");
    DOC("Options: `user`, `tool` and `item`. Returns `success`, `retry`, `failure`, `destroyed`, `too_hard`, `cannot_use_tool` or `impossible`.");
    luna::
        set_fx(ut, "repair", [](const repair_item_actor& r, const sol::table& opts) -> std::string {
            static constexpr auto known = std::to_array<std::string_view>({"user", "tool", "item"});
            cata::reject_unknown_options("RepairTool:repair", opts, known);
            return to_text(
                r.repair(*opts.get<Character&>("user").as_player(), opts.get<item&>("tool"),
                         opts.get<item&>("item")));
        });
    DOC("Lets the player choose something to repair. Nil if the player chooses nothing.");
    DOC_PARAMS("user", "tool");
    DOC_RETURNS("Item?");
    luna::set_fx(
        ut, "choose_item",
        [](const repair_item_actor& r, Character& who, const item& tool) -> item* {
            return game_menus::inv::repair(*who.as_player(), &r, &tool);
        });
    DOC("What a repair of an item would do. Keys: `action`, its translated name, `teaches`, whether it trains the skill, `success` and `damage`, chances from 0 to 1, `needed`, how much material, and `materials`, a list of `item` and how much of it is `nearby`.");
    DOC("Options: `user` and `item`.");
    DOC_RETURNS("RepairPlan");
    luna::set_fx(ut, "plan", &plan_repair);
}

auto reg_item_work(sol::state& lua) -> void {
    {
        auto ut = known_usertype<item>(lua);
        DOC("Takes out everything that the item holds and is made of.");
        DOC_RETURNS("Detached<Item>[]");
        luna::set_fx(ut, "take_insides", [](item& it, sol::this_state lua) -> sol::table {
            auto taken = it.remove_components();
            std::ranges::move(it.contents.clear_items(), std::back_inserter(taken));
            return cata::to_lua_items(lua, std::move(taken));
        });
        DOC("A copy of the item, with all that is in it.");
        luna::set_fx(ut, "copy", [](const item& it) -> detached_ptr<item> {
            return item::spawn(it);
        });
        DOC("Repairs a fault. Does nothing if the item does not have it.");
        luna::set_fx(ut, "remove_fault", [](item& it, const fault_id& flaw) -> void {
            it.faults.erase(flaw);
        });
    }
    {
        auto ut = known_usertype<item>(lua);
        DOC("This item, or one in it, that has a use action such as `heal`. Nil if none has it.");
        DOC_RETURNS("Item?");
        luna::set_fx(ut, "find_usable", [](item& it, const std::string& use) -> item* {
            return it.get_usable_item(use);
        });
        DOC("What the item can do as a tool for repairs, by its use action such as `repair_item`. Nil if it cannot.");
        DOC_PARAMS("use");
        DOC_RETURNS("RepairTool?");
        luna::set_fx(
            ut, "get_repair_tool",
            [](const item& it, const std::string& use) -> const repair_item_actor* {
                const auto* const action = it.get_use(use);
                return action ? dynamic_cast<const repair_item_actor*>(action->get_actor_ptr())
                              : nullptr;
            });
        DOC("How well the item can start a fire on a tile: below 1 if it needs the sun and there is little of it. Nil if it cannot start fires.");
        DOC_PARAMS("pos");
        DOC_RETURNS("number?");
        luna::set_fx(
            ut, "get_firestarter_light",
            [](const item& it, const tripoint_bub_ms& pos) -> sol::optional<float> {
                const auto* const action = it.type->get_use("firestarter");
                const auto* const starter =
                    action ? dynamic_cast<const firestarter_actor*>(action->get_actor_ptr())
                           : nullptr;
                return starter ? sol::make_optional(starter->light_mod(pos)) : sol::nullopt;
            });
        DOC("Whether the item lies on the map, not in a vehicle or on a character.");
        luna::set_fx(ut, "is_on_map", [](const item& it) -> bool {
            return it.where() == item_location_type::map;
        });
        DOC("Whether the item is a file that needs a device to read it.");
        luna::set_fx(ut, "is_digital_file", [](const item& it) -> bool {
            return is_digital_file(it);
        });
        DOC("Damage of this type that a hit with the item does.");
        luna::set_fx(ut, "get_melee_damage", [](const item& it, const damage_type type) -> int {
            return it.damage_melee(type);
        });
        DOC("Whether a mod fits on this gun as it is now.");
        luna::set_fx(ut, "accepts_gunmod", [](const item& gun, const item& mod) -> bool {
            return gun.is_gunmod_compatible(mod).success();
        });
        DOC("How to mend a fault of the item, or nil if the fault has no such method. Options: `fault`, a FaultId, and `method`, its id.");
        DOC("Keys of what it returns: `requirement`, `message` for the success, `leaves`, a fault that the item then has, and `also_mends`, another fault that goes away.");
        DOC_RETURNS("FaultMending?");
        luna::set_fx(ut, "get_mending", &get_mending);
        DOC("The mods on this gun.");
        luna::set_fx(ut, "get_gunmods", [](item& gun) -> std::vector<item*> {
            return gun.gunmods();
        });
        DOC("Loads ammunition into the item. Returns false if it does not go in.");
        DOC("Options: `user`, `ammo`, an Item, and `count`.");
        luna::set_fx(ut, "load_ammo", [](item& it, const sol::table& opts) -> bool {
            static constexpr auto known = std::to_array<std::string_view>(
                {"user", "ammo", "count"});
            cata::reject_unknown_options("Item:load_ammo", opts, known);
            return it.reload(
                opts.get<Character&>("user"), opts.get<item&>("ammo"), opts.get<int>("count"));
        });
    }
    {
        auto ut = known_usertype<bodypart_str_id>(lua);
        DOC("Translated name of the body part as the object of a sentence.");
        luna::set_fx(ut, "accusative_name", [](const bodypart_str_id& part) -> std::string {
            return body_part_name_accusative(part.id());
        });
    }
    {
        auto ut = known_usertype<bionic_data>(lua);
        DOC("Body parts that this bionic takes room in.");
        luna::set_fx(
            ut, "get_occupied_parts", [](const bionic_data& kind) -> std::vector<bodypart_str_id> {
                return get_occupied_bodyparts(kind.id)
                     | std::views::transform([](const auto& part) { return part.id(); })
                     | std::ranges::to<std::vector>();
            });
    }
    {
        auto ut = known_usertype<spell>(lua);
        DOC("The skill that the spell uses and trains.");
        luna::set_fx(ut, "get_skill", [](const spell& s) -> skill_id { return s.skill(); });
        DOC("How hard the spell is to cast.");
        luna::set_fx(ut, "get_difficulty", [](const spell& s) -> int {
            return s.get_difficulty();
        });
    }
    {
        auto ut = known_usertype<inventory>(lua);
        DOC("Whether one of the items has this flag.");
        luna::
            set_fx(ut, "has_item_with_flag", [](const inventory& inv, const flag_id& flag) -> bool {
                return inv.has_item_with([&flag](const item& it) { return it.has_flag(flag); });
            });
    }
    {
        auto ut = known_usertype<harvest_entry>(lua);
        DOC("Flags that the items get.");
        luna::set_prop(ut, "flags", [](const harvest_entry& entry) -> std::vector<flag_id> {
            return entry.flags;
        });
        DOC("Faults that the items get.");
        luna::set_prop(ut, "faults", [](const harvest_entry& entry) -> std::vector<fault_id> {
            return entry.faults;
        });
    }
    {
        auto ut = known_usertype<mtype>(lua);
        DOC("Translated text to show when someone butchers this type.");
        luna::set_fx(ut, "get_harvest_message", [](const mtype& type) -> std::string {
            return type.harvest->message();
        });
        DOC("Field type of the gibs this type leaves, such as `fd_gibs_flesh`. Nil if it leaves none.");
        DOC_RETURNS("FieldTypeId?");
        luna::set_fx(ut, "get_gib_type", [](const mtype& type) -> sol::optional<field_type_str_id> {
            const auto gibs = type.gibType();
            return gibs == fd_null ? sol::nullopt : sol::make_optional(gibs.id());
        });
    }
}

/// Splatters a tile and draws trails from there to random tiles around it.
auto splatter(map& here, const sol::table& opts) -> void {
    static constexpr auto known = std::to_array<std::string_view>(
        {"pos", "type", "amount", "trails", "radius"});
    cata::reject_unknown_options("Map:splatter", opts, known);
    const auto pos = opts.get<tripoint_bub_ms>("pos");
    const auto type = opts.get<field_type_str_id>("type").id();
    here.add_splatter(type, pos, opts.get_or("amount", 0));
    const auto around = here.points_in_radius(pos, opts.get_or("radius", 1));
    for (auto trails = opts.get_or("trails", 0); trails > 0; --trails) {
        here.add_splatter_trail(type, pos, random_entry(around));
    }
}

auto reg_map_work(sol::state& lua) -> void {
    auto ut = known_usertype<map>(lua);
    DOC("The first tile around here whose terrain, furniture or working vehicle part has a flag, or nil.");
    DOC("Options: `pos`, `flag` and `radius`, the reach of the crafting inventory if left out.");
    DOC_RETURNS("TripointBubMs?");
    luna::set_fx(
        ut, "find_flag_near",
        [](map& here, const sol::table& opts) -> sol::optional<tripoint_bub_ms> {
            static constexpr auto known = std::to_array<std::string_view>(
                {"pos", "flag", "radius"});
            cata::reject_unknown_options("Map:find_flag_near", opts, known);
            const auto flag = opts.get<std::string>("flag");
            for (const auto& pos : here.points_in_radius(
                     opts.get<tripoint_bub_ms>("pos"), opts.get_or("radius", PICKUP_RANGE))) {
                if (here.has_flag(flag, pos) || here.veh_at(pos).part_with_feature(flag, true)) {
                    return pos;
                }
            }
            return sol::nullopt;
        });
    DOC("Whether furniture or a vehicle around here has a flat surface to work on, as near as the crafting inventory reaches.");
    luna::set_fx(ut, "has_table_near", [](map& here, const tripoint_bub_ms& pos) -> bool {
        return here.has_nearby_table(pos, PICKUP_RANGE);
    });
    DOC("Splatters a tile with blood or gibs.");
    DOC("Options: `pos`, `type`, a FieldTypeId, `amount`, and how many `trails` to draw to random tiles within `radius`.");
    luna::set_fx(ut, "splatter", &splatter);
    DOC("Whether a fire could start on a tile.");
    luna::set_fx(ut, "is_flammable", [](map& here, const tripoint_bub_ms& pos) -> bool {
        return here.is_flammable(pos);
    });
    DOC("Whether something on a tile catches fire from a spark.");
    luna::set_fx(ut, "has_tinder_at", [](map& here, const tripoint_bub_ms& pos) -> bool {
        return here.tinder_at(pos);
    });
}

/// Goes out from `from` through connected woods until some tile around has something new to show.
auto reveal_woods(const Character& who, const int radius) -> bool {
    auto& overmaps = get_overmapbuffer(who.get_dimension());
    const auto is_natural = [](const oter_id& ter) -> bool {
        return ter->is_wooded() || ter->get_name() == "field";
    };
    const auto from = who.abs_omt_pos();
    auto seen = std::unordered_set<tripoint_abs_omt>{from};
    auto next = std::queue<tripoint_abs_omt>{};
    next.push(from);
    while (!next.empty()) {
        const auto pos = next.front();
        next.pop();
        auto found = overmap_notes::discovery(overmaps);
        if (found.reveal({.center = pos, .radius = radius, .filter = is_natural})) {
            // Also ends when the server refuses, or the search would go on over ever new land.
            return found.commit().count > 0;
        }
        for (const auto& neighbor : points_in_radius(pos, 1)) {
            if (seen.insert(neighbor).second && overmaps.ter(neighbor)->is_wooded()) {
                next.push(neighbor);
            }
        }
    }
    return false;
}

} // namespace

auto cata::detail::reg_activity_work(sol::state& lua) -> void {
    reg_activity(lua);
    reg_character_work(lua);
    reg_item_work(lua);
    reg_npc_work(lua);
    reg_repair(lua);
    reg_snippets(lua);
    reg_map_work(lua);
    {
        auto ut = known_usertype<Character>(lua);
        DOC("Shows the character the nearest unknown woods and fields that connected woods lead to, up to `radius` overmap tiles from them. Returns false if there are none left.");
        DOC_PARAMS("radius");
        luna::set_fx(ut, "reveal_woods", &reveal_woods);
    }
}
