#include "overmap_store.h" // IWYU pragma: associated

#include "action_time_scale.h"
#include "cached_options.h"
#include "debug.h"
#include "engine_client/calculation.h"
#include "game.h"
#include "game/save_version.h"
#include "horde_rules.h"
#include "json.h"
#include "map/map.h"
#include "mongroup.h"
#include "monster.h"
#include "mtype.h"
#include "options.h"
#include "overmap.h"
#include "overmapbuffer.h"
#include "overmapbuffer_registry.h"
#include "rng.h"
#include "translations.h"
#include "world.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <exception>
#include <functional>
#include <map>
#include <mutex>
#include <nlohmann/json.hpp>
#include <ranges>
#include <set>
#include <sstream>
#include <stdexcept>
#include <unordered_map>
#include <utility>
#include <vector>

namespace overmap_store {
namespace {
using nlohmann::json;

/// Guarded because world::open() can run on worker threads while discards run on the game thread.
auto deferred_mutex = std::mutex{};
auto deferred_discards = std::map<dimension_id, std::uint64_t>{};
thread_local auto tile_batch_depth = 0;

auto key(const overmap& om) -> json {
    return {{"dimension", om.get_dimension_id().str()}, {"overmap", {om.pos().x(), om.pos().y()}}};
}

auto update(const tile& edit) -> json {
    const auto& [p, id] = edit;
    return {{"at", {p.x(), p.y(), p.z()}}, {"id", id.id().str()}};
}

auto saved_groups(const overmap& om) -> std::string {
    return g->get_active_world()->request("overmaps.groups", key(om)).result.at("groups").dump();
}
} // namespace

auto open(const overmap& om) -> void { g->get_active_world()->request("overmaps.open", key(om)); }

auto create(const overmap& om, std::string_view document) -> void {
    g->get_active_world()->request("overmaps.create", key(om), document);
}

auto set(const overmap& om, const tile& edit) -> void {
    auto params = key(om);
    params.update(update(edit));
    g->get_active_world()->request("overmaps.set", std::move(params));
}

auto set_batch(const overmap& om, std::span<const tile> edits) -> void {
    if (edits.empty()) { return; }
    constexpr auto chunk = size_t{4096};
    for (auto offset = size_t{0}; offset < edits.size(); offset += chunk) {
        const auto slice = edits.subspan(offset, std::min(chunk, edits.size() - offset));
        auto params = key(om);
        auto& updates = params["updates"];
        for (const auto& edit : slice) { updates.push_back(update(edit)); }
        g->get_active_world()->request("overmaps.set_batch", std::move(params));
    }
}

auto decay(const overmap& om) -> std::string {
    g->get_active_world()->request("overmaps.decay", key(om));
    return saved_groups(om);
}

auto flush_all() -> void {
    if (!session()) { return; }
    for_each_overmapbuffer([](const dimension_id&, overmapbuffer& buffer) {
        for (const auto* om : buffer.loaded_overmaps()) { om->flush_store(); }
    });
}

auto discard(const dimension_id& dim) -> void {
    const auto active = session();
    if (!active) { return; }
    if (g->get_active_world()->is_save_tx_active()) {
        const auto guard = std::lock_guard(deferred_mutex);
        deferred_discards[dim] = *active;
        return;
    }
    g->get_active_world()->request("overmaps.discard", {{"dimension", dim.str()}});
}

auto forget_world() -> void {
    const auto guard = std::lock_guard(deferred_mutex);
    deferred_discards.clear();
}

auto finish_save() -> void {
    auto pending = std::map<dimension_id, std::uint64_t>{};
    {
        const auto guard = std::lock_guard(deferred_mutex);
        pending = std::exchange(deferred_discards, {});
    }
    for (const auto& [dim, handle] : pending) {
        if (session() != handle) { continue; }
        try {
            discard(dim);
        } catch (const std::exception& err) {
            // A completed commit cannot be rolled back.
            DebugLog(DL::Error, DC::Map) << "Could not discard overmaps: " << err.what();
        }
    }
}

/// The members of an overmap that a horde request reads and replaces.
struct group_access {
    static auto lock(const overmap& om) -> std::unique_lock<std::recursive_mutex> {
        return std::unique_lock(*om.groups_mutex);
    }
    static auto groups(const overmap& om) -> const std::multimap<tripoint_om_sm, mongroup>& {
        return om.zg;
    }
    static auto is_dirty(const overmap& om) -> bool { return om.groups_dirty; }
    static auto revision(const overmap& om) -> std::uint64_t { return om.groups_revision; }
    /// Send the groups of the engine again with the next flush.
    static auto invalidate(overmap& om) -> void { om.groups_dirty = true; }
    static auto replace(overmap& om, const std::string& saved) -> void {
        auto bins = std::istringstream(saved);
        auto input = JsonIn(bins);
        om.replace_groups(input);
        om.groups_dirty = false;
    }
    static auto at(overmap& om, const tripoint_abs_sm& pos) {
        return om.zg.equal_range(project_remain<coords::om>(pos).remainder_tripoint);
    }
    /// Offer the groups at `at` to `change` until it takes one.
    static auto edit(
        overmap& om, const tripoint_abs_sm& at, const std::function<auto(mongroup&)->bool>& change)
        -> void {
        const auto [first, last] = group_access::at(om, at);
        for (auto it = first; it != last; ++it) {
            if (it->second.abs_pos == at && change(it->second)) {
                om.groups_dirty = true;
                return;
            }
        }
    }
};

namespace {

auto is_nemesis(const mongroup& group) -> bool { return group.horde_behaviour == "nemesis"; }
auto is_ordinary_horde(const mongroup& group) -> bool { return group.horde && !is_nemesis(group); }

auto written(const auto& value) -> json {
    auto stream = std::ostringstream{};
    auto out = JsonOut(stream);
    value.serialize(out);
    return json::parse(stream.view());
}

auto position(const tripoint_abs_sm& p) -> json { return {p.x(), p.y(), p.z()}; }
auto position(const json& p) -> tripoint_abs_sm {
    return tripoint_abs_sm(p.at(0).get<int>(), p.at(1).get<int>(), p.at(2).get<int>());
}

/// Overmaps in one horde request, flushed to the server. Their groups stay locked until the answer
/// is applied, so that a group which another thread adds in between is not lost.
class group_batch {
public:
    explicit group_batch(
        const std::vector<overmap*>& taking_part, const std::vector<overmap*>& receiving = {}) {
        auto maps = taking_part;
        maps.insert(maps.end(), receiving.begin(), receiving.end());
        // One order for all batches. Transfers back off while they wait for a second lock.
        std::ranges::sort(maps, {}, [](const overmap* om) { return om->pos().raw(); });
        const auto repeated = std::ranges::unique(maps);
        maps.erase(repeated.begin(), repeated.end());
        for (auto* const om : maps) {
            locks_.push_back(group_access::lock(*om));
            if (group_access::is_dirty(*om)) { borrowed_.push_back(om); }
            (!om->failed_to_load() && om->flush_store() ? owned_ : closed_).push_back(om);
        }
        for (auto* const om : taking_part) {
            if (std::ranges::contains(owned_, om)) {
                taking_part_.push_back(om);
            } else if (!om->failed_to_load()) {
                left_.push_back(om);
            }
        }
    }

