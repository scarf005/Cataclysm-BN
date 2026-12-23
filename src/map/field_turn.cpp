// The turn of the fields runs in the Rust library. This hands it the submaps that it asks for,
// burns the items that only C++ can burn, and writes back what it returns.
#include "action_time_scale.h"
#include "calendar.h"
#include "field.h"
#include "field_type.h"
#include "fire.h"
#include "game/map_constants.h"
#include "item.h"
#include "map.h"
#include "map/submap_load_manager.h"
#include "mapbuffer.h"
#include "mapdata.h"
#include "profile.h"
#include "rng.h"
#include "submap.h"
#include "submap_fields.h"
#include "type_id.h"

#include <algorithm>
#include <array>
#include <exp_fields.h>
#include <memory>
#include <ranges>
#include <string>
#include <utility>
#include <vector>

namespace {

static const auto itype_rock = itype_id("rock");
static const auto flag_FUNGUS = std::string("FUNGUS");

constexpr auto squares = size_t{SEEX} * SEEY;

auto local_of(uint32_t square) -> point_sm_ms {
    return {static_cast<int>(square) % SEEX, static_cast<int>(square) / SEEX};
}

auto pos_of(const int32_t* at) -> tripoint_abs_sm { return tripoint_abs_sm{at[0], at[1], at[2]}; }

struct rules_deleter {
    auto operator()(exp_fields_rule_set* rules) const -> void { exp_fields_free_rules(rules); }
};

/// The field types of the loaded game, which a reload of the data can change.
auto make_rules() -> std::unique_ptr<exp_fields_rule_set, rules_deleter> {
    const auto& types = field_types::get_all();
    auto names = std::vector<std::string>(types.size());
    auto levels = std::vector<std::vector<exp_field_level>>(types.size());
    auto kinds = std::vector<exp_field_kind>(types.size());
    for (const auto& type : types) {
        const auto index = static_cast<size_t>(type.id.id().to_i());
        names[index] = type.id.str();
        for (const auto& level : type.intensity_levels) {
            levels[index].push_back({
                .upgrade_chance = level.intensity_upgrade_chance,
                .upgrade_every = to_turns<int>(level.intensity_upgrade_duration),
                .radiation_low = level.extra_radiation_min,
                .radiation_high = level.extra_radiation_max,
            });
        }
        kinds[index] = {
            .name = names[index].data(),
            .name_length = names[index].size(),
            .levels = levels[index].data(),
            .level_count = levels[index].size(),
            .half_life = to_turns<int>(type.half_life),
            .spread = type.percent_spread,
            .outdoor_aging = to_turns<int>(type.outdoor_age_speedup),
            .water_aging = to_turns<int>(type.underwater_age_speedup),
            .strongest = static_cast<int>(type.intensity_levels.size()),
            .throws = type.wandering_field ? type.wandering_field.to_i() : -1,
            .gas = type.phase == GAS,
            .dangerous =
                std::ranges::any_of(type.intensity_levels, &field_intensity_level::dangerous),
            .conducts = type.is_conductive(),
            .flammable = type.flammable,
            .adds_time = type.stacking_type == fields::stacking_type::duration,
            .has_fire = type.has_fire,
        };
    }
    return std::unique_ptr<exp_fields_rule_set, rules_deleter>(
        exp_fields_rules(kinds.data(), kinds.size()));
}

/// What make_rules() gave for the loaded data. Building it every turn costs more than a turn of a
/// few fields.
auto rules = std::unique_ptr<exp_fields_rule_set, rules_deleter>{};

auto has_fuel(const location_vector<item>& items) -> bool {
    return std::ranges::any_of(items.as_vector(), [](const item* it) { return it->flammable(); });
}

auto bit(bool set, exp_field_square_fact fact) -> uint32_t { return set ? fact : 0; }

auto terrain_facts(const ter_t& ter) -> uint32_t {
    return bit(ter.movecost == 0, EXP_BLOCKED) | bit(ter.has_flag(TFLAG_SWIMMABLE), EXP_WATER)
         | bit(ter.has_flag(TFLAG_NO_FLOOR), EXP_NO_FLOOR) | bit(ter.id.str() == "t_pit", EXP_PIT)
         | bit(ter.is_basic_flammable(), EXP_TERRAIN_BURNS)
         | bit(ter.is_hard_flammable(), EXP_TERRAIN_SLOW)
         | bit(ter.is_ash_flammable(), EXP_TERRAIN_ASHES)
         | bit(ter.has_flag(flag_FUNGUS), EXP_TERRAIN_FUNGUS);
}

auto furniture_facts(const furn_t& frn) -> uint32_t {
    return bit(frn.movecost < 0, EXP_BLOCKED) | bit(frn.is_basic_flammable(), EXP_FURNITURE_BURNS)
         | bit(frn.is_hard_flammable(), EXP_FURNITURE_SLOW)
         | bit(frn.is_ash_flammable(), EXP_FURNITURE_ASHES)
         | bit(frn.has_flag(flag_FUNGUS), EXP_FURNITURE_FUNGUS);
}

/// The flags that count if the terrain or the furniture has them.
auto shared_facts(const map_data_common_t& t) -> uint32_t {
    return bit(t.has_flag(TFLAG_PERMEABLE), EXP_PERMEABLE)
         | bit(t.has_flag(TFLAG_FIRE_CONTAINER), EXP_CONTAINER);
}

/// Burns up to two items for each level of the fire on a square. Returns the turns that they feed
/// it for each turn.
auto burn_items(submap& sm, const point_sm_ms& local, int intensity) -> float {
    const auto& ter = sm.get_ter(local).obj();
    const auto& frn = sm.get_furn(local).obj();
    auto& items = sm.get_items(local);
    const auto sealed =
        ter_furn_has_flag(ter, frn, TFLAG_SEALED)
        && !ter_furn_has_flag(ter, frn, TFLAG_ALLOW_FIELD_EFFECT);
    // A puddle that fills the square puts the fire out before it reaches them.
    const auto doused =
        std::ranges::any_of(std::array{"fd_water", "fd_soapy_water"}, [&](const char* puddle) {
            const auto* found = sm.get_field(local).find_field(field_type_id(puddle));
            return found && found->get_field_intensity() >= found->get_max_field_intensity();
        });
    if (sealed || doused || items.empty()) { return 0; }

    // Items do not explode here, which needs the map around the player.
    auto frd = fire_data(intensity, ter_furn_has_flag(ter, frn, TFLAG_FIRE_CONTAINER));
    auto left = std::vector<detached_ptr<item>>{};
    auto consumed = 0;
    for (auto it = items.begin(); it != items.end() && consumed < intensity * 2;) {
        auto* fuel = *it;
        const auto before = fuel->weight(false);
        const auto destroyed = fuel->burn(frd);
        const auto after = destroyed ? 0_gram : fuel->weight(false);
        if (before != after) { create_burnproducts(left, *fuel, before - after); }
        if (!destroyed) {
            ++it;
            continue;
        }
        for (auto& content : fuel->contents.clear_items()) {
            if (!content->is_irremovable()) { left.push_back(std::move(content)); }
        }
        it = items.erase(it);
        ++consumed;
    }
    for (auto& product : left) { items.push_back(std::move(product)); }
    return frd.fuel_produced;
}

auto pushable(const item& it) -> bool { return it.typeId() == itype_rock && it.age() >= 1_turns; }

struct loader {
    const dimension_id& dim;
    mapbuffer& mb;
    /// The list that the last loaded block points to.
    std::vector<exp_field> fields;
    /// What each terrain and furniture met this turn is like. Asking them is slow.
    /// By id, with `unknown` for those not met yet.
    std::vector<uint32_t> terrain;
    std::vector<uint32_t> furniture;

