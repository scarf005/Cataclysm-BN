#pragma once

namespace engine_client
{
struct screen_view;
}

#include "calendar.h"
#include "type_id.h"

#include <cstdint>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <utility>
#include <vector>

class item;
class JsonObject;
class JsonOut;
struct itype;

struct morale_bonus {
    int bonus = 0;
    /// No limit if this is 0, unless `capped`.
    int max_bonus = 0;
    /// Only a type that is permanent in its JSON may last forever, which is 0.
    time_duration duration = 6_minutes;
    time_duration decay_start = 3_minutes;
    bool capped = false;
    const itype *item_type = nullptr;
};

/// The causes of lasting morale that a character has now.
struct morale_causes {
    struct effect_level {
        efftype_id id;
        int intensity = 0;
        bodypart_str_id part = bodypart_str_id::NULL_ID();
    };
    std::vector<const item *> worn = {};
    std::vector<trait_id> traits = {};
    std::vector<effect_level> effects = {};
    int perceived_pain = 0;
};

/// The morale of one character. exp-server owns it and has its rules.
///
/// This collects changes and holds a copy of what the game reads. A read after a change sends the
/// changes first, so it is always right, and a request is only needed there. If exp-server is
/// gone, the program ends, see `calculation::demand`, and the last save stands.
class player_morale
{
    public:
        player_morale();
        ~player_morale();
        player_morale( const player_morale & ) = delete;
        auto operator=( const player_morale & ) -> player_morale & = delete; // *NOPAD*
        /// Trades places.
        auto operator=( player_morale &&other ) noexcept -> player_morale&; // *NOPAD*

        auto add( const morale_type &type, const morale_bonus &what ) -> void;
        auto remove( const morale_type &type ) -> void;
        auto clear() -> void;
        auto decay( const time_duration &ticks ) -> void;
        auto on_mutation_gain( const trait_id &mid ) -> void;
        auto on_mutation_loss( const trait_id &mid ) -> void;
        auto on_perceived_pain( int pain ) -> void;
        auto on_item_wear( const item &it ) -> void;
        auto on_item_takeoff( const item &it ) -> void;
        auto on_effect_int_change( const morale_causes::effect_level &now ) -> void;
        /// Start again from the causes if the lasting morale does not fit them. Returns whether it did.
        auto check( const morale_causes &causes ) -> bool;

        auto has( const morale_type &type ) const -> bool;
        /// The first bonus of this type.
        auto get( const morale_type &type ) const -> int;
        auto get_level() const -> int;
        auto panel( int focus_eq, int pain_penalty, int fatigue_cap ) const -> engine_client::screen_view;

        auto store( JsonOut &jsout ) const -> void;
        auto load( const JsonObject &jsin ) -> void;

    private:
        auto change( nlohmann::json what ) -> void;
        /// Something other than its cause may have changed a lasting point.
        auto disturb() -> void;
        /// Send the changes and read the copy. `wish` asks for more.
        auto ask( nlohmann::json wish ) const -> nlohmann::json;
        auto refresh() const -> void;

        std::uint64_t id_;
        /// What exp-server has, or nothing if its effect must be computed again.
        std::optional<int> pain_ = 0;
        /// The causes that fit at the last check, until something else could change lasting morale.
        std::string checked_;
        mutable nlohmann::json changes_ = nlohmann::json::array();
        mutable bool sent_ = false;
        mutable int level_ = 0;
        mutable std::vector<std::pair<morale_type, int>> values_;
};