    /// A signal keeps borrowed groups alive. A script may edit them again after the flush,
    /// including on maps where no horde reacted.
    auto keep_borrows() const -> void {
        for (auto* const om : borrowed_) { group_access::invalidate(*om); }
    }

    auto is_dirty() const -> bool {
        return std::ranges::any_of(owned_, [](const overmap* om) {
            return group_access::is_dirty(*om);
        });
    }

    auto revisions() const -> std::vector<std::uint64_t> {
        return owned_
             | std::views::transform([](const overmap* om) { return group_access::revision(*om); })
             | std::ranges::to<std::vector>();
    }

    auto for_each_group(const auto& visit) const -> void {
        for (const auto* const om : taking_part_) {
            for (const auto& [at, group] : group_access::groups(*om)) { visit(group); }
        }
    }

    auto find(const json& at) const -> overmap* {
        const auto pos = point_abs_om(at.at(0).get<int>(), at.at(1).get<int>());
        const auto found = std::ranges::find(owned_, pos, [](const overmap* om) {
            return om->pos();
        });
        return found == owned_.end() ? nullptr : *found;
    }

    auto taking_part() const -> const std::vector<overmap*>& { return taking_part_; }
    /// Those that would take part if the server owned them.
    auto left() const -> const std::vector<overmap*>& { return left_; }

