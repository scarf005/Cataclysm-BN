#include "calendar.h"
#include "debug.h"
#include "enums.h"
#include "flag.h"
#include "game.h"
#include "game_constants.h"
#include "item.h"
#include "item/material.h"
#include "item_category.h"
#include "itype.h"
#include "map/map.h"
#include "map/mapbuffer.h"
#include "map/mapdata.h"
#include "map/submap.h"
#include "options.h"
#include "rng.h"
#include "rot.h"
#include "units_temperature.h"
#include "weather/weather.h"
#include "weather/weather_gen.h"

#include <algorithm>
#include <compare>
#include <iterator>
#include <map>
#include <ranges>
#include <vector>

namespace {

const auto itemcat_drugs = item_category_id("drugs");
const auto itemcat_food = item_category_id("food");

} // namespace

namespace item_internal {
auto goes_bad_temp_cache = false;
const item* goes_bad_temp_cache_for = nullptr;
inline auto goes_bad_cache_fetch() -> bool { return goes_bad_temp_cache; }
inline auto goes_bad_cache_set(const item* i) -> void {
    goes_bad_temp_cache = i->goes_bad();
    goes_bad_temp_cache_for = i;
}
inline auto goes_bad_cache_unset() -> void {
    goes_bad_temp_cache = false;
    goes_bad_temp_cache_for = nullptr;
}
inline auto goes_bad_cache_is_for(const item* i) -> bool { return goes_bad_temp_cache_for == i; }

struct scoped_goes_bad_cache {
    scoped_goes_bad_cache(item* i) { goes_bad_cache_set(i); }
    ~scoped_goes_bad_cache() { goes_bad_cache_unset(); }
};
} // namespace item_internal

auto item::goes_bad() const -> bool {
    if (item_internal::goes_bad_cache_is_for(this)) {
        return item_internal::goes_bad_cache_fetch();
    }
    if (has_flag(flag_PROCESSING)) { return false; }
    if (is_corpse()) {
        // Corpses rot only if they are made of rotting materials
        return made_of_any(materials::get_rotting());
    }
    return is_food() && get_comestible()->spoils != 0_turns;
}

auto item::goes_bad_after_opening(bool strict) const -> bool {
    // check if this item is explicitly a canning-type item: eg, it preserves contents
    if (strict) {
        if (type->container && type->container->preserves && !contents.empty()
            && contents.front().goes_bad()) {
            return true;
        } else {
            return false;
        }
    }

    return goes_bad()
        || (type->container && type->container->preserves && !contents.empty()
            && contents.front().goes_bad());
}

auto item::is_in_preserving_container() const -> bool {
    for (const item* parent = parent_item(); parent != nullptr; parent = parent->parent_item()) {
        if (parent->type && parent->type->container && parent->type->container->preserves) {
            return true;
        }
    }
    return false;
}

auto item::is_in_sealing_container() const -> bool {
    for (const item* parent = parent_item(); parent != nullptr; parent = parent->parent_item()) {
        if (parent->type && parent->type->container && parent->type->container->seals) {
            return true;
        }
    }
    return false;
}

auto item::mark_rot_checked_now() -> void { last_rot_check = calendar::turn; }

auto item::get_shelf_life() const -> time_duration {
    // don't use goes_bad(): food in smoker/mill has PROCESSING flag so it's always false
    // therefore rot / get_shelf_life() = rot / 0 = always rots
    if (is_corpse()) { return made_of_any(materials::get_rotting()) ? 24_hours : 0_turns; }
    return is_food() ? get_comestible()->spoils : 0_turns;
}

auto item::get_relative_rot() const -> double {
    const auto shelf_life = get_shelf_life();
    if (shelf_life <= 0_turns) { return 0; }
    // Components are frozen in time, when they are returned they are new items
    if (goes_bad() && !has_flag(flag_id("COMPONENT"))) {
        const_cast<item*>(this)->update_rot_from_location(temperature_flag::TEMP_NORMAL);
    }
    return rot / shelf_life;
}

auto item::set_relative_rot(double val) -> void {
    if (goes_bad()) {
        rot = get_shelf_life() * val;
        // calc_rot uses last_rot_check (when it's not turn_zero) instead of bday.
        // this makes sure the rotting starts from now, not from bday.
        // if this item is the result of smoking or milling don't do this, we want to start from
        // bday.
        if (!has_flag(flag_PROCESSING_RESULT)) { last_rot_check = calendar::turn; }
    }
}

