#include "catalua/catalua_creature_filters.h"

#include "catalua/catalua_coord.h"
#include "catalua/lua_options.h"
#include "catalua_sol.h"
#include "coordinates.h"
#include "faction.h"
#include "game.h"
#include "math/line.h"
#include "monster.h"
#include "mtype.h"
#include "profile.h"
#include "type_id.h"

#include <algorithm>
#include <array>
#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using LuaValue = sol::basic_object<sol::basic_reference<>>;
using MonsterVec = std::vector<monster*>;

namespace {
struct FilterContext {
    const monster* mon;
    MonsterVec& output;
    bool past_limit = false;
};

using MonsterFilter = std::function<auto(FilterContext&)->bool>;

auto filter_within(const FilterContext& context, const tripoint_bub_ms& pos, const float range)
    -> bool {
    return rl_dist_exact(context.mon->bub_pos().raw(), pos.raw()) <= range;
}

auto filter_friendly_to(const FilterContext& context, const std::vector<Creature*>& others)
    -> bool {
    return std::ranges::any_of(others, [&](const Creature* other) {
        return context.mon->attitude_to(*other) == A_FRIENDLY;
    });
}
} // namespace

static auto filter_limit(FilterContext& context, size_t limit) -> bool {
    if (context.output.size() >= limit) {
        context.past_limit = true;
        return false;
    }
    return true;
}

static auto filter_type_ids(const FilterContext& context, const std::unordered_set<mtype_id>& ids)
    -> bool {
    return ids.contains(context.mon->type->id);
}

static auto filter_faction_ids(
    const FilterContext& context, const std::unordered_set<mfaction_id>& ids) -> bool {
    return ids.contains(context.mon->faction);
}

static auto filter_flags(const FilterContext& context, const std::unordered_set<m_flag>& ids)
    -> bool {
    for (const auto& flag : ids) {
        if (context.mon->has_flag(flag)) { return true; }
    }
    return false;
}

static auto filter_species_ids(
    const FilterContext& context, const std::unordered_set<species_id>& ids) -> bool {
    for (const auto& ms : context.mon->type->species) {
        if (ids.contains(ms)) { return true; }
    }
    return false;
}

static auto filter_sees(const FilterContext& context, const std::vector<Creature*>& mons) -> bool {
    const auto mon_pos = context.mon->abs_pos();
    for (const auto& other_mon : mons) {
        if (mon_pos != other_mon->abs_pos() && other_mon->sees(*context.mon)) { return true; }
    }
    return false;
}

static auto filter_within_range_of(
    const FilterContext& context, float range, const std::vector<Creature*>& other_monsters)
    -> bool {
    auto mpos = context.mon->abs_pos();
    for (const auto& other_mon : other_monsters) {
        if (mpos == other_mon->abs_pos()) { continue; }
        if (abs(rl_dist_exact(mpos, other_mon->abs_pos())) <= range) { return true; }
    }
    return false;
}

static auto filter_hostile_to(const FilterContext& context, const std::vector<Creature*>& mons)
    -> bool {
    const auto mpos = context.mon->abs_pos();
    for (const auto& other_mon : mons) {
        if (mpos == other_mon->abs_pos()) { continue; }
        if (context.mon->attitude_to(*other_mon) == A_HOSTILE) { return true; }
    }
    return false;
}

