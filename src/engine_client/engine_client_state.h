#pragma once

#include "engine_client/engine_client_mode.h"
#include "engine_client/item_row.h"
#include "engine_client/look.h"
#include "engine_client/map_position.h"
#include "game_client/client_interaction.h"

#include <compare>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace engine_client {

/// An optional value that its copies share and nobody changes. Hundreds of cells hold one of a few
/// looks, so a cell costs a pointer for it, and two that share it compare without reading it. The
/// published state and the event that carries a change of it share its avatar and environment.
/// Assign a changed copy to change it.
template <typename Value> class shared_value {
public:
    shared_value() = default;
    shared_value(std::nullopt_t /*none*/) {}
    shared_value(Value value): held_(std::make_shared<const Value>(std::move(value))) {}
    explicit operator bool() const { return held_ != nullptr; }
    auto has_value() const -> bool;
    auto operator*() const -> const Value& { return *held_; }
    auto operator->() const -> const Value* { return held_.get(); }
    auto operator==(const shared_value& other) const -> bool {
        return held_ == other.held_ || (held_ && other.held_ && *held_ == *other.held_);
    }
    auto operator<=>(const shared_value& other) const -> std::compare_three_way_result_t<Value> {
        if (held_ && other.held_) { return *held_ <=> *other.held_; }
        return (held_ != nullptr) <=> (other.held_ != nullptr);
    }

private:
    std::shared_ptr<const Value> held_;
};

template <typename Value> auto shared_value<Value>::has_value() const -> bool {
    return held_ != nullptr;
}