    auto params() const -> json {
        auto result = json{{"overmaps", json::array()}};
        for (const auto* const om : taking_part_) {
            result["dimension"] = om->get_dimension_id().str();
            result["overmaps"].push_back({om->pos().x(), om->pos().y()});
        }
        return result;
    }

    /// What must not receive a group: broken saves, and what the server does not own.
    auto unreadable() const -> json {
        auto result = json::array();
        for (const auto* const om : closed_) { result.push_back({om->pos().x(), om->pos().y()}); }
        return result;
    }

    /// Take the changed groups over, all or nothing. After a failure the engine's groups stand and
    /// go to the server again, so neither side keeps half of the change.
    auto refresh(const json& answer) const -> void {
        auto changed = std::vector<std::pair<overmap*, std::string>>{};
        try {
            for (const auto& at : answer.at("changed")) {
                auto* const om = find(at);
                // open_destinations() loads every saved overmap that can receive a group.
                if (!om) {
                    throw std::runtime_error(
                        "the server moved a group to overmap " + at.dump()
                        + ", which the engine has not loaded");
                }
                changed.emplace_back(om, saved_groups(*om));
            }
        } catch (...) {
            for (auto* const om : owned_) { group_access::invalidate(*om); }
            throw;
        }
        for (const auto& [om, groups] : changed) { group_access::replace(*om, groups); }
    }

private:
    std::vector<overmap*> borrowed_;
    std::vector<overmap*> taking_part_;
    std::vector<overmap*> left_;
    std::vector<overmap*> owned_;
    std::vector<overmap*> closed_;
    std::vector<std::unique_lock<std::recursive_mutex>> locks_;
};

auto has_group(const std::vector<overmap*>& maps, const auto& wanted) -> bool {
    return std::ranges::any_of(maps, [&](const overmap* om) {
        const auto guard = group_access::lock(*om);
        return std::ranges::any_of(group_access::groups(*om) | std::views::values, wanted);
    });
}

auto ask(const std::string& method, const json& params) -> json {
    return g->get_active_world()->request("overmaps." + method, params).result;
}

/// Whether the world has a server. Then it alone changes hordes, and it changes nothing while a
/// save is open. A rule of the engine would change groups behind the save, so there is no way
/// around.
auto has_server_world() -> bool {
    if (!session()) { return false; }
    if (g->get_active_world()->is_save_tx_active()) {
        throw std::runtime_error("hordes cannot change while a save is open");
    }
    return true;
}

struct departures {
    const std::vector<overmap*>& maps;
    /// How far a group can walk in this step. Nothing for one that is not handed over.
    std::function<auto(const mongroup&)->std::optional<int>> reach;
};
/// Load the saved overmaps that a group could reach in this step, as the engine finds out only so
/// whether one is readable. This also keeps a group from arriving on land that is loaded later from
/// an older save. Holds no lock while it loads, because a loaded overmap hands over groups itself.
auto open_destinations(overmapbuffer& buffer, const departures& from) -> std::vector<overmap*> {
    auto positions = std::set<point_abs_om>{};
    for (const auto* const om : from.maps) {
        const auto guard = group_access::lock(*om);
        for (const auto& [at, group] : group_access::groups(*om)) {
            const auto reach = from.reach(group);
            if (!reach || group.empty()) { continue; }
            const auto step = *reach;
            for (const auto& corner :
                 {point(-step, -step), point(step, -step), point(-step, step), point(step, step)}) {
                const auto pos = project_to<coords::om>(group.abs_pos.xy() + corner);
                if (pos != om->pos()) { positions.insert(pos); }
            }
        }
    }
    auto found = std::vector<overmap*>{};
    for (const auto& pos : positions) {
        if (auto* const om = buffer.get_existing(pos)) { found.push_back(om); }
    }
    return found;
}

/// The speeds of the hordes that roll for a step.
class horde_speeds {
public:
    auto add(const mongroup& group) -> void {
        if (!group.horde) { return; }
        for (const auto& member : group.monsters) {
            speeds_["members"][member.type->id.str()] = std::max(0, member.type->speed);
        }
        auto& groups = speeds_["groups"];
        if (!group.monsters.empty() || groups.contains(group.type.str())) { return; }
        // A group type without monsters has no mean, and never moves.
        const auto speed = group.avg_speed();
        groups[group.type.str()] = std::isfinite(speed) ? std::max(0.0f, speed) : 0.0f;
    }
    auto value() const -> const json& { return speeds_; }

private:
    json speeds_ =
        {{"groups", json::object()},
         {"members", json::object()},
         {"scale", action_time_scale::scaled_overmap_horde_speed(1.0)}};
};

/// The stored monsters that can join a horde. The answer names them by their index.
class stray_list {
public:
    explicit stray_list(const std::vector<overmap*>& maps) {
        if (!get_option<bool>("WANDER_SPAWNS")) { return; }
        for (auto* const om : maps) {
            for (auto it = om->monster_map->begin(); it != om->monster_map->end(); ++it) {
                if (it->first.z() != 0 || !horde_rules::may_join(it->second)) { continue; }
                auto record = written(it->second);
                // The record leaves out an attraction that was not drawn yet.
                const auto attraction = record.value("horde_attraction", 0);
                if (attraction == MHA_NEVER) { continue; }
                records_.push_back(
                    {{"at", position(project_combine(om->pos(), it->first))},
                     {"attraction", attraction},
                     {"outdoors", get_map().is_outside(it->second.bub_pos())},
                     {"monster", std::move(record)}});
                strays_.push_back({.om = om, .it = it});
            }
        }
    }