auto item::set_rot(time_duration val) -> void { rot = val; }

auto item::spoilage_sort_order() const -> int {
    const item* subject;
    constexpr auto bottom = std::numeric_limits<int>::max();

    if (type->container && !contents.empty()) {
        if (type->container->preserves) { return bottom - 3; }
        subject = &contents.front();
    } else {
        subject = this;
    }

    if (subject->goes_bad()) { return to_turns<int>(subject->get_shelf_life() - subject->rot); }

    if (subject->get_comestible()) {
        if (subject->get_category().get_id() == itemcat_food) {
            return bottom - 3;
        } else if (subject->get_category().get_id() == itemcat_drugs) {
            return bottom - 2;
        } else {
            return bottom - 1;
        }
    }
    return bottom;
}

auto item::calc_rot(time_point time, const units::temperature temp) const -> time_duration {
    // Avoid needlessly calculating already rotten things.  Corpses should
    // always rot away and food rots away at twice the shelf life.  If the food
    // is in a sealed container they won't rot away, this avoids needlessly
    // calculating their rot in that case.
    if (!is_corpse() && get_shelf_life() != 0_turns && rot / get_shelf_life() > 2.0) {
        return 0_seconds;
    }

    // rot modifier
    auto factor = get_option<float>("ROT_RATE");
    if (is_corpse() && has_flag(flag_FIELD_DRESS)) { factor *= 0.75f; }

    auto added_rot = 0_seconds;
    // simulation of different age of food at the start of the game and good/bad storage
    // conditions by applying starting variation bonus/penalty of +/- 20% of base shelf-life
    // positive = food was produced some time before calendar::start and/or bad storage
    // negative = food was stored in good conditions before calendar::start
    if (last_rot_check <= calendar::start_of_cataclysm) {
        const auto spoil_variation = get_shelf_life() * 0.2f;
        added_rot += rng(-spoil_variation, spoil_variation);
    }
    const auto time_delta = time - last_rot_check;
    added_rot += factor * time_delta / 1_hours * get_hourly_rotpoints_at_temp(temp) * 1_turns;
    return added_rot;
}

auto item::mod_last_rot_check(time_duration processing_duration) -> void {
    if (!has_own_flag(flag_PROCESSING)) {
        debugmsg("mod_last_rot_check called on non smoking item: %s", tname());
        return;
    }

    // Apply no rot while smoking
    last_rot_check += processing_duration;
}

auto item::has_rotten_away() const -> bool {
    if (is_corpse() && !can_revive()) {
        return get_rot() > 10_days;
    } else {
        return is_food() && get_relative_rot() > 2.0;
    }
}

auto item::process_rot(detached_ptr<item>&& self, const absolute_rot_process_options& options)
    -> detached_ptr<item> {
    if (!self) { return std::move(self); }
    if (self->is_in_preserving_container()) {
        self->mark_rot_checked_now();
        return std::move(self);
    }

    self->update_rot(options.context);

    auto rotted_away = false;
    if (self->is_corpse() && !self->can_revive()) {
        rotted_away = self->rot > 10_days;
    } else {
        const auto shelf_life = self->get_shelf_life();
        rotted_away = self->is_food() && shelf_life != 0_turns && self->rot / shelf_life > 2.0;
    }
    if (rotted_away && options.carrier == nullptr && !options.seals) {
        return detached_ptr<item>();
    }
    return std::move(self);
}

auto item::process_rot(detached_ptr<item>&& self, const tripoint_bub_ms& pos)
    -> detached_ptr<item> {
    return process_rot(
        std::move(self), false, pos, nullptr, temperature_flag::TEMP_NORMAL, get_weather());
}

static auto clip_by_temperature_flag(units::temperature temperature, temperature_flag flag)
    -> units::temperature {
    switch (flag) {
        case temperature_flag::TEMP_NORMAL:
            // Just use the temperature normally
            return temperature;
        case temperature_flag::TEMP_FRIDGE:
            return std::min(temperature, temperatures::fridge);
        case temperature_flag::TEMP_FREEZER:
            return std::min(temperature, temperatures::freezer);
        case temperature_flag::TEMP_HEATER:
            return std::max(temperature, temperatures::normal);
        case temperature_flag::TEMP_ROOT_CELLAR:
            return temperatures::root_cellar;
        default:
            debugmsg("Temperature flag enum not valid: %d.  Using current temperature.",
                     static_cast<int>(flag));
            break;
    }
    return temperature;
}

