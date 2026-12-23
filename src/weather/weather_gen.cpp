#include "weather_gen.h"

#include "cached_options.h"
#include "engine_client/calculation.h"
#include "fstream_utils.h"
#include "game/temperatures.h"
#include "generic_readers.h"
#include "json.h"
#include "utils/assign.h"
#include "utils/generic_factory.h"

#include <algorithm>
#include <array>
#include <climits>
#include <functional>
#include <ostream>
#include <stdexcept>
#include <string>
#include <utility>

namespace {
using nlohmann::json;

generic_factory<weather_pattern> weather_pattern_factory("Weather Patterns", "weather_pattern");
generic_factory<weather_generator> base_weather_factory("Base Weather", "base_weather");
} // namespace

template <> bool string_id<weather_pattern>::is_valid() const {
    return weather_pattern_factory.is_valid(*this);
}

template <> const weather_pattern& string_id<weather_pattern>::obj() const {
    return weather_pattern_factory.obj(*this);
}

template <> bool string_id<weather_generator>::is_valid() const {
    return base_weather_factory.is_valid(*this);
}

template <> const weather_generator& string_id<weather_generator>::obj() const {
    return base_weather_factory.obj(*this);
}

namespace {

/// The versioned rules in exp-server.
constexpr auto calculation_name = "weather.sample/1";
/// Tracks for one request, so that it fits into a line of the connection.
constexpr auto max_tracks = size_t{30000};

auto to_mc(const units::temperature& t) -> int { return units::to_millidegree_celsius(t); }

/// Limits that a type does not have stay out of the request.
auto requirements_json(const weather_requirements& r) -> json {
    auto result = json{
        {"humidity_and_pressure", r.humidity_and_pressure},
        {"acidic", r.acidic},
        {"time",
         r.time == weather_time_requirement_type::day ? "day"
         : r.time == weather_time_requirement_type::night
             ? "night"
             : "both"},
        {"required_weathers", json::array()},
        {"required_weather_patterns", json::object()},
    };
    const auto limits = std::array<std::pair<const char*, int>, 6>{{
        {"pressure_min", r.pressure_min},
        {"pressure_max", r.pressure_max},
        {"humidity_min", r.humidity_min},
        {"humidity_max", r.humidity_max},
        {"temperature_min", r.temperature_min},
        {"temperature_max", r.temperature_max},
    }};
    for (const auto& [name, limit] : limits) {
        if (limit != INT_MIN && limit != INT_MAX) { result[name] = limit; }
    }
    const auto none = weather_requirements{};
    if (r.windpower_min != none.windpower_min) {
        result["wind_min_mps"] = units::to_meters_per_second(r.windpower_min);
    }
    if (r.windpower_max != none.windpower_max) {
        result["wind_max_mps"] = units::to_meters_per_second(r.windpower_max);
    }
    for (const auto& id : r.required_weathers) { result["required_weathers"].push_back(id.str()); }
    for (const auto& [id, least] : r.required_weather_patterns) {
        result["required_weather_patterns"][id.str()] = least;
    }
    return result;
}

/// Everything that the rules read from the world and the mods.
auto climate_json(const weather_generator& wg, const weather_query& query) -> json {
    auto seasons = json::array();
    for (const auto& season : wg.season_stats) {
        seasons.push_back(
            {{"temperature_mc", to_mc(season.average_temperature)},
             {"humidity", season.humidity_mod}});
    }
    auto result = json{
        {"seed", query.seed},
        {"season", to_turns<int>(calendar::season_length())},
        {"base",
         {{"seasons", seasons},
          {"daily_amplitude_mc", to_mc(wg.temperature_daily_amplitude)},
          {"noise_amplitude_mc", to_mc(wg.temperature_noise_amplitude)},
          {"humidity", wg.base_humidity},
          {"pressure", wg.base_pressure},
          {"acid", wg.base_acid},
          {"wind_mps", units::to_meters_per_second(wg.base_wind)},
          {"wind_peaks", wg.base_wind_distrib_peaks},
          {"wind_season_variation", wg.base_wind_season_variation}}},
        {"patterns", json::array()},
        {"kinds", json::array()},
    };
    if (query.calendar.eternal_season()) {
        result["eternal"] = static_cast<int>(query.calendar.initial_season());
    }
    return result;
}

/// The parts that only the weather types and the full sample need.
auto add_types(const weather_generator& wg, json& climate) -> void {
    for (const auto& id : wg.weather_patterns) {
        const auto& p = id.obj();
        climate["patterns"].push_back(
            {{"id", id.str()},
             {"scale", {p.x_scale, p.y_scale, p.z_scale}},
             {"seed_offset", p.seed_offset},
             {"multiplier", p.multiplier},
             {"offset", p.offset},
             {"humidity", p.humidity_mod},
             {"pressure", p.pressure_mod},
             {"wind_mps", units::to_meters_per_second(p.windpower_mod)},
             {"temperature_mc", to_mc(p.temperature_mod)},
             {"active_threshold", p.active_threshold},
             {"acidic", p.acidic}});
    }
    for (const auto& id : wg.weather_types) {
        climate["kinds"].push_back(
            {{"id", id.str()}, {"requirements", requirements_json(id->requirements)}});
    }
}

struct sample_request {
    json climate;
    const char* want;
    /// Samples for one request, so that the answer fits into a line of the connection.
    int limit;
    /// Some types come only by day or only at night, so a track is split where that changes.
    bool by_daylight = false;
};

/// How many of the next `count` samples from `start` have the same daylight as the first one.
auto same_daylight(const time_point& start, const time_duration& step, int count) -> int {
    const auto day = is_day(start);
    auto same = 1;
    while (same < count && is_day(start + step * same) == day) { ++same; }
    return same;
}

/// Send as few requests as the limits allow. `take` gets each answer and returns the number of
/// samples in it.
auto ask(const std::vector<weather_track>& tracks, const sample_request& request,
         const std::function<auto(const json&)->int>& take) -> void {
    auto track = tracks.begin();
    auto done = 0;
    while (track != tracks.end()) {
        auto part = json::array();
        auto samples = 0;
        while (track != tracks.end() && samples < request.limit && part.size() < max_tracks) {
            auto count = std::min(track->count - done, request.limit - samples);
            if (count > 0) {
                const auto start = track->start + track->step * done;
                if (request.by_daylight) { count = same_daylight(start, track->step, count); }
                part.push_back(
                    {{"x", track->pos.x()},
                     {"y", track->pos.y()},
                     {"start", to_turn<int>(start)},
                     {"step", to_turns<int>(track->step)},
                     {"count", count}});
                if (request.by_daylight) { part.back()["day"] = is_day(start); }
                samples += count;
                done += count;
            }
            if (done >= track->count) {
                ++track;
                done = 0;
            }
        }
        if (samples == 0) { return; }
        const auto input = json{
            {"climate", request.climate},
            {"tracks", part},
            {"want", request.want},
            {"day", is_day(calendar::turn)}};
        calculation::demand(calculation_name, input, [&](const json& answer) {
            if (take(answer) != samples) { throw std::runtime_error("wrong number of samples"); }
        });
    }
}

auto ask_temperatures(const weather_generator& wg, const weather_query& query, const char* want)
    -> std::vector<units::temperature> {
    auto result = std::vector<units::temperature>{};
    ask(query.tracks, {.climate = climate_json(wg, query), .want = want, .limit = 250'000},
        [&](const json& answer) {
            const auto& values = answer.at("temperature_mc");
            for (const auto& value : values) {
                result.push_back(units::from_millidegree_celsius(value.get<int>()));
            }
            return static_cast<int>(values.size());
        });
    return result;
}

/// `index` is null when no type fits.
auto type_at(const weather_generator& wg, const json& index) -> weather_type_id {
    return index.is_null() ? weather_type_id::NULL_ID() : wg.weather_types.at(index.get<size_t>());
}
} // namespace

weather_generator::weather_generator() = default;

auto weather_generator::points(const weather_query& query) const -> std::vector<w_point> {
    auto climate = climate_json(*this, query);
    add_types(*this, climate);
    auto result = std::vector<w_point>{};
    ask(query.tracks, {.climate = climate, .want = "point", .limit = 8000, .by_daylight = true},
        [&](const json& answer) {
            const auto& samples = answer.at("points");
            for (const auto& sample : samples) {
                const auto& air = sample.at(0);
                result.push_back({
                    .temperature = units::from_millidegree_celsius(
                        air.at("temperature_mc").get<int>()),
                    .humidity = air.at("humidity").get<double>(),
                    .pressure = air.at("pressure").get<double>(),
                    .windpower = air.at("wind_kmh").get<double>(),
                    .winddirection = air.at("wind_direction").get<int>(),
                    .acidic = air.at("acidic").get<bool>(),
                    .type = type_at(*this, sample.at(1)),
                });
            }
            return static_cast<int>(samples.size());
        });
    return result;
}

auto weather_generator::types(const weather_query& query) const -> std::vector<weather_type_id> {
    auto climate = climate_json(*this, query);
    add_types(*this, climate);
    auto result = std::vector<weather_type_id>{};
    ask(query.tracks, {.climate = climate, .want = "kind", .limit = 250'000, .by_daylight = true},
        [&](const json& answer) {
            auto samples = 0;
            for (const auto& run : answer.at("kinds")) {
                const auto count = run.at(0).get<int>();
                result.insert(result.end(), count, type_at(*this, run.at(1)));
                samples += count;
            }
            return samples;
        });
    return result;
}

auto weather_generator::temperatures(const weather_query& query) const
    -> std::vector<units::temperature> {
    return ask_temperatures(*this, query, "temperature");
}

auto weather_generator::water_temperatures(const weather_query& query) const
    -> std::vector<units::temperature> {
    return ask_temperatures(*this, query, "water");
}

auto weather_generator::get_default_weather() const -> const weather_type_id& {
    return weather_types[0];
}

auto weather_generator::get_bad_weather() const -> const weather_type_id& {
    const weather_type_id* bad_weather = &get_default_weather();
    for (const weather_type_id& wt : weather_types) {
        if (wt->precip == precip_class::heavy) { bad_weather = &wt; }
    }
    return *bad_weather;
}

auto weather_generator::forecast_priority(const weather_type_id& w) const -> int {
    auto it = std::ranges::find(weather_types, w);
    if (it == weather_types.end()) { return -1; }
    return std::distance(weather_types.begin(), it);
}

auto weather_generator::choose_representative_weather(
    const std::map<weather_type_id, int>& sample_counts) const -> const weather_type_id& {
    if (sample_counts.empty()) { return get_default_weather(); }

    namespace ranges = std::ranges;
    const auto best_sample = ranges::max_element(sample_counts, {}, [this](const auto& entry) {
        return std::pair{entry.second, forecast_priority(entry.first)};
    });
    return best_sample->first;
}

void weather_generator::test_weather(unsigned seed) const {
    const auto step = 20_minutes;
    const auto begin = calendar::turn;
    const auto count = static_cast<int>(2 * calendar::year_length() / step);
    const auto samples = points(
        {.tracks = {{.start = begin, .step = step, .count = count}}, .seed = seed});
    write_to_file(
        "weather.output",
        [&](std::ostream& testfile) {
            testfile << "|;year;season;day;hour;minute;temperature(F);humidity(%);pressure(mB);"
                        "weatherdesc;windspeed(km/h);winddirection"
                     << '\n';

            auto i = begin - step;
            for (const auto& w : samples) {
                i += step;
                int year =
                    to_turns<int>(i - calendar::turn_zero) / to_turns<int>(calendar::year_length())
                    + 1;
                const int hour = hour_of_day<int>(i);
                const int minute = minute_of_hour<int>(i);
                int day;
                if (calendar::eternal_season()) {
                    day = to_days<int>(time_past_new_year(i));
                } else {
                    day = day_of_season<int>(i);
                }
                testfile << "|;" << year << ";" << season_of_year(i) << ";" << day << ";" << hour
                         << ";" << minute << ";" << w.temperature << ";" << w.humidity << ";"
                         << w.pressure << ";" << w.type->name << ";" << w.windpower << ";"
                         << w.winddirection << '\n';
            }
        },
        "weather test file");
}

inline auto maybe_temperature_reader(
    const JsonObject& jo, const std::string& member_name, units::temperature& member,
    bool was_loaded) -> bool {
    try {
        return temperature_reader()(jo, member_name, member, was_loaded);
    } catch (const JsonError&) {
        int legacy_value;
        if (!jo.read(member_name, legacy_value)) { return false; }
        member = units::from_celsius(legacy_value);
    }
    return true;
}

auto weather_pattern::load(const JsonObject& jo, const std::string& /*src*/) -> void {
    mandatory(jo, was_loaded, "id", id);
    optional(jo, was_loaded, "x_scale", x_scale, 1.0);
    optional(jo, was_loaded, "y_scale", y_scale, 1.0);
    optional(jo, was_loaded, "z_scale", z_scale, 1.0);
    optional(jo, was_loaded, "seed_offset", seed_offset, 0);
    optional(jo, was_loaded, "multiplier", multiplier, 1.0);
    optional(jo, was_loaded, "offset", offset, 0.0);
    optional(jo, was_loaded, "humidity_mod", humidity_mod, 0.0);
    optional(jo, was_loaded, "pressure_mod", pressure_mod, 0.0);
    optional(jo, was_loaded, "windpower_mod", windpower_mod, speed_reader(), units::speed{});
    assign(jo, "temperature_mod", temperature_mod);
    optional(jo, was_loaded, "active_threshold", active_threshold, 0.0);
    optional(jo, was_loaded, "acidic", acidic, false);
}

void weather_pattern::check() const {
    if (x_scale == 0.0 || y_scale == 0.0 || z_scale == 0.0) {
        debugmsg("Weather pattern %s has a zero noise scale", id.c_str());
    }
}

auto weather_generator::load(const JsonObject& jo, const std::string& /*src*/) -> void {
    static const std::array<std::pair<std::string, int>, NUM_SEASONS> legacy_temp_id_values = {{
        {"spring_temp_manual_mod", 0},
        {"summer_temp_manual_mod", 10},
        {"autumn_temp_manual_mod", 0},
        {"winter_temp_manual_mod", -15},
    }};
    static const std::array<std::string, NUM_SEASONS> season_temp_ids =
        {"spring_temp", "summer_temp", "autumn_temp", "winter_temp"};
    static const std::array<std::string, NUM_SEASONS> season_humidity_ids =
        {"spring_humidity_manual_mod", "summer_humidity_manual_mod", "autumn_humidity_manual_mod",
         "winter_humidity_manual_mod"};

    mandatory(jo, was_loaded, "id", id);

    const bool has_legacy_temperature_settings =
        jo.has_member("base_temperature")
        || std::ranges::any_of(legacy_temp_id_values, [&jo](const auto& member) {
               return jo.has_member(member.first);
           });
    // Handling legacy temperature settings
    // Don't handle legacy settings in strict mode, let it error
    if (!json_report_strict && has_legacy_temperature_settings) {
        const float base_temp = jo.get_float("base_temperature", 0.0);
        for (size_t i = 0; i < season_temp_ids.size(); i++) {
            season_stats[i].average_temperature = units::from_celsius(
                base_temp + jo.get_int(legacy_temp_id_values[i].first, 0)
                + legacy_temp_id_values[i].second);
        }
    }
    // Reading temperature settings
    for (size_t i = 0; i < season_temp_ids.size(); i++) {
        maybe_temperature_reader(jo, season_temp_ids[i], season_stats[i].average_temperature, false);
        assign(jo, season_humidity_ids[i], season_stats[i].humidity_mod);
    }

    // Reading other weather settings.
    optional(jo, was_loaded, "base_humidity", base_humidity, 50.0);
    optional(jo, was_loaded, "base_pressure", base_pressure, 0.0);
    optional(jo, was_loaded, "base_acid", base_acid, 0.0);
    optional(jo, was_loaded, "base_wind", base_wind, speed_reader(), units::speed{});
    optional(jo, was_loaded, "base_wind_distrib_peaks", base_wind_distrib_peaks, 0);
    optional(jo, was_loaded, "base_wind_season_variation", base_wind_season_variation, 0);

    if (!assign(jo, "temperature_daily_amplitude", temperature_daily_amplitude) && !was_loaded) {
        temperature_daily_amplitude = 5_c;
    }
    if (!assign(jo, "temperature_noise_amplitude", temperature_noise_amplitude) && !was_loaded) {
        temperature_noise_amplitude = 8_c;
    }

    optional(jo, was_loaded, "weather_types", weather_types, auto_flags_reader<weather_type_id>{});
    if (weather_types.empty()) {
        jo.throw_error("expected at least 1 weather type", "weather_types");
    }
    optional(jo, was_loaded, "weather_patterns", weather_patterns,
             auto_flags_reader<weather_pattern_id>{});
}

void weather_generator::check() const {
    for (const weather_type_id& weather_type : weather_types) {
        if (!weather_type.is_valid()) {
            debugmsg("Base weather %s references invalid weather type %s", id.c_str(),
                     weather_type.c_str());
        }
    }
    for (const weather_pattern_id& weather_pattern : weather_patterns) {
        if (!weather_pattern.is_valid()) {
            debugmsg("Base weather %s references invalid weather pattern %s", id.c_str(),
                     weather_pattern.c_str());
        }
    }
}

const weather_pattern& weather_patterns::get(const weather_pattern_id& id) {
    return weather_pattern_factory.obj(id);
}

const weather_generator& base_weathers::get(const base_weather_id& id) {
    return base_weather_factory.obj(id);
}
