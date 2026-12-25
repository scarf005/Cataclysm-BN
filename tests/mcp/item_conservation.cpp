#include "item_conservation.h"

#include "avatar.h"
#include "catch/catch.hpp"
#include "construction_partial.h"
#include "engine_client/engine_client_contract.h"
#include "game.h"
#include "game_client/client_memory.h"
#include "input.h"
#include "item.h"
#include "itype.h"
#include "json.h"
#include "map/map.h"
#include "mcp/mcp_session.h"
#include "player_activity.h"
#include "rng.h"
#include "vehicle/vehicle.h"
#include "vehicle/vpart_position.h"

#include <algorithm>
#include <map>
#include <optional>
#include <ranges>
#include <sstream>

namespace item_conservation {
namespace {

/// Amounts by (type and damage, place): charges of a charges item, else items.
using census = std::map<std::pair<std::string, std::string>, std::int64_t>;

auto count(census& into, const item& thing, const std::string& place) -> void {
    const auto type = thing.typeId().str();
    const auto key = type + "#" + std::to_string(thing.damage());
    into[{key, place}] += thing.count_by_charges() ? thing.charges : 1;
    if (!thing.count_by_charges() && thing.charges > 0) {
        // What a gun is loaded with is the ammunition it was loaded from.
        const auto ammo = thing.is_gun() ? thing.ammo_current() : itype_id::NULL_ID();
        into[{ammo.is_null() ? key + "#charges" : ammo.str() + "#0", place}] += thing.charges;
    }
    for (const auto* held : thing.contents.all_items_top()) { count(into, *held, place); }
}

/// The item as a save holds it and a load makes it.
auto reloaded(const item& thing) -> detached_ptr<item> {
    auto text = std::ostringstream{};
    auto out = JsonOut{text};
    thing.serialize(out);
    auto stream = std::istringstream{text.str()};
    auto in = JsonIn{stream};
    return item::spawn(in);
}

/// What the avatar holds and what lies on and around its square; `loaded` counts it as read back
/// from a save.
auto owned(const tripoint_bub_ms& around, const bool loaded) -> census {
    auto result = census{};
    const auto add = [&](const item& thing, const std::string& place) {
        if (loaded) {
            const auto copy = reloaded(thing);
            count(result, *copy, place);
        } else {
            count(result, thing, place);
        }
    };
    auto& you = get_avatar();
    auto& here = get_map();
    if (you.is_armed()) { add(you.primary_weapon(), "hands"); }
    for (const auto* worn : you.worn) { add(*worn, "worn"); }
    for (const auto* stack : you.inv_const_slice()) {
        for (const auto* thing : *stack) { add(*thing, "inventory"); }
    }
    for (const auto& at : here.points_in_radius(around, 1)) {
        for (const auto* thing : here.i_at(at)) { add(*thing, "ground"); }
        if (const auto cargo = here.veh_at(at).part_with_feature("CARGO", false)) {
            for (const auto* thing : cargo->vehicle().get_items(cargo->part_index())) {
                add(*thing, "vehicle");
            }
        }
        if (const auto* const unfinished = here.partial_con_at(at)) {
            for (const auto* thing : unfinished->components) { add(*thing, "construction"); }
        }
    }
    std::erase_if(result, [](const auto& entry) { return entry.second == 0; });
    return result;
}

auto totals(const census& all) -> std::map<std::string, std::int64_t> {
    auto result = std::map<std::string, std::int64_t>{};
    for (const auto& [key, amount] : all) { result[key.first] += amount; }
    return result;
}

auto unmoved(census all, const std::set<std::string>& movable) -> census {
    std::erase_if(all, [&](const auto& entry) {
        return movable.contains(entry.first.first.substr(0, entry.first.first.find('#')));
    });
    return all;
}

auto without_liquids(census all) -> census {
    std::erase_if(all, [](const auto& entry) {
        const auto& type = entry.first.first;
        return itype_id(type.substr(0, type.find('#')))->phase == LIQUID;
    });
    return all;
}

auto difference(const census& before, const census& after) -> std::string {
    auto text = std::string{};
    const auto note = [&](const auto& key, const std::int64_t was, const std::int64_t is) {
        if (was != is) {
            text += " " + key.first + "@" + key.second + ":" + std::to_string(was) + "->"
                  + std::to_string(is);
        }
    };
    for (const auto& [key, amount] : before) {
        const auto found = after.find(key);
        note(key, amount, found == after.end() ? 0 : found->second);
    }
    for (const auto& [key, amount] : after) {
        if (!before.contains(key)) { note(key, 0, amount); }
    }
    return text;
}

auto printable(const std::string& keys) -> std::string {
    auto result = std::string{};
    for (const auto key : keys) { result += key == '\n' ? std::string{"\\n"} : std::string{key}; }
    return result.empty() ? "cancel" : result;
}

/// The client is gone or the prompt takes no answer: the branch ends here.
struct abandoned {};

struct branch {
    std::string keys;
    /// The read at which the client has fallen behind.
    std::optional<int> behind_at = std::nullopt;
};

struct outcome {
    /// Each prompt read, as the client sees the screen, or empty where nothing compares it.
    std::vector<std::string> screens;
    census before;
    census after;
    std::optional<census> saved;
    std::set<std::string> movable;
    int moves_spent = 0;
    bool costs_when_refused = false;
    /// Liquid was poured out: on the ground it is a wet square, not an item.
    bool poured = false;
    /// The client fell behind and nothing was saved: the last save stays and this state is gone.
    bool discarded = false;
    bool stuck = false;
};

auto screen_now() -> std::string {
    const auto boundary = engine_client::capture_boundary(
        {.epoch = "conservation",
         .ready = {.phase = "waiting_for_input",
                   .game_ready = true,
                   .accepts_interaction_commands = true}});
    return boundary ? engine_client::serialize_boundary(*boundary) : std::string{};
}

auto timeout_event() -> input_event {
    auto event = input_event{};
    event.type = input_event_t::timeout;
    return event;
}

/// One branch: a state, one of the commands it offers and the answers given to it.
struct branch_of {
    const state& where;
    const family& commands;
    std::size_t at = 0;
    const branch& path;
};

auto run_branch(const branch_of& of) -> outcome {
    auto result = outcome{};
    rng_set_engine_seed(1);
    of.where.setup();
    const auto around = get_avatar().bub_pos();
    const auto offered = of.commands.offered();
    const auto& chosen = offered.at(of.at);
    result.movable = chosen.movable;
    result.costs_when_refused = chosen.costs_when_refused;
    result.before = owned(around, false);

    auto reads = 0;
    auto behind = false;
    auto parting = bn::mcp::parting_save{[&] { result.saved = owned(around, true); }};
    game_client::memory::set_input_provider([&](const int /*timeout*/) {
        if (engine_client::map_reads_input()) {
            if (behind && !result.saved) { parting.cancels_prompt(); }
            return timeout_event();
        }
        const auto read = reads++;
        const auto given = static_cast<int>(of.path.keys.size());
        behind = behind || (of.path.behind_at && read >= *of.path.behind_at);
        // The search compares only the prompt after the answers with the one before it.
        const auto is_compared = !behind && (read == given || read + 1 == given);
        result.screens.push_back(is_compared ? screen_now() : std::string{});
        if (behind) {
            if (!parting.cancels_prompt()) { throw abandoned{}; }
            return input_event(KEY_ESCAPE, input_event_t::keyboard);
        }
        if (read > 60) { throw abandoned{}; }
        if (read < given) { return input_event(of.path.keys[read], input_event_t::keyboard); }
        constexpr auto refusals = std::array<int, 3>{KEY_ESCAPE, 'N', 'q'};
        // Taken-out liquid has to go somewhere: its menu comes back until it is poured out, here on
        // the character's own square.
        constexpr auto pours = std::array<int, 2>{'g', '.'};
        const auto later = read - given;
        result.poured = result.poured || later >= 12;
        const auto key =
            later < 12 ? refusals[later % refusals.size()] : pours[later % pours.size()];
        return input_event(key, input_event_t::keyboard);
    });

    auto& you = get_avatar();
    const auto moves = you.get_moves();
    auto gained = 0;
    const auto map_read = [] {
        auto context = get_default_mode_input_context();
        context.handle_input(0);
    };
    try {
        chosen.run();
        for (auto turn = 0; you.activity && turn < 200; ++turn) {
            map_read();
            gained += you.get_speed();
            you.moves += you.get_speed();
            while (you.moves > 0 && you.activity) { you.activity->do_turn(you); }
        }
        map_read();
    } catch (const abandoned&) { result.stuck = !behind; }
    game_client::memory::set_input_provider({});
    result.moves_spent = moves + gained - you.get_moves();
    result.after = owned(around, false);
    result.discarded = behind && !result.saved;
    if (result.poured) {
        result.before = without_liquids(std::move(result.before));
        result.after = without_liquids(std::move(result.after));
    }
    return result;
}

/// The broken rules of one branch, by name.
auto broken(const outcome& seen) -> std::vector<std::pair<std::string, std::string>> {
    auto result = std::vector<std::pair<std::string, std::string>>{};
    if (seen.stuck) { result.emplace_back("a prompt takes no answer", ""); }
    const auto check = [&](const census& now, const std::string& of) {
        if (totals(now) != totals(seen.before)) {
            result.emplace_back(of + "amounts changed", difference(seen.before, now));
        } else if (unmoved(now, seen.movable) != unmoved(seen.before, seen.movable)) {
            result.emplace_back(
                of + "moved what is not of the row",
                difference(unmoved(seen.before, seen.movable), unmoved(now, seen.movable)));
        }
    };
    if (seen.discarded) { return result; }
    if (seen.saved) {
        check(*seen.saved, "in the save, ");
    } else {
        check(seen.after, "");
        if (seen.after == seen.before && seen.moves_spent != 0 && !seen.costs_when_refused) {
            result.emplace_back("moves spent for nothing", " " + std::to_string(seen.moves_spent));
        }
    }
    return result;
}

} // namespace

auto amounts_around(const tripoint_bub_ms& at) -> std::map<std::string, std::int64_t> {
    return totals(owned(at, false));
}

auto types_of(const item& thing) -> std::set<std::string> {
    auto result = std::set<std::string>{thing.typeId().str()};
    if (thing.is_gun()) { result.insert(thing.ammo_current().str()); }
    for (const auto* held : thing.contents.all_items_top()) { result.merge(types_of(*held)); }
    return result;
}

auto explore(const std::vector<state>& states, const family& commands, const limits& bounds)
    -> report {
    auto result = report{};
    for (const auto& where : states) {
        where.setup();
        const auto offered = commands.offered();
        for (const auto at : std::views::iota(std::size_t{0}, offered.size())) {
            auto found = std::set<std::string>{};
            const auto judge = [&](const outcome& seen, const branch& path) {
                for (const auto& [rule, detail] : broken(seen)) {
                    if (!found.insert(rule).second) { continue; }
                    result.failures.push_back(
                        commands.name + " | " + where.name + " | " + offered[at].label + " | keys "
                        + printable(path.keys)
                        + (path.behind_at ? ", behind at read " + std::to_string(*path.behind_at)
                                          : "")
                        + " | " + rule + detail);
                }
            };
            auto queue = std::vector<std::string>{""};
            auto runs = 0;
            for (auto next = std::size_t{0}; next < queue.size(); ++next) {
                if (runs >= bounds.runs) {
                    result.cut += static_cast<int>(queue.size() - next);
                    break;
                }
                const auto path = branch{.keys = queue[next]};
                const auto seen = run_branch({where, commands, at, path});
                ++runs;
                judge(seen, path);
                const auto length = path.keys.size();
                // No prompt after these answers, or the last key was ignored.
                if (seen.screens.size() <= length
                    || (length > 0 && seen.screens[length] == seen.screens[length - 1])) {
                    continue;
                }
                const auto behind =
                    branch{.keys = path.keys, .behind_at = static_cast<int>(length)};
                judge(run_branch({where, commands, at, behind}), behind);
                ++runs;
                ++result.behind_runs;
                if (static_cast<int>(length) >= bounds.depth) {
                    ++result.cut;
                    continue;
                }
                for (const auto key : bounds.answers) { queue.push_back(path.keys + key); }
            }
            result.runs += runs;
        }
    }
    return result;
}

} // namespace item_conservation
