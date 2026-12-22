#pragma once

#include <compare>
#include <optional>
#include <string>
#include <vector>

namespace engine_client {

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

} // namespace engine_client