struct field_entry {
    look appearance;
    int intensity = 0;
    /// The field's type hides the items under it from the native view.
    bool hides_items = false;
    auto operator<=>(const field_entry&) const = default;
};
enum class knowledge { remembered, visible, sensed };
/// The colored light reaching a square, as the native tiles view tints it: the light's game-data
/// color as
/// `#rrggbb` and its strength, twice its light level, from 1 to 255.
struct light_glow {
    std::string color = {};
    int strength = 0;
    auto operator<=>(const light_glow&) const = default;
};
/// The two layers the avatar memorized for a cell.
struct memory_layers {
    shared_value<look> terrain;
    shared_value<look> overlay = std::nullopt;
    auto operator<=>(const memory_layers&) const = default;
};
/// What the avatar knows of a square, whichever square it is.
struct cell_facts {
    knowledge known = knowledge::visible;
    shared_value<look> terrain = std::nullopt;
    shared_value<look> furniture = std::nullopt;
    std::vector<field_entry> fields = {};
    /// A corpse on the square can rise; the native view marks it.
    bool reviving = false;
    /// A cargo part of a vehicle on the square holds items; the native view highlights the part.
    bool cargo = false;
    /// The square is not outside: a roof or a floor above covers it, so weather does not fall
    /// there.
    bool roofed = false;
    std::vector<look> traps = {};
    std::vector<look> items = {};
    shared_value<look> vehicle = std::nullopt;
    std::optional<int> light = std::nullopt;
    std::optional<light_glow> glow = std::nullopt;
    /// A square in sight on the avatar's level that the native view looks through: how many levels
    /// down the square is that it draws here. Bare open air has nothing else.
    std::optional<int> below = std::nullopt;
    std::optional<memory_layers> memory = std::nullopt;
    auto operator<=>(const cell_facts&) const = default;
};
/// A square the avatar knows. Thousands of squares have the same few dozen facts, which they share.
struct cell {
    position at;
    shared_value<cell_facts> facts = std::nullopt;
    auto operator->() const -> const cell_facts* { return &*facts; }
    auto operator<=>(const cell&) const = default;
};
/// A direction the native game names: a stable id (`north`, `southwest_above`, `center`, `above`)
/// and its name in the connection's language.
struct heading {
    std::string id = {};
    std::string name = {};
    auto operator<=>(const heading&) const = default;
};
/// A hurt creature's health in the fifths and color of the native look-around bar.
struct entity_health {
    int fifths = 0;
    std::string color = {};
    auto operator<=>(const entity_health&) const = default;
};
/// `sensed` entities carry only id, position and sense.
struct entity {
    std::string id = {};
    position at;
    knowledge known = knowledge::visible;
    std::optional<look> appearance = std::nullopt;
    std::optional<std::string> name = std::nullopt;
    /// Sprites drawn over a character, bottom first: worn and wielded items, mutations, bionics.
    std::vector<look> overlays = {};
    /// The ids of the mutations of a character by mutation type, which tint the mutation overlays.
    std::map<std::string, std::vector<std::string>> traits = {};
    /// How the creature regards the avatar (hostile, friendly, neutral, any) and whether it is
    /// aware of it: the native view marks monsters and NPCs with it.
    std::optional<std::string> attitude = std::nullopt;
    bool aware = false;
    /// None at full health.
    std::optional<entity_health> health = std::nullopt;
    std::vector<std::string> statuses = {};
    std::optional<std::string> sense = std::nullopt;
    auto operator<=>(const entity&) const = default;
};
struct avatar_stat {
    std::string id = {};
    std::string label = {};
    std::string value = {};
    /// Native color name of the stat, empty when the sidebar does not color it.
    std::string color = {};
    /// The abbreviation the native sidebar prints before the value, translated; empty where it
    /// prints none.
    std::string short_label = {};
    auto operator<=>(const avatar_stat&) const = default;
};
/// The native sidebar as the terminal shows it: the side it sits on, its width in columns and its
/// cells.
struct sidebar_value {
    /// `left` or `right`.
    std::string side = {};
    int width = 0;
    game_client::interaction_canvas canvas;
    auto operator<=>(const sidebar_value&) const = default;
};
/// What the avatar is busy with over turns, as the native wait popup names it: the activity's id
/// and verb and, when it is of a set length, the thousandths of it done.
struct activity_value {
    std::string id = {};
    std::string name = {};
    std::optional<int> done = std::nullopt;
    auto operator<=>(const activity_value&) const = default;
};
struct avatar_value {
    std::string id = {};
    position at;
    std::string name = {};
    std::optional<look> appearance = std::nullopt;
    std::vector<look> overlays = {};
    std::map<std::string, std::vector<std::string>> traits = {};
    std::vector<avatar_stat> stats = {};
    /// The wielded item, the worn items, then the carried stacks. Items have no instance IDs.
    std::vector<inventory_entry> inventory = {};
    sidebar_value sidebar;
    /// The modes `set_mode` sets, with their values now.
    std::vector<mode_value> modes = {};
    /// The stacks on the avatar's own square, which a pickup chooses from.
    std::vector<inventory_entry> ground = {};
    std::optional<activity_value> activity = std::nullopt;
    carry_load load = {};
    auto operator<=>(const avatar_value&) const = default;
};
/// A file of the game data that adds sprites to the tilesets its `compatibility` names.
struct mod_tileset_file {
    /// The JSON file, and the folder its sheet files are named from.
    std::string path = {};
    std::string base = {};
    /// Which `mod_tileset` of the file this is, counting from 1.
    int index = 1;
    std::vector<std::string> compatibility = {};
    auto operator<=>(const mod_tileset_file&) const = default;
};
/// The sky over the avatar: how much daylight there is, where the sun or the moon is and what the
/// weather lets fall.
struct sky_value {
    /// The daylight now, in percent of full day.
    int daylight = 0;
    /// The weather's precipitation: `none`, `very_light`, `light`, `medium` or `heavy`.
    std::string precipitation = "none";
    /// What falls is rain, not snow.
    bool rain = false;
    /// How much ambient light the weather takes away, in the game's light points.
    int dimming = 0;
    /// How far the sun has crossed the sky from sunrise to sunset, in percent; empty at night.
    std::optional<int> sun;
    /// How far the moon has crossed the night sky from sunset to sunrise, in percent; empty by day.
    std::optional<int> moon;
    /// The moon's phase: `new`, `waxing_crescent`, `half_moon_waxing`, `waxing_gibbous`, `full`,
    /// `waning_gibbous`, `half_moon_waning` or `waning_crescent`.
    std::string moon_phase = "new";
    auto operator<=>(const sky_value&) const = default;
};
struct environment_value {
    std::string turn = {};
    std::string time = {};
    std::string weather = {};
    std::string season = {};
    sky_value sky = {};
    /// The tilesets of the loaded game data, in the order the native view applies them.
    std::vector<mod_tileset_file> mod_tilesets = {};
    auto operator<=>(const environment_value&) const = default;
};

/// What the avatar knows. Cells are sparse: absent inside the coverage means unknown.
struct world_state {
    std::optional<bounds> coverage = std::nullopt;
    /// The squares of the avatar's level a map click resolves to: the native terrain window.
    std::optional<bounds> view = std::nullopt;
    std::map<position, cell> cells = {};
    std::map<std::string, entity> entities = {};
    shared_value<avatar_value> avatar = std::nullopt;
    shared_value<environment_value> environment = std::nullopt;
    /// The native auto-move route a map click planned and not yet confirmed, nearest square first.
    std::vector<position> route = {};
    auto operator==(const world_state&) const -> bool = default;
};

} // namespace engine_client