namespace {

struct rot_location {
    tripoint_bub_ms pos;
    temperature_flag flag;
};

/// Where @p it rots and the storage flag there; unplaced items use @p fallback at the origin.
auto rot_location_of(const item& it, const temperature_flag fallback) -> rot_location {
    if (it.is_loaded() && it.has_position()) {
        return {.pos = it.bub_pos(), .flag = rot::temp::for_location(get_map(), it)};
    }
    return {.pos = tripoint_bub_ms::zero(), .flag = fallback};
}

/// The hours that an item was away from the player: where, and after which time.
struct missed_time {
    point_abs_ms pos;
    time_point since;
    auto operator<(const missed_time& other) const -> bool {
        return std::pair{pos, since} < std::pair{other.pos, other.since};
    }
};

/// An hour apart from the first hour after `since`, and the rest up to an hour ago.
auto missed_tracks(const missed_time& missed) -> std::vector<weather_track> {
    const auto until = calendar::turn - 1_hours;
    const auto hours = to_hours<int>(until - missed.since);
    auto result = std::vector<weather_track>{};
    if (hours > 0) {
        result.push_back(
            {.pos = missed.pos, .start = missed.since + 1_hours, .step = 1_hours, .count = hours});
    }
    if (missed.since + hours * 1_hours < until) {
        result.push_back({.pos = missed.pos, .start = until});
    }
    return result;
}

using missed_temperatures = std::map<missed_time, std::vector<units::temperature>>;

/// The answers of the current rot::weather_batch. Null outside of one.
thread_local auto batch = static_cast<missed_temperatures*>(nullptr);
/// The answers of this turn outside of a batch. Vehicle cargo asks for each item, and most items of
/// one place are equally old.
struct shared_answers {
    time_point turn = calendar::before_time_starts;
    unsigned seed = 0;
    const weather_generator* weather = nullptr;
    missed_temperatures found;
};

auto answers_of_this_turn() -> missed_temperatures& {
    thread_local auto shared = shared_answers{};
    const auto seed = g != nullptr ? g->get_seed() : 0;
    const auto* const weather = &get_weather().get_cur_weather_gen();
    if (shared.turn != calendar::turn || shared.seed != seed || shared.weather != weather) {
        shared = {.turn = calendar::turn, .seed = seed, .weather = weather, .found = {}};
    }
    return shared.found;
}

/// While set, item::update_rot() only adds to it what it would ask for.
thread_local auto wanted_by_batch = static_cast<missed_temperatures*>(nullptr);

/// Ask for the temperatures of every entry in one query.
auto fill(missed_temperatures& wanted) -> void {
    auto query = weather_query{.seed = g != nullptr ? g->get_seed() : 0};
    for (const auto& missed : wanted | std::views::keys) {
        std::ranges::copy(missed_tracks(missed), std::back_inserter(query.tracks));
    }
    const auto found = get_weather().get_cur_weather_gen().temperatures(query);
    auto next = found.begin();
    for (auto& [missed, temperatures] : wanted) {
        for (const auto& track : missed_tracks(missed)) {
            temperatures.insert(temperatures.end(), next, next + track.count);
            next += track.count;
        }
    }
}

/// Everything in @p it that rots, as item::actualize_rot() finds it.
auto collect(item& it, const item::rot_context& context) -> void {
    if (it.goes_bad()) {
        it.update_rot(context);
    } else if (!it.type->container || !it.type->container->preserves) {
        for (auto* const inside : it.contents.all_items_top()) { collect(*inside, context); }
    }
}

/// Temperature that update_rot applies right now to an item rotting in @p context.
auto current_rot_temperature(const item::rot_context& context) -> units::temperature {
    const auto& weather = context.weather == nullptr ? get_weather() : *context.weather;
    return clip_by_temperature_flag(weather.get_temperature(context.position), context.temperature);
}

} // namespace

auto item::rot_temperature(const temperature_flag fallback) const -> units::temperature {
    const auto loc = rot_location_of(*this, fallback);
    return current_rot_temperature({.position = bub_to_abs(loc.pos), .temperature = loc.flag});
}

auto item::update_rot_from_location(const temperature_flag temperature) -> void {
    if (!goes_bad() || last_rot_check == calendar::turn) { return; }
    if (is_in_preserving_container()) {
        mark_rot_checked_now();
        return;
    }

    const auto loc = rot_location_of(*this, temperature);
    update_rot(loc.pos, loc.flag, get_weather());
}