    auto records() const -> const json& { return records_; }

    auto apply(const json& answer) const -> void {
        for (const auto& drawn : answer.at("attraction")) {
            strays_.at(drawn.at(0).get<size_t>())
                .it->second.set_horde_attraction(
                    static_cast<monster_horde_attraction>(drawn.at(1).get<int>()));
        }
        for (const auto& index : answer.at("joined")) {
            const auto& stray = strays_.at(index.get<size_t>());
            stray.om->monster_map->erase(stray.it);
        }
    }

private:
    struct stray {
        overmap* om;
        std::unordered_multimap<tripoint_om_sm, monster>::iterator it;
    };
    json records_ = json::array();
    std::vector<stray> strays_;
};

auto read_group(const json& saved) -> mongroup {
    const auto reading = scoped_save_version(savegame_version);
    auto text = std::istringstream(saved.dump());
    auto input = JsonIn(text);
    auto group = mongroup();
    group.deserialize(input);
    return group;
}

/// The members that a noise does not change, to find a horde again after its script made one.
auto identity(mongroup group) -> json {
    group.abs_pos = tripoint_abs_sm::zero();
    group.target = tripoint_abs_sm::zero();
    group.interest = 0;
    return written(group);
}

/// The scripts of one advance. A script runs once for each horde, although the server can ask about
/// the same horde again.
class script_runs {
public:
    explicit script_runs(const group_batch& batch): batch_(batch) {}

    /// Decide for all hordes that are due. Returns nothing if a script changed groups in another
    /// way, such as with a noise or a new horde. The keys count groups, so ask for new ones then.
    auto decide(const json& undecided) -> std::optional<json> {
        const auto before = batch_.revisions();
        auto decisions = json::object();
        ++rounds_;
        for (auto& run : runs_) { run.used = false; }
        for (const auto& due : undecided) {
            const auto group = read_group(due.at("group"));
            auto found = std::ranges::find_if(runs_, [&, asked = identity(group)](const run& old) {
                return !old.used && old.overmap == due.at("overmap") && old.at == due.at("at")
                    && old.asked == asked;
            });
            if (found == runs_.end()) {
                runs_.push_back(start({.due = due, .group = group}));
                found = std::prev(runs_.end());
            }
            found->used = true;
            decisions[due.at("key").get<std::string>()] = found->decision;
        }
        if (!batch_.is_dirty() && batch_.revisions() == before) { return decisions; }
        keep_edits();
        return std::nullopt;
    }