/// Cheap filters come first, so that the others look at fewer monsters.
static const std::vector<std::pair<std::string, std::function<auto(LuaValue&)->MonsterFilter>>>
    handlers = {
        {"limit",
         [](LuaValue& val) -> MonsterFilter {
             const auto limit_value = val.as<size_t>();
             return [limit_value](FilterContext& context) -> bool {
                 return filter_limit(context, limit_value);
             };
         }},
        {"friendly",
         [](LuaValue& val) -> MonsterFilter {
             const auto friendly = val.as<bool>();
             return [friendly](FilterContext& context) -> bool {
                 return (context.mon->friendly != 0) == friendly;
             };
         }},
        {"type_ids",
         [](LuaValue& val) -> MonsterFilter {
             const auto types = val.as<std::unordered_set<mtype_id>>();
             return [types](FilterContext& context) -> bool {
                 return filter_type_ids(context, types);
             };
         }},
        {"faction_ids",
         [](LuaValue& val) -> MonsterFilter {
             const auto types = val.as<std::unordered_set<mfaction_id>>();
             return [types](FilterContext& context) -> bool {
                 return filter_faction_ids(context, types);
             };
         }},
        {"species_ids",
         [](LuaValue& val) -> MonsterFilter {
             const auto types = val.as<std::unordered_set<species_id>>();
             return [types](FilterContext& context) -> bool {
                 return filter_species_ids(context, types);
             };
         }},
        {"flags",
         [](LuaValue& val) -> MonsterFilter {
             const auto types = val.as<std::unordered_set<m_flag>>();
             return [types](FilterContext& context) -> bool {
                 return filter_flags(context, types);
             };
         }},
        {"within",
         [](LuaValue& val) -> MonsterFilter {
             const auto opts = val.as<sol::table>();
             constexpr auto known = std::to_array<std::string_view>({"pos", "range"});
             cata::reject_unknown_options("get_monsters_if within", opts, known);
             const auto pos = opts.get<tripoint_bub_ms>("pos");
             const auto range = opts.get<float>("range");
             return [pos, range](FilterContext& context) -> bool {
                 return filter_within(context, pos, range);
             };
         }},
        {"within_range_of",
         [](LuaValue& val) -> MonsterFilter {
             const auto values = val.as<sol::table>();
             const auto range = values["range"].get<float>();
             const auto mons = values["monsters"].get<std::vector<Creature*>>();
             return [range, mons](FilterContext& context) -> bool {
                 return filter_within_range_of(context, range, mons);
             };
         }},
        {"hostile_to",
         [](LuaValue& val) -> MonsterFilter {
             const auto types = val.as<std::vector<Creature*>>();
             return [types](FilterContext& context) -> bool {
                 return filter_hostile_to(context, types);
             };
         }},
        {"friendly_to",
         [](LuaValue& val) -> MonsterFilter {
             const auto types = val.as<std::vector<Creature*>>();
             return [types](FilterContext& context) -> bool {
                 return filter_friendly_to(context, types);
             };
         }},
        {"sees",
         [](LuaValue& val) -> MonsterFilter {
             const auto types = val.as<std::vector<Creature*>>();
             return [types](FilterContext& context) -> bool { return filter_sees(context, types); };
         }},
};

auto filter_monsters_from_lua(const sol::table& filters) -> std::vector<monster*> {
    ZoneScoped;
    std::vector<monster*> monsters;
    FilterContext context = {.mon = nullptr, .output = monsters};
    std::vector<MonsterFilter> all_filters;
    for (auto&& [key, value] : filters) {
        const auto name = key.as<std::string>();
        if (!std::ranges::contains(handlers, name, &decltype(handlers)::value_type::first)) {
            debugmsg("Unknown filter %s", name);
        }
    }
    for (const auto& [name, make_filter] : handlers) {
        auto value = filters.get<LuaValue>(name);
        if (value.valid()) { all_filters.push_back(make_filter(value)); }
    }
    if (const auto rng = g->all_monsters(); rng.items) {
        for (const auto& wp : *rng.items) {
            const auto sp = std::static_pointer_cast<monster>(wp.lock());
            if (!sp || sp->is_dead()) { continue; }

            const monster* mon = sp.get();
            context.mon = mon;
            bool matching = true;
            for (const auto& filter : all_filters) {
                if (!filter(context)) {
                    matching = false;
                    break;
                }
            }
            if (matching) { monsters.push_back(sp.get()); }
            if (context.past_limit) { break; }
        }
    }
    return monsters;
}