auto item::update_rot(
    const tripoint_bub_ms& pos, const temperature_flag flag, const weather_manager& weather)
    -> void {
    update_rot({
        .position = bub_to_abs(pos),
        .temperature = flag,
        .weather = &weather,
        .local_temperature = g != nullptr && !g->new_game ? get_map().get_temperature(pos) : 0,
    });
}

auto item::update_rot(const rot_context& context) -> void {
    const auto now = calendar::turn;

    // if player debug menu'd the time backward it breaks stuff, just reset the
    // last_temp_check and last_rot_check in this case
    if (now - last_rot_check < 0_turns) {
        last_rot_check = now;
        return;
    }

    // process rot at most once every 100_turns (10 min)
    // note we're also gated by item::processing_speed
    static constexpr auto smallest_interval = 10_minutes;

    // Food that is rotten twice over takes no more rot, and a root cellar and the underground have
    // one temperature, so these need no weather.
    const auto shelf_life = get_shelf_life();
    const auto done = !is_corpse() && shelf_life != 0_turns && rot / shelf_life > 2.0;
    const auto outdoors =
        !done && context.position.z() >= 0
        && context.temperature != temperature_flag::TEMP_ROOT_CELLAR;
    const auto missed = missed_time{.pos = context.position.xy(), .since = last_rot_check};
    const auto was_away = now - last_rot_check > 1_hours;
    if (wanted_by_batch != nullptr) {
        if (was_away && outdoors) { wanted_by_batch->try_emplace(missed); }
        return;
    }

    const auto temp = current_rot_temperature(context);
    item_internal::scoped_goes_bad_cache _cache(this);

    if (was_away) {
        // This code is for items that were left out of reality bubble for long time
        // The batch cannot expect what a corpse leaves when it rots away. Those pieces have no
        // place yet, so all of them ask for the same.
        auto& answers = batch != nullptr ? *batch : answers_of_this_turn();
        if (outdoors && !answers.contains(missed)) {
            auto wanted = missed_temperatures{{missed, {}}};
            fill(wanted);
            answers.merge(wanted);
        }
        const auto* const outdoor = outdoors ? &answers.at(missed) : nullptr;
        // It's a modifier, so we need to subtract 0_f
        const auto local_mod =
            units::from_fahrenheit(g != nullptr && g->new_game ? 0 : context.local_temperature)
            - 0_f;

        // Process the past of this item since the last time it was processed
        auto sample = size_t{0};
        for (const auto& track : missed_tracks(missed)) {
            for (const auto i : std::views::iota(0, track.count)) {
                const auto time = track.start + track.step * i;
                const auto raw =
                    outdoor != nullptr ? outdoor->at(sample++) : temperatures::annual_average;
                rot +=
                    calc_rot(time, clip_by_temperature_flag(raw + local_mod, context.temperature));
                last_rot_check = time;
            }
        }
    }

    // Remaining <1 h from above
    // and items that are held near the player
    if (now - last_rot_check > smallest_interval) {
        rot += calc_rot(now, temp);
        last_rot_check = now;
    }
}

rot::weather_batch::weather_batch(mapbuffer& buffer, const std::vector<tripoint_abs_sm>& submaps)
    : outermost(batch == nullptr) {
    if (!outermost) { return; }
    thread_local auto answers = missed_temperatures{};
    answers.clear();
    wanted_by_batch = &answers;
    for (const auto& pos : submaps) {
        const auto* const sm = buffer.lookup_submap_in_memory(pos);
        // actualize_submap() leaves these alone as well.
        if (sm == nullptr || sm->is_uniform || sm->last_touched == calendar::turn || pos.z() < 0) {
            continue;
        }
        for (const auto i : std::views::iota(0, SEEX * SEEY)) {
            const auto local = point_sm_ms(i % SEEX, i / SEEX);
            const auto& items = sm->get_items(local);
            if (items.empty() || sm->get_furn(local)->has_flag("DONT_REMOVE_ROTTEN")) { continue; }
            for (auto* const it : items) {
                if (it != nullptr && it->type != nullptr) {
                    collect(*it, {.position = project_combine(pos, local)});
                }
            }
        }
    }
    wanted_by_batch = nullptr;
    if (!answers.empty()) { fill(answers); }
    batch = &answers;
}

rot::weather_batch::~weather_batch() {
    if (outermost) { batch = nullptr; }
}