    auto groups() const { return runs_ | std::views::transform(&run::group); }

private:
    struct run {
        json overmap;
        json at;
        json asked;
        mongroup group;
        json decision;
        bool used = false;
    };
    struct question {
        const json& due;
        mongroup group;
    };

    auto start(question horde) const -> run {
        auto result = run{
            .overmap = horde.due.at("overmap"),
            .at = horde.due.at("at"),
            .asked = identity(horde.group),
            .group = std::move(horde.group),
            .decision = {}};
        auto choice = horde_rules::choice{};
        // A script that makes a due horde each time would go on forever.
        constexpr auto most_rounds = 16;
        if (rounds_ <= most_rounds) {
            result.group.abs_pos = position(result.at);
            choice = horde_rules::run_script(result.group);
        } else {
            debugmsg("The horde script `%s` keeps making hordes. The last ones choose without it.",
                     result.group.horde_behaviour);
        }
        // The position is not a member of the saved group.
        result.group.abs_pos = tripoint_abs_sm::zero();
        result.decision = {{"group", written(result.group)}};
        if (choice.target) { result.decision["target"] = position(*choice.target); }
        if (choice.interest) { result.decision["interest"] = *choice.interest; }
        return result;
    }

    /// A horde that heard a noise can be due no longer, so its decision is not used. It then
    /// follows the noise, but what the script changed in the group must stay.
    auto keep_edits() -> void {
        for (auto& run : runs_) {
            const auto edited = identity(run.group);
            if (edited == run.asked) { continue; }
            group_access::edit(*batch_.find(run.overmap), position(run.at), [&](mongroup& live) {
                auto drawn = live;
                if (drawn.horde_behaviour.empty()) {
                    drawn.horde_behaviour = run.asked.at("horde_behaviour").get<std::string>();
                }
                if (identity(drawn) != run.asked) { return false; }
                auto next = run.group;
                next.abs_pos = live.abs_pos;
                next.target = live.target;
                next.interest = live.interest;
                live = std::move(next);
                return true;
            });
            run.asked = edited;
        }
    }

