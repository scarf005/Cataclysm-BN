#pragma once

#include "calendar.h"
#include "coordinates.h"
#include "units/speed.h"
#include "units_temperature.h"
#include "weather_type.h"

#include <map>
#include <string>
#include <vector>

class JsonObject;
struct weather_pattern;
using weather_pattern_id = string_id<weather_pattern>;
class weather_generator;
using base_weather_id = string_id<weather_generator>;

struct w_point {
    units::temperature temperature = 0_f;
    double humidity = 0;
    double pressure = 0;
    /// Wind speed in km/h.
    double windpower = 0;
    /// Where the wind comes from, in degrees.
    int winddirection = 0;
    bool acidic = false;
    /// The type for this air, without the overrides of `weather_manager`.
    weather_type_id type = weather_type_id::NULL_ID();
};

/// `count` samples at one place: at `start`, `start + step` and so on. The height does not change
/// the outdoor air.
struct weather_track {
    point_abs_ms pos = {};
    time_point start = calendar::turn;
    time_duration step = 1_turns;
    int count = 1;
};

/// Put everything that is needed at once into one query: each one is a request to exp-server.
struct weather_query {
    std::vector<weather_track> tracks = {};
    /// World seed.
    unsigned seed = 0;
    const calendar_config& calendar = calendar::config;
};

struct season_modifier {
    units::temperature average_temperature = 0_c;
    int humidity_mod = 0;
};

class weather_generator {
public:
    bool was_loaded = false;
    base_weather_id id;
    // Average humidity
    double base_humidity = 0;
    // Average atmospheric pressure
    double base_pressure = 0;
    double base_acid = 0;
    // Average yearly windspeed
    units::speed base_wind;
    // How much the wind peaks above average
    int base_wind_distrib_peaks = 0;
    std::array<season_modifier, 4> season_stats;
    // How much the wind folows seasonal variation ( lower means more change )
    int base_wind_season_variation = 0;

    // Half the difference between coldest hour and warmest hour
    units::temperature temperature_daily_amplitude = 5_c;
    // Half the difference between coldest point in 3D coords and warmest one
    units::temperature temperature_noise_amplitude = 8_c;

    std::vector<weather_type_id> weather_types;
    std::vector<weather_pattern_id> weather_patterns;
    weather_generator();

    void load(const JsonObject& jo, const std::string& src);
    void check() const;
    auto get_bad_weather() const -> const weather_type_id&;
    auto get_default_weather() const -> const weather_type_id&;

    auto forecast_priority(const weather_type_id& w) const -> int;
    auto choose_representative_weather(const std::map<weather_type_id, int>& sample_counts) const
        -> const weather_type_id&;

    /// The weather of the query, sample by sample in the order of the tracks. exp-server knows the
    /// rules. Without its answer the game stops, see `calculation::demand`.
    /// A type can need day or night: that is the day or night of now, also for another time.
    auto points(const weather_query& query) const -> std::vector<w_point>;
    auto types(const weather_query& query) const -> std::vector<weather_type_id>;
    /// The air without the weather patterns, as food feels it.
    auto temperatures(const weather_query& query) const -> std::vector<units::temperature>;
    auto water_temperatures(const weather_query& query) const -> std::vector<units::temperature>;
    /// Writes two years of weather to a CSV file.
    void test_weather(unsigned seed) const;
};

struct weather_pattern {
    bool was_loaded = false;
    weather_pattern_id id;
    double x_scale = 1.0;
    double y_scale = 1.0;
    double z_scale = 1.0;
    int seed_offset = 0;
    double multiplier = 1.0;
    double offset = 0.0;
    double humidity_mod = 0.0;
    double pressure_mod = 0.0;
    /// Wind added to `w_point::windpower` for each 1.0 of pattern value.
    units::speed windpower_mod;
    units::temperature temperature_mod = 0_c;
    double active_threshold = 0.0;
    bool acidic = false;

    void load(const JsonObject& jo, const std::string& src);
    void check() const;
};

namespace weather_patterns {
const weather_pattern& get(const weather_pattern_id& id);
} // namespace weather_patterns

namespace base_weathers {
const weather_generator& get(const base_weather_id& id);
} // namespace base_weathers