    static constexpr auto unknown = ~uint32_t{0};

    template <typename Id, typename Facts>
    static auto known(std::vector<uint32_t>& table, Id id, const Facts& facts) -> uint32_t {
        const auto index = static_cast<size_t>(id.to_i());
        if (index >= table.size()) { table.resize(index + 1, unknown); }
        auto& found = table[index];
        if (found == unknown) { found = facts(id.obj()) | shared_facts(id.obj()); }
        return found;
    }

    auto square_facts(const submap& sm, const point_sm_ms& local) -> uint32_t {
        const auto& items = sm.get_items(local);
        return known(terrain, sm.get_ter(local), terrain_facts)
             | known(furniture, sm.get_furn(local), furniture_facts)
             | bit(!sm.floor_cache[local.x()][local.y()], EXP_OPEN_BELOW)
             | bit(!items.empty() && has_fuel(items), EXP_FUEL_ITEMS);
    }

    static auto load(void* context, const exp_field_request* request, exp_field_block* out)
        -> bool {
        auto& self = *static_cast<loader*>(context);
        const auto* at = request->at;
        const auto due = request->due;
        auto* sm = self.mb.lookup_submap_in_memory(pos_of(at));
        if (!sm) { return false; }
        self.fields.clear();
        if (sm->field_count > 0) {
            for_each_field_tile(sm->field_cache, [&](const point_sm_ms& local) {
                auto& found = sm->get_field(local);
                if (!found.displayed_field_type()) { return; }
                for (auto& [type, entry] : found) {
                    auto feed = 0.0f;
                    if (due && entry.is_field_alive() && entry.get_field_age() != 0_turns) {
                        if (type == fd_fire) {
                            feed = burn_items(*sm, local, entry.get_field_intensity());
                        } else if (type == fd_push_items) {
                            feed = std::ranges::
                                count_if(sm->get_items(local).as_vector(), [](const item* it) {
                                    return pushable(*it);
                                });
                        }
                    }
                    self.fields.push_back({
                        .square = static_cast<uint8_t>(local.y() * SEEX + local.x()),
                        .alive = entry.is_field_alive(),
                        .conducted = entry.electricity_conducted,
                        .kind = static_cast<uint16_t>(type.to_i()),
                        .level = entry.get_field_intensity(),
                        .age = to_turns<int>(entry.get_field_age()),
                        .feed = feed,
                    });
                }
            });
        }
        // After the items burnt, which may leave nothing to burn.
        for (auto square = uint32_t{0}; square < squares; ++square) {
            out->facts[square] = self.square_facts(*sm, local_of(square));
        }
        out->fields = self.fields.data();
        out->field_count = self.fields.size();
        // A submap that has fields but is not due is one that the caller ages in another way.
        out->active = sm->field_count == 0 && submap_loader.is_simulated(self.dim, pos_of(at));
        return true;
    }
};

/// Replaces the fields of a square. Returns whether the sight caches have to be rebuilt: what can
/// be seen through it may have changed, or a field is there that marks them every turn.
auto write_square(submap& sm, const point_sm_ms& local, std::span<const exp_field> fields) -> bool {
    auto& current = sm.get_field(local);
    auto dirty = false;
    const auto shades = [](const field_type_id& type) {
        return type->dirty_transparency_cache || !type->is_transparent();
    };
    auto gone = std::vector<field_type_id>{};
    for (const auto& [type, entry] : current) {
        const auto kept = std::ranges::any_of(fields, [&](const exp_field& f) {
            return f.kind == type.to_i();
        });
        if (!kept) { gone.push_back(type); }
    }
    for (const auto& type : gone) {
        current.remove_field(type);
        --sm.field_count;
        sm.is_uniform = false;
        dirty |= shades(type);
    }
    for (const auto& field : fields) {
        const auto type = field_type_id(field.kind);
        auto* entry = current.find_field(type);
        if (!entry) {
            current.add_field(type, field.level, time_duration::from_turns(field.age));
            ++sm.field_count;
            sm.field_cache.push_back(local);
            sm.is_uniform = false;
            entry = current.find_field(type);
            dirty |= shades(type);
        }
        const auto level = field.alive ? field.level : 0;
        dirty |= field.alive && type->dirty_transparency_cache;
        dirty |= entry->get_field_intensity() != field.level && shades(type);
        entry->set_field_intensity(level);
        entry->set_field_age(time_duration::from_turns(field.age));
        entry->electricity_conducted = field.conducted;
    }
    return dirty;
}

auto apply_effect(mapbuffer& mb, const exp_field_effect& effect) -> void {
    const auto pos = pos_of(effect.block);
    auto& sm = *mb.lookup_submap_in_memory(pos);
    const auto local = local_of(effect.square);
    switch (effect.what) {
        case EXP_TERRAIN_TO_DIRT:
            sm.set_ter(local, t_dirt);
            break;
        case EXP_FURNITURE_GONE:
            mb.set_furn(project_combine(pos, local), f_null,
                        {.mode = mapbuffer_lookup_mode::resident_only});
            break;
        case EXP_FURNITURE_TO_ASH:
            sm.set_furn(local, f_ash);
            break;
        case EXP_RADIATION:
            sm.set_radiation(local, sm.get_radiation(local) + effect.dose);
            break;
        case EXP_PUSH: {
            auto& items = sm.get_items(local);
            const auto it = std::ranges::find_if(items, [](const item* i) { return pushable(*i); });
            if (it == items.end()) { break; }
            (*it)->set_age(0_turns);
            auto moved = detached_ptr<item>{};
            items.erase(it, &moved);
            mb.lookup_submap_in_memory(pos_of(effect.to_block))
                ->get_items(local_of(effect.to_square))
                .push_back(std::move(moved));
            break;
        }
    }
}

/// Drops the squares without fields and the repeated ones from the list of a processed submap.
auto compact_field_cache(submap& sm) -> void {
    auto seen = std::array<bool, squares>{};
    const auto dropped = std::ranges::remove_if(sm.field_cache, [&](const point_sm_ms& local) {
        if (!sm.get_field(local).displayed_field_type()) { return true; }
        return std::exchange(seen[local.y() * SEEX + local.x()], true);
    });
    sm.field_cache.erase(dropped.begin(), sm.field_cache.end());
}

} // namespace

