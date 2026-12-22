#pragma once

#include "engine_client/engine_client_mode.h"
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

/// Absolute map square. `dim` is the game dimension_id; "" is the primary dimension.
struct position {
    std::string dim = {};
    int x = 0;
    int y = 0;
    int z = 0;
    auto operator==(const position&) const -> bool = default;
    /// By place before dimension: places of one dimension, as in every map of cells, compare as
    /// numbers.
    auto operator<=>(const position& other) const -> std::strong_ordering {
        if (const auto order = std::tie(x, y, z) <=> std::tie(other.x, other.y, other.z);
            order != 0) {
            return order;
        }
        return dim <=> other.dim;
    }
};
struct bounds {
    position min;
    position max;
    auto operator<=>(const bounds&) const = default;
};
/// Whether `at` is a square of `area`: in its dimension and within its corners, both included.
auto inside(const bounds& area, const position& at) -> bool;
/// The paint of a vehicle part as `#rrggbb`; an empty member is unpainted.
struct look_tint {
    std::string bg = {};
    std::string fg = {};
    auto operator<=>(const look_tint&) const = default;
};
/// What a tileset needs to tint the sprite of a mutation: its id, and its types and flags, which
/// its `tint_pairs` are keyed by.
struct look_mutation {
    std::string id = {};
    std::vector<std::string> types = {};
    std::vector<std::string> flags = {};
    auto operator<=>(const look_mutation&) const = default;
};
/// What an item's own variables set of the tint of one layer of its sprite, over the tileset's.
struct look_tint_layer {
    /// `#rrggbb`.
    std::string color = {};
    std::string blend_mode = {};
    std::optional<float> contrast = std::nullopt;
    std::optional<float> saturation = std::nullopt;
    std::optional<float> brightness = std::nullopt;
    auto empty() const -> bool;
    auto operator<=>(const look_tint_layer&) const = default;
};
struct look_tint_vars {
    look_tint_layer bg;
    look_tint_layer fg;
    auto operator<=>(const look_tint_vars&) const = default;
};
/// Appearance from game data, so text clients need no tileset. The optional members give a tiled
/// client what only the engine can know: the sprite id when it is not `id`, the data's fallback
/// ids, and the shape the native tile selection computed from the neighbours.
struct look {
    std::string kind = {};
    std::optional<std::string> id = std::nullopt;
    /// Player-facing name as the native look shows it ("floor" for t_floor); absent when the data
    /// has none.
    std::optional<std::string> name = std::nullopt;
    std::string glyph = {};
    std::string color = {};
    /// Tile id native tilesets look up when it differs from `id` (corpses, characters).
    std::optional<std::string> tile = std::nullopt;
    /// The `looks_like` chain of the game data, nearest first.
    std::vector<std::string> looks_like = {};
    /// Multitile key of the native selection: center, corner, edge, t_connection, end_piece,
    /// unconnected, open, broken.
    std::optional<std::string> subtile = std::nullopt;
    /// Quarter turns of the native selection, 0 north, 1 west, 2 south, 3 east.
    std::optional<int> rotation = std::nullopt;
    /// Side a creature faces: left or right.
    std::optional<std::string> facing = std::nullopt;
    /// Items on the square when there are several; set on the displayed (last) item, which the
    /// native view then highlights.
    std::optional<int> stack = std::nullopt;
    /// Paint a tileset multiplies into the part's sprites: the vehicle part's own colors.
    std::optional<look_tint> tint = std::nullopt;
    /// Set on the overlay of a mutation.
    std::optional<look_mutation> mutation = std::nullopt;
    /// The ids a tileset's tints are keyed by for this thing, in the order the native view tries
    /// them (the flags, then the id), kept to the tints the client said its tileset has.
    std::vector<std::string> tint_keys = {};
    /// The tint an item's own variables ask for, over what the tileset's tints give.
    std::optional<look_tint_vars> tint_vars = std::nullopt;
    /// Terrain that stands as a wall, which a view drawn from above can raise: `WALL`, or joined to
    /// walls
    /// (`CONNECT_TO_WALL`) and not `FLAT`, as a closed door or a window.
    bool wall = false;
    /// Terrain the data flags `WINDOW`.
    bool window = false;
    /// Of terrain and furniture: the data's `coverage`, the percent of a person behind it that it
    /// covers.
    int coverage = 0;
    /// Of terrain, furniture and fields: what the thing stands as, `door`, `fence`, `plant`,
    /// `seat`, `table`, `bed`, `fire` or `gas`; empty for anything else.
    std::string form = {};
    auto operator<=>(const look&) const = default;
};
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
/// The native condition marker at the start of an item name (`||`, `|\`, ...) and its color name.
struct item_durability {
    std::string symbol = {};
    std::string color = {};
    auto operator<=>(const item_durability&) const = default;
};
/// A quantity out of the most it can be.
struct item_amount {
    std::int64_t current = 0;
    std::int64_t max = 0;
    auto operator<=>(const item_amount&) const = default;
};
struct item_category_facts {
    std::string id = {};
    /// The translated category heading the native lists print.
    std::string name = {};
    auto operator<=>(const item_category_facts&) const = default;
};
/// One item held by a container, which has no row of its own.
struct contained_item {
    std::string name = {};
    look appearance = {};
    std::int64_t volume_ml = 0;
    std::int64_t weight_g = 0;
    std::int64_t count = 0;
    /// The volume and weight in the player's units.
    std::string volume_text = {};
    std::string weight_text = {};
    auto operator<=>(const contained_item&) const = default;
};
/// What the game knows of the items one row stands for, as numbers and ids rather than text.
struct item_row_facts {
    /// Of the whole row.
    std::int64_t volume_ml = 0;
    std::int64_t weight_g = 0;
    /// Charges of a charges item, else items.
    std::int64_t count = 0;
    item_category_facts category = {};
    /// `wielded`, `worn`, `carried` or `ground`.
    std::string slot = {};
    /// Damage taken out of the most the item takes; negative when reinforced.
    std::optional<item_amount> damage = std::nullopt;
    /// Ammunition or power loaded out of what it holds, of a tool, gun or magazine.
    std::optional<item_amount> charge = std::nullopt;
    /// Ids of the body parts the item covers when worn.
    std::vector<std::string> covers = {};
    /// The carry volume the item adds while worn.
    std::optional<std::int64_t> storage_ml = std::nullopt;
    /// The volume a container or holster holds at most, and what it holds now.
    std::optional<std::int64_t> capacity_ml = std::nullopt;
    std::vector<contained_item> contents = {};
    /// The volumes and the weight above in the player's units, empty where the number is absent,
    /// and for a container what its contents take out of what it holds.
    std::string volume_text = {};
    std::string weight_text = {};
    std::string storage_text = {};
    std::string capacity_text = {};
    std::string fill_text = {};
    auto operator<=>(const item_row_facts&) const = default;
};
/// The character's one shared carry volume and weight, and the most of each.
struct carry_load {
    std::int64_t volume_ml = 0;
    std::int64_t volume_capacity_ml = 0;
    std::int64_t weight_g = 0;
    std::int64_t weight_capacity_g = 0;
    /// The volume and weight carried out of the most of each, in the player's units.
    std::string volume_text = {};
    std::string weight_text = {};
    auto operator<=>(const carry_load&) const = default;
};

struct inventory_entry {
    /// Names the row for the item operations; stable while the stack stays what it is.
    std::string id = {};
    look appearance;
    /// The display name the native UI shows, without color markup.
    std::string name = {};
    /// How much the row holds in native units, charges of a charges item, else items: the most a
    /// pickup or drop of the row takes.
    std::optional<std::uint64_t> count = std::nullopt;
    /// "wielded", "worn" or "carried"; absent for items on the ground.
    std::optional<std::string> slot = std::nullopt;
    /// Present when `name` starts with the native condition marker: the marker and the color it is
    /// drawn in.
    std::optional<item_durability> durability = std::nullopt;
    /// The row the way the native lists word it: the stack's display name with its count and
    /// condition marker as color markup, then the translated slot for a wielded or worn item.
    std::string label = {};
    item_row_facts facts = {};
    /// The `item_operation` verbs a client may run on the row by its `id`. The game may still
    /// refuse one as it runs, and says why.
    std::vector<std::string> actions = {};
    auto operator<=>(const inventory_entry&) const = default;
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
    /// Whether leaving now would lose what happened since the last save.
    bool unsaved = false;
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