    const group_batch& batch_;
    std::vector<run> runs_;
    int rounds_ = 0;
};

} // namespace

auto tell_legacy(const overmap& om) -> void {
    const auto active = session();
    if (!active) { return; }
    DebugLog(DL::Warn, DC::Map) << "Overmap " << om.pos().to_string()
                                << " is from before version 30, so the server cannot take it.";
    static auto told = std::optional<std::uint64_t>{};
    if (std::exchange(told, active) == active) { return; }
    calculation::tell_player(_(
        "A part of this world was saved by an older version.  Hordes do not walk into it for now.  Save the game and load it again to bring it up to date."));
}

auto advance_hordes(overmapbuffer& buffer, const std::vector<overmap*>& maps)
    -> std::vector<overmap*> {
    if (!has_server_world()) { return maps; }
    const auto gather = [&] {
        const auto reach = [](const mongroup& group) {
            return std::optional(is_ordinary_horde(group) ? 1 : 0);
        };
        return group_batch(maps, open_destinations(buffer, {.maps = maps, .reach = reach}));
    };
    auto batch = gather();
    if (batch.taking_part().empty()) { return batch.left(); }

    auto runs = script_runs(batch);
    auto strays = std::optional<stray_list>{};
    auto params = batch.params();
    params["unreadable"] = batch.unreadable();
    params["seed"] = rng_bits();
    params["circle_distances"] = trigdist;
    const auto describe = [&] {
        auto speeds = horde_speeds{};
        auto behaviours = std::set<std::string>{"city", "roam"};
        batch.for_each_group([&](const mongroup& group) {
            speeds.add(group);
            if (is_ordinary_horde(group)) { behaviours.insert(group.horde_behaviour); }
        });
        for (const auto& group : runs.groups()) { speeds.add(group); }
        std::erase_if(behaviours, std::not_fn(horde_rules::has_script));
        params["speeds"] = speeds.value();
        params["scripted"] = behaviours;
        strays.emplace(batch.taking_part());
        params["strays"] = strays->records();
    };
    describe();

    auto answer = ask("advance_hordes", params);
    while (answer.contains("undecided")) {
        const auto decisions = runs.decide(answer.at("undecided"));
        if (!decisions) {
            // A script may have added a group at a new border. Release the old locks
            // before opening neighbours and take the new set in the usual order.
            batch = group_batch({});
            batch = gather();
            params["unreadable"] = batch.unreadable();
        }
        describe();
        params["decisions"] = decisions.value_or(json::object());
        answer = ask("advance_hordes", params);
    }
    // The strays leave last, so that a failure cannot lose one.
    batch.refresh(answer);
    strays->apply(answer);
    return batch.left();
}

auto advance_nemesis(overmapbuffer& buffer) -> std::vector<overmap*> {
    if (!has_server_world()) { return buffer.loaded_overmaps(); }
    auto seed = std::optional<unsigned int>{};
    while (true) {
        open_destinations(
            buffer,
            {.maps = buffer.loaded_overmaps(), .reach = [](const mongroup& group) {
                 return is_nemesis(group) ? std::optional(1) : std::nullopt;
             }});
        const auto loaded = buffer.loaded_overmaps();
        if (!has_group(loaded, is_nemesis)) { return {}; }
        auto answer = json{};
        {
            const auto batch = group_batch(loaded);
            if (batch.taking_part().empty()) { return batch.left(); }
            if (!seed) { seed = rng_bits(); }
            auto speeds = horde_speeds{};
            batch.for_each_group([&](const mongroup& group) {
                if (is_nemesis(group)) { speeds.add(group); }
            });
            auto params = batch.params();
            params["unreadable"] = batch.unreadable();
            params["seed"] = *seed;
            params["speeds"] = speeds.value();
            answer = ask("advance_nemesis", params);
            if (!answer.contains("needs")) {
                batch.refresh(answer);
                return batch.left();
            }
        }
        // Nothing has moved yet. Make the land without a lock and repeat the same rolls.
        const auto& needs = answer.at("needs");
        buffer.get(point_abs_om(needs.at(0).get<int>(), needs.at(1).get<int>()));
    }
}

namespace {
/// A request that changes groups in place.
struct change {
    std::string method;
    json params = json::object();
};
/// Returns the overmaps that the server does not own.
auto change_groups(const std::vector<overmap*>& maps, const change& wanted)
    -> std::vector<overmap*> {
    const auto batch = group_batch(maps);
    if (!batch.taking_part().empty()) {
        auto params = batch.params();
        params.update(wanted.params);
        batch.keep_borrows();
        // Scripts can keep references to groups and their monsters across a
        // signal. Match the old values before writing any new targets.
        const auto answer = ask(wanted.method, params);
        struct target_edit {
            tripoint_abs_sm target;
            tripoint_abs_sm nemesis_target;
            int interest;
        };
        auto edits = std::map<mongroup*, target_edit>{};
        try {
            for (const auto& edit : answer.at("targets")) {
                auto* const om = batch.find(edit.at("overmap"));
                if (!om) { throw std::runtime_error("unknown overmap in target change"); }
                const auto pos = position(edit.at("at"));
                const auto before = written(read_group(edit.at("before")));
                const auto [first, last] = group_access::at(*om, pos);
                auto occurrence = edit.at("occurrence").get<size_t>();
                const auto found = std::find_if(first, last, [&](const auto& entry) {
                    const auto& live = entry.second;
                    if (live.abs_pos != pos) { return false; }
                    auto saved = written(live);
                    saved.erase("abs_pos");
                    if (saved != before) { return false; }
                    if (occurrence == 0) { return true; }
                    --occurrence;
                    return false;
                });
                if (found == last || edits.contains(&found->second)) {
                    throw std::runtime_error("missing or repeated group in target change");
                }
                edits.emplace(
                    &found->second,
                    target_edit{.target = position(edit.at("target")),
                                .nemesis_target = position(edit.at("nemesis_target")),
                                .interest = edit.at("interest").get<int>()});
                group_access::invalidate(*om);
            }
        } catch (...) {
            for (auto* const om : batch.taking_part()) { group_access::invalidate(*om); }
            throw;
        }
        for (const auto& [group, edit] : edits) {
            group->target = edit.target;
            group->nemesis_target = edit.nemesis_target;
            group->interest = edit.interest;
        }
    }
    return batch.left();
}
} // namespace

auto signal_hordes(const std::vector<overmap*>& maps, const signal& heard)
    -> std::vector<overmap*> {
    if (!has_server_world()) { return maps; }
    if (!has_group(maps, is_ordinary_horde)) { return {}; }
    return change_groups(
        maps,
        {.method = "hear",
         .params =
             {{"at", position(heard.at)},
              {"power", heard.power},
              {"seed", rng_bits()},
              {"circle_distances", trigdist}}});
}

auto track_nemesis(const std::vector<overmap*>& maps, const tripoint_abs_sm& at)
    -> std::vector<overmap*> {
    if (!has_server_world()) { return maps; }
    if (!has_group(maps, is_nemesis)) { return {}; }
    return change_groups(maps, {.method = "track_nemesis", .params = {{"at", position(at)}}});
}

auto drop_nemesis(const std::vector<overmap*>& maps) -> std::vector<overmap*> {
    if (!has_server_world()) { return maps; }
    if (!has_group(maps, is_nemesis)) { return {}; }
    const auto batch = group_batch(maps);
    if (!has_group(batch.taking_part(), is_nemesis)) { return batch.left(); }
    batch.refresh(ask("drop_nemesis", batch.params()));
    return {};
}

auto batching() -> bool { return tile_batch_depth > 0; }

tile_batch::tile_batch(overmap& om): target(&om) {
    if (tile_batch_depth == 0) { om.flush_store(); }
    ++tile_batch_depth;
}

tile_batch::~tile_batch() {
    --tile_batch_depth;
    if (tile_batch_depth == 0 && target != nullptr) { target->flush_store(); }
}

} // namespace overmap_store