auto forget_field_rules() -> void { rules.reset(); }

auto process_fields(const dimension_id& dim, mapbuffer& mb, std::vector<tripoint_abs_sm> due)
    -> std::vector<tripoint_abs_sm> {
    ZoneScopedN("process_fields");
    if (due.empty()) { return {}; }
    auto places = std::vector<exp_field_block_pos>{};
    places.reserve(due.size());
    for (const auto& p : due) { places.push_back({{p.x(), p.y(), p.z()}}); }

    if (!rules) { rules = make_rules(); }
    auto source = loader{.dim = dim, .mb = mb, .fields = {}, .terrain = {}, .furniture = {}};
    const auto high = static_cast<uint64_t>(rng_bits());
    const auto input = exp_fields_turn_input{
        .rules = rules.get(),
        .due = places.data(),
        .due_count = places.size(),
        .context = &source,
        .load = &loader::load,
        .seed = high << 32 | rng_bits(),
        .turn = to_turn<int>(calendar::turn),
        .turns = action_time_scale::calendar_turns_this_tick(),
    };
    const auto result = std::unique_ptr<
        exp_fields_result, decltype(&exp_fields_free)>(exp_fields_turn(&input), &exp_fields_free);

    auto& here = get_map();
    for (const auto& square : std::span(result->squares, result->square_count)) {
        const auto pos = pos_of(square.block);
        auto& sm = *mb.lookup_submap_in_memory(pos);
        const auto fields = std::span(result->fields + square.first, square.count);
        if (write_square(sm, local_of(square.square), fields)
            && submap_loader.is_properly_requested(dim, pos)) {
            const auto bub_pos = abs_to_bub(project_to<coords::ms>(pos));
            here.set_transparency_cache_dirty(bub_pos);
            here.set_seen_cache_dirty(bub_pos);
        }
    }
    for (const auto& effect : std::span(result->effects, result->effect_count)) {
        apply_effect(mb, effect);
    }

    auto burning = std::vector<tripoint_abs_sm>{};
    for (const auto& done : std::span(result->processed, result->processed_count)) {
        const auto pos = pos_of(done.block);
        compact_field_cache(*mb.lookup_submap_in_memory(pos));
        if (done.burning) { burning.push_back(pos); }
    }
    return burning;
}