auto overmap::register_store(const bool saved) const -> void {
    if (saved) {
        overmap_store::open(*this);
        overmap_store::set_batch(*this, pending_tiles);
    } else {
        auto document = std::ostringstream{};
        serialize(document);
        overmap_store::create(*this, document.view());
        groups_dirty = false;
    }
    pending_tiles.clear();
    store_registered = true;
}

auto overmap::prepare_store() const -> bool {
    const auto active = overmap_store::session();
    if (!store_session || load_failed || !active || g->get_active_world()->is_save_tx_active()) {
        return false;
    }
    if (store_session != active) {
        store_session = active;
        store_registered = false;
        pending_tiles.clear();
        groups_dirty = true;
    }
    // Drawing the map during a save can load or generate more land. The transaction
    // may have saved it, skipped it or rolled back before the first edit.
    if (!store_registered) {
        register_store(g->get_active_world()->overmap_exists(dimension_id_.str(), loc));
    } else if (!pending_tiles.empty()) {
        overmap_store::set_batch(*this, pending_tiles);
        pending_tiles.clear();
    }
    return true;
}

auto overmap::flush_store() const -> bool {
    if (!prepare_store()) { return false; }
    const auto guard = std::lock_guard(*groups_mutex);
    // Groups with individual monsters serialize relative to the current map origin and fill
    // missing cooldowns on load, so sync them whenever present.
    const auto has_monsters = std::ranges::any_of(zg, [](const auto& entry) {
        return !entry.second.monsters.empty();
    });
    if (!groups_dirty && !has_monsters) { return true; }
    auto params = overmap_store::key(*this);
    auto& world = *g->get_active_world();
    if (zg.empty()) {
        world.request("overmaps.clear_groups", std::move(params));
    } else {
        auto stream = std::ostringstream{};
        auto out = JsonOut(stream);
        save_monster_groups(out);
        params["groups"] = nlohmann::json::parse(stream.view());
        world.request("overmaps.set_groups", std::move(params));
    }
    groups_dirty = false;
    ++groups_revision;
    return true;
}
