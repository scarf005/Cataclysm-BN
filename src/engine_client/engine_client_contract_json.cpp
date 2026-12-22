#include "engine_client/engine_client_component.h"
#include "engine_client/engine_client_contract.h"
#include "engine_client/engine_client_event.h"
#include "engine_client/engine_client_json_writer.h"
#include "engine_client/engine_client_panels.h"
#include "engine_client/screen_lookup.h"
#include "exp_grid.h"
#include "translations.h"
#include "utils/string_formatter.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <map>
#include <nlohmann/json.hpp>
#include <ranges>
#include <tuple>
#include <unordered_map>

namespace engine_client {
namespace {
// Members are written in the documented order of the schema.
using names_by_key = std::map<std::string, std::vector<std::string>>;

auto write(json_writer& out, const clock_point& at) -> void;
auto write(json_writer& out, const position& value) -> void;
auto write(json_writer& out, const bounds& value) -> void;
auto write(json_writer& out, const look& value) -> void;
auto write(json_writer& out, const look_tint_layer& value) -> void;
auto write(json_writer& out, const field_entry& value) -> void;
auto write(json_writer& out, const cell& value) -> void;
auto write(json_writer& out, const entity& value) -> void;
auto write(json_writer& out, const gone_entity& value) -> void;
auto write(json_writer& out, const avatar_stat& value) -> void;
auto write(json_writer& out, const inventory_entry& value) -> void;
auto write(json_writer& out, const item_amount& value) -> void;
auto write(json_writer& out, const item_category_facts& value) -> void;
auto write(json_writer& out, const contained_item& value) -> void;
auto write(json_writer& out, const item_row_facts& value) -> void;
auto write(json_writer& out, const carry_load& value) -> void;
auto write(json_writer& out, const mode_value& value) -> void;
auto write(json_writer& out, const heading& value) -> void;
auto write(json_writer& out, const sidebar_value& value) -> void;
auto write(json_writer& out, const activity_value& value) -> void;
auto write(json_writer& out, const environment_value& value) -> void;
auto write(json_writer& out, const sky_value& value) -> void;
auto write(json_writer& out, const mod_tileset_file& value) -> void;
auto write(json_writer& out, const readiness& value) -> void;
auto write(json_writer& out, const action& value) -> void;
auto write(json_writer& out, const arg_shape& shape) -> void;
auto write(json_writer& out, const affordance& value) -> void;
auto write(json_writer& out, const shortcut& value) -> void;
auto write(json_writer& out, const row& value) -> void;
auto write(json_writer& out, const list_column& value) -> void;
auto write(json_writer& out, const tab_entry& value) -> void;
auto write(json_writer& out, const panel_stat& value) -> void;
auto write(json_writer& out, const form_field& value) -> void;
auto write(json_writer& out, const form_option& value) -> void;
auto write(json_writer& out, const grid_point& value) -> void;
auto write(json_writer& out, const grid_region& value) -> void;
auto write(json_writer& out, const grid_span& value) -> void;
auto write(json_writer& out, const item_list& value) -> void;
auto write(json_writer& out, const waypoint_leg& value) -> void;
auto write(json_writer& out, const waypoint_plan& value) -> void;
auto write(json_writer& out, const tile_part& value) -> void;
auto write(json_writer& out, const text_segment& value) -> void;
auto write(json_writer& out, const changes& delta) -> void;
auto write(json_writer& out, const message_value& line) -> void;
auto write(json_writer& out, const game_client::interaction_canvas& canvas) -> void;
auto write(json_writer& out, const game_client::interaction_column& value) -> void;
auto write(json_writer& out, const game_client::interaction_mark& value) -> void;
auto write(json_writer& out, const game_client::interaction_overmap& om) -> void;
auto write(json_writer& out, const names_by_key& value) -> void;
template <typename Value> auto write(json_writer& out, const std::vector<Value>& values) -> void;

template <typename Value> auto put(json_writer& out, const Value& value) -> void {
    if constexpr (requires { out.value(value); }) {
        out.value(value);
    } else {
        write(out, value);
    }
}
template <typename Value>
auto member(json_writer& out, const std::string_view name, const Value& value) -> void {
    out.key(name);
    put(out, value);
}
/// The member `name`, left out when `value` is empty, absent or false.
template <typename Value>
auto member_if(json_writer& out, const std::string_view name, const Value& value) -> void {
    if constexpr (requires { value.has_value(); }) {
        if (value) { member(out, name, *value); }
    } else if constexpr (requires { value.empty(); }) {
        if (!value.empty()) { member(out, name, value); }
    } else {
        static_assert(std::same_as<Value, bool>);
        if (value) { member(out, name, true); }
    }
}
template <typename Value> auto write(json_writer& out, const std::vector<Value>& values) -> void {
    out.array([&] {
        for (const auto& value : values) { put(out, value); }
    });
}
auto write(json_writer& out, const names_by_key& value) -> void {
    out.object([&] {
        for (const auto& [key, names] : value) {
            // Unlike the names of members, keys from game data may need escapes.
            out.raw(to_wire(key) + ":" + to_wire(names));
        }
    });
}

auto write(json_writer& out, const clock_point& at) -> void {
    out.object([&] {
        member(out, "epoch", at.epoch);
        member(out, "sequence", std::to_string(at.sequence));
        member(out, "revision", std::to_string(at.revision));
    });
}
auto write(json_writer& out, const position& value) -> void {
    // An event can name thousands of squares, so the numbers go in as one piece.
    auto numbers = std::array<char, 64>{};
    auto* end = numbers.begin();
    const auto put = [&](const std::string_view name, const int number) {
        end = std::ranges::copy(name, end).out;
        end = std::to_chars(end, numbers.end(), number).ptr;
    };
    put(R"("x":)", value.x);
    put(R"(,"y":)", value.y);
    put(R"(,"z":)", value.z);
    out.object([&] {
        member(out, "dim", value.dim);
        out.raw({numbers.begin(), end});
    });
}
/// Native interaction positions are bubble-relative; the wire is absolute.
auto absolute(const game_client::interaction_position& value, const bubble_frame& frame)
    -> position {
    return {.dim = frame.dim, .x = value.x + frame.x, .y = value.y + frame.y, .z = value.z};
}
auto write(json_writer& out, const look_tint_layer& value) -> void {
    out.object([&] {
        member_if(out, "color", value.color);
        member_if(out, "blend_mode", value.blend_mode);
        member_if(out, "contrast", value.contrast);
        member_if(out, "saturation", value.saturation);
        member_if(out, "brightness", value.brightness);
    });
}
struct look_options {
    /// The kind a cell layer already says, which its looks leave out.
    std::optional<std::string_view> layer = std::nullopt;
};
auto write_look(json_writer& out, const look& value, const look_options& options) -> void {
    out.object([&] {
        if (value.kind != options.layer) { member(out, "kind", value.kind); }
        out.key("id");
        if (value.id) {
            out.value(*value.id);
        } else {
            out.value(nullptr);
        }
        member(out, "glyph", value.glyph);
        member(out, "color", value.color);
        member_if(out, "name", value.name);
        member_if(out, "tile", value.tile);
        member_if(out, "looks_like", value.looks_like);
        // A cell layer is always shaped, so the `center` subtile is the default there.
        if (!options.layer || value.subtile != "center") {
            member_if(out, "subtile", value.subtile);
        }
        // No turn is the default, left out.
        if (value.rotation != 0) { member_if(out, "rotation", value.rotation); }
        member_if(out, "facing", value.facing);
        member_if(out, "stack", value.stack);
        member_if(out, "wall", value.wall);
        member_if(out, "window", value.window);
        // No coverage is the default, left out.
        if (value.coverage != 0) { member(out, "coverage", value.coverage); }
        member_if(out, "form", value.form);
        if (value.mutation) {
            out.key("mutation");
            out.object([&] {
                member(out, "id", value.mutation->id);
                member(out, "types", value.mutation->types);
                member(out, "flags", value.mutation->flags);
            });
        }
        member_if(out, "tint_keys", value.tint_keys);
        if (value.tint_vars) {
            out.key("tint_vars");
            out.object([&] {
                member_if(out, "bg", value.tint_vars->bg);
                member_if(out, "fg", value.tint_vars->fg);
            });
        }
        if (value.tint) {
            out.key("tint");
            out.object([&] {
                member_if(out, "bg", value.tint->bg);
                member_if(out, "fg", value.tint->fg);
            });
        }
    });
}
auto write(json_writer& out, const look& value) -> void { write_look(out, value, {}); }
/// The look `value` of the cell layer `layer`, as the member `name`.
struct layer_member {
    std::string_view name;
    std::string_view layer;
    const look& value;
};
auto write_layer(json_writer& out, const layer_member& options) -> void {
    out.key(options.name);
    write_look(out, options.value, {.layer = options.layer});
}
struct layers_member {
    std::string_view name;
    std::string_view layer;
    const std::vector<look>& values;
};
auto write_layers(json_writer& out, const layers_member& options) -> void {
    if (options.values.empty()) { return; }
    out.key(options.name);
    out.array([&] {
        for (const auto& value : options.values) {
            write_look(out, value, {.layer = options.layer});
        }
    });
}
/// The localized line for a planned map route, which the engine walks when its end is selected
/// again.
auto route_text(const std::vector<position>& route) -> std::string {
    const auto steps = static_cast<int>(route.size());
    //~ The planned map travel route; %d is its length in squares.
    return string_format(
        vgettext("Route of %d square; select its end again to go.",
                 "Route of %d squares; select its end again to go.", steps),
        steps);
}
auto write(json_writer& out, const field_entry& value) -> void {
    out.object([&] {
        write_layer(out, {.name = "look", .layer = "field", .value = value.appearance});
        member(out, "intensity", value.intensity);
        member_if(out, "hides_items", value.hides_items);
    });
}
auto known_name(const knowledge value) -> std::string_view {
    switch (value) {
        case knowledge::remembered:
            return "remembered";
        case knowledge::visible:
            return "visible";
        case knowledge::sensed:
            return "sensed";
    }
    return "sensed";
}
/// The members of a cell but its place.
auto write_facts(json_writer& out, const cell_facts& value) -> void {
    member(out, "known", known_name(value.known));
    const auto layer =
        [&](const std::string_view name, const std::string_view of,
            const shared_value<look>& shown) {
            if (shown) { write_layer(out, {.name = name, .layer = of, .value = *shown}); }
        };
    layer("terrain", "terrain", value.terrain);
    layer("furniture", "furniture", value.furniture);
    member_if(out, "fields", value.fields);
    member_if(out, "reviving", value.reviving);
    member_if(out, "cargo", value.cargo);
    member_if(out, "roofed", value.roofed);
    write_layers(out, {.name = "traps", .layer = "trap", .values = value.traps});
    write_layers(out, {.name = "items", .layer = "item", .values = value.items});
    layer("vehicle", "vehicle_part", value.vehicle);
    member_if(out, "light", value.light);
    if (value.glow) {
        out.key("glow");
        out.object([&] {
            member(out, "color", value.glow->color);
            member(out, "strength", value.glow->strength);
        });
    }
    member_if(out, "below", value.below);
    if (value.memory) {
        out.key("memory");
        out.object([&] {
            layer("terrain", "terrain", value.memory->terrain);
            layer("overlay", "", value.memory->overlay);
        });
    }
}
/// The texts of the facts that cells share, each written out once. It keeps the facts it knows, so
/// that an address stands for one of them.
class facts_texts {
public:
    auto of(const shared_value<cell_facts>& facts) -> const std::string& {
        if (const auto known = texts_.find(&*facts); known != texts_.end()) {
            return known->second.text;
        }
        if (texts_.size() >= most) { texts_.clear(); }
        auto written = json_writer{};
        write_facts(written, *facts);
        return texts_.emplace(&*facts, entry{.kept = facts, .text = written.take()})
            .first->second.text;
    }

private:
    static constexpr auto most = std::size_t{4096};
    struct entry {
        shared_value<cell_facts> kept;
        std::string text;
    };
    std::unordered_map<const cell_facts*, entry> texts_;
};
/// The next event finds them written.
auto shared_texts() -> facts_texts& {
    static auto texts = facts_texts{};
    return texts;
}
auto write(json_writer& out, const cell& value) -> void {
    out.object([&] {
        member(out, "at", value.at);
        out.raw(shared_texts().of(value.facts));
    });
}
/// Whether cells of the same facts go out as one, with the further squares in `also`.
auto alike_cells = false;
/// The cells of an event. A step that shows much of the map names thousands of squares, which have
/// a hundred facts or so.
auto write_event_cells(json_writer& out, const std::vector<cell>& cells) -> void {
    if (!alike_cells) {
        write(out, cells);
        return;
    }
    const auto keys =
        cells | std::views::transform([](const auto& value) {
            return static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(&*value.facts));
        })
        | std::ranges::to<std::vector>();
    auto order = std::vector<std::uint32_t>(keys.size());
    exp_grid_group_equal(keys.data(), keys.size(), order.data());
    const auto alike = [&](const std::uint32_t one, const std::uint32_t other) {
        return keys[one] == keys[other] && cells[one].at.dim == cells[other].at.dim;
    };
    out.array([&] {
        for (const auto group : order | std::views::chunk_by(alike)) {
            const auto& first = cells[group.front()];
            out.object([&] {
                member(out, "at", first.at);
                if (group.size() > 1) {
                    out.key("also");
                    const auto squares =
                        group | std::views::drop(1) | std::views::transform([&](const auto index) {
                            const auto& at = cells[index].at;
                            return std::array<std::int32_t, 3>{at.x, at.y, at.z};
                        })
                        | std::ranges::to<std::vector>();
                    out.array([&] {
                        out.raw_of(squares.size() * exp_grid_square_text, [&](char* const text) {
                            return exp_grid_write_squares(
                                reinterpret_cast<const exp_grid_square*>(squares.data()),
                                squares.size(), text);
                        });
                    });
                }
                out.raw(shared_texts().of(first.facts));
            });
        }
    });
}
auto write(json_writer& out, const entity& value) -> void {
    out.object([&] {
        member(out, "id", value.id);
        member(out, "at", value.at);
        member(out, "known", known_name(value.known));
        member_if(out, "look", value.appearance);
        member_if(out, "name", value.name);
        member_if(out, "overlays", value.overlays);
        member_if(out, "traits", value.traits);
        member_if(out, "attitude", value.attitude);
        member_if(out, "aware", value.aware);
        if (value.health) {
            out.key("health");
            out.object([&] {
                member(out, "fifths", value.health->fifths);
                member(out, "color", value.health->color);
            });
        }
        member_if(out, "statuses", value.statuses);
        member_if(out, "sense", value.sense);
    });
}
auto write(json_writer& out, const gone_entity& value) -> void {
    out.object([&] {
        member(out, "id", value.id);
        member(out, "reason", value.reason);
    });
}
auto write(json_writer& out, const avatar_stat& value) -> void {
    out.object([&] {
        member(out, "id", value.id);
        member(out, "label", value.label);
        member(out, "value", value.value);
        member_if(out, "color", value.color);
        member_if(out, "short_label", value.short_label);
    });
}
auto write(json_writer& out, const item_amount& value) -> void {
    out.object([&] {
        member(out, "current", value.current);
        member(out, "max", value.max);
    });
}
auto write(json_writer& out, const item_category_facts& value) -> void {
    out.object([&] {
        member(out, "id", value.id);
        member(out, "name", value.name);
    });
}
auto write(json_writer& out, const contained_item& value) -> void {
    out.object([&] {
        member(out, "name", value.name);
        member(out, "look", value.appearance);
        member(out, "volume_ml", value.volume_ml);
        member(out, "weight_g", value.weight_g);
        member(out, "count", value.count);
        member(out, "volume_text", value.volume_text);
        member(out, "weight_text", value.weight_text);
    });
}
auto write(json_writer& out, const item_row_facts& value) -> void {
    out.object([&] {
        member(out, "volume_ml", value.volume_ml);
        member(out, "weight_g", value.weight_g);
        member(out, "count", value.count);
        member(out, "category", value.category);
        member(out, "slot", value.slot);
        member_if(out, "damage", value.damage);
        member_if(out, "charge", value.charge);
        member_if(out, "covers", value.covers);
        member_if(out, "storage_ml", value.storage_ml);
        member_if(out, "capacity_ml", value.capacity_ml);
        member_if(out, "contents", value.contents);
        member(out, "volume_text", value.volume_text);
        member(out, "weight_text", value.weight_text);
        member_if(out, "storage_text", value.storage_text);
        member_if(out, "capacity_text", value.capacity_text);
        member_if(out, "fill_text", value.fill_text);
    });
}
auto write(json_writer& out, const carry_load& value) -> void {
    out.object([&] {
        member(out, "volume_ml", value.volume_ml);
        member(out, "volume_capacity_ml", value.volume_capacity_ml);
        member(out, "weight_g", value.weight_g);
        member(out, "weight_capacity_g", value.weight_capacity_g);
        member(out, "volume_text", value.volume_text);
        member(out, "weight_text", value.weight_text);
    });
}
auto write(json_writer& out, const inventory_entry& value) -> void {
    out.object([&] {
        member(out, "look", value.appearance);
        member(out, "name", value.name);
        member(out, "label", value.label);
        member_if(out, "id", value.id);
        member_if(out, "count", value.count);
        member_if(out, "slot", value.slot);
        // A row too many for its frame goes without its facts.
        if (!value.facts.slot.empty()) { member(out, "item", value.facts); }
        member(out, "actions", value.actions);
        if (value.durability) {
            out.key("durability");
            out.object([&] {
                member(out, "symbol", value.durability->symbol);
                member(out, "color", value.durability->color);
            });
        }
    });
}
auto write(json_writer& out, const mode_value& value) -> void {
    out.object([&] {
        member(out, "id", value.id);
        member(out, "label", value.label);
        member(out, "value", value.value);
        out.key("values");
        out.array([&] {
            for (const auto& choice : value.values) {
                out.object([&] {
                    member(out, "id", choice.id);
                    member(out, "label", choice.label);
                });
            }
        });
    });
}
auto write(json_writer& out, const heading& value) -> void {
    out.object([&] {
        member(out, "id", value.id);
        member(out, "name", value.name);
    });
}
auto write(json_writer& out, const sidebar_value& value) -> void {
    out.object([&] {
        member(out, "side", value.side);
        member(out, "width", value.width);
        member(out, "canvas", value.canvas);
    });
}
auto write(json_writer& out, const activity_value& value) -> void {
    out.object([&] {
        member(out, "id", value.id);
        member(out, "name", value.name);
        member_if(out, "done", value.done);
    });
}
/// The most the rows of the inventory and of the ground take of a frame together, which leaves
/// room for the rest of it.
constexpr auto maximum_item_bytes = maximum_inline_bytes / 4 * 3;

struct item_rows {
    std::vector<inventory_entry> inventory;
    std::vector<inventory_entry> ground;
};

/// The rows of `value` that go on the wire when all of them would take more than `budget` bytes:
/// the last rows, those of the ground first, go without facts, and if that is not enough, rows go
/// from the same end. Nullopt when all of them fit.
auto fitted_rows(const avatar_value& value, const std::size_t budget) -> std::optional<item_rows> {
    const auto size_of = [](const inventory_entry& entry) {
        auto out = json_writer{};
        write(out, entry);
        return out.size() + 1;
    };
    auto total = std::size_t{0};
    for (const auto* rows : {&value.inventory, &value.ground}) {
        for (const auto& entry : *rows) { total += size_of(entry); }
    }
    if (total <= budget) { return std::nullopt; }
    auto result = item_rows{value.inventory, value.ground};
    for (auto* rows : {&result.ground, &result.inventory}) {
        for (auto& entry : *rows | std::views::reverse) {
            if (total <= budget) { return result; }
            total -= size_of(entry);
            entry.facts = {};
            total += size_of(entry);
        }
    }
    for (auto* rows : {&result.ground, &result.inventory}) {
        while (total > budget && !rows->empty()) {
            total -= size_of(rows->back());
            rows->pop_back();
        }
    }
    return result;
}

struct avatar_frame {
    /// The members the receiver keeps (`changes::avatar_kept`), which are not written.
    std::vector<std::string> kept = {};
    std::size_t item_bytes = maximum_item_bytes;
};

/// The avatar without the members `frame.kept` names.
auto write_avatar(json_writer& out, const avatar_value& value, const avatar_frame& frame = {})
    -> void {
    const auto& kept = frame.kept;
    const auto fitted = fitted_rows(value, frame.item_bytes);
    const auto changed = [&](const std::string_view name) {
        return !std::ranges::contains(kept, name);
    };
    out.object([&] {
        member(out, "id", value.id);
        member(out, "at", value.at);
        member(out, "name", value.name);
        if (changed("stats")) { member(out, "stats", value.stats); }
        if (changed("sidebar")) { member(out, "sidebar", value.sidebar); }
        if (changed("look")) { member_if(out, "look", value.appearance); }
        if (changed("overlays")) { member_if(out, "overlays", value.overlays); }
        if (changed("traits")) { member_if(out, "traits", value.traits); }
        if (changed("inventory")) {
            member_if(out, "inventory", fitted ? fitted->inventory : value.inventory);
        }
        if (changed("modes")) { member_if(out, "modes", value.modes); }
        if (changed("ground")) { member_if(out, "ground", fitted ? fitted->ground : value.ground); }
        member_if(out, "activity", value.activity);
        member(out, "load", value.load);
        member(out, "unsaved", value.unsaved);
        member_if(out, "keep", kept);
    });
}
auto write(json_writer& out, const sky_value& value) -> void {
    out.object([&] {
        member(out, "daylight", value.daylight);
        member(out, "precipitation", value.precipitation);
        member(out, "rain", value.rain);
        member(out, "dimming", value.dimming);
        member(out, "moon_phase", value.moon_phase);
        member_if(out, "sun", value.sun);
        member_if(out, "moon", value.moon);
    });
}
auto write(json_writer& out, const mod_tileset_file& value) -> void {
    out.object([&] {
        member(out, "path", value.path);
        member(out, "base", value.base);
        member(out, "index", value.index);
        member(out, "compatibility", value.compatibility);
    });
}
auto write(json_writer& out, const environment_value& value) -> void {
    out.object([&] {
        member(out, "turn", value.turn);
        member(out, "time", value.time);
        member(out, "weather", value.weather);
        member_if(out, "season", value.season);
        member(out, "sky", value.sky);
        member_if(out, "mod_tilesets", value.mod_tilesets);
    });
}
auto write(json_writer& out, const bounds& value) -> void {
    out.object([&] {
        member(out, "min", value.min);
        member(out, "max", value.max);
    });
}
auto write(json_writer& out, const tile_part& value) -> void { out.raw(to_wire(to_json(value))); }
auto write_target(
    json_writer& out, const game_client::interaction_target& target, const bubble_frame& frame)
    -> void {
    const auto place = [&](const std::string_view name, const auto& at) {
        member(out, name, absolute(at, frame));
    };
    const auto places = [&](const std::string_view name, const auto& squares) {
        out.key(name);
        out.array([&] {
            for (const auto& square : squares) { write(out, absolute(square, frame)); }
        });
    };
    out.object([&] {
        place("source", target.source);
        place("current", target.cursor);
        if (target.minimum_position) { place("minimum", *target.minimum_position); }
        if (target.maximum_position) { place("maximum", *target.maximum_position); }
        member(out, "range", target.range);
        member(out, "distance_metric", target.distance_metric);
        member(out, "distance",
               target.distance.value_or(game_client::target_distance(target, target.cursor)));
        member(out, "status", target.status);
        member_if(out, "status_text", target.status_text);
        out.key("candidates");
        out.array([&] {
            for (const auto& candidate : target.candidates) {
                out.object([&] {
                    member(out, "id", candidate.id);
                    member(out, "label", candidate.label);
                    member(out, "description", candidate.description);
                    member(out, "creature", candidate.creature);
                    place("position", candidate.position);
                });
            }
        });
        if (!target.trajectory.empty()) { places("trajectory", target.trajectory); }
        member_if(out, "parts", target.parts);
        if (!target.marks.empty()) {
            out.key("marks");
            out.array([&] {
                for (const auto& mark : target.marks) {
                    out.object([&] {
                        member(out, "role", mark.role);
                        if (mark.rect) {
                            out.key("rect");
                            out.object([&] {
                                place("min", mark.rect->min);
                                place("max", mark.rect->max);
                            });
                        } else {
                            places("squares", mark.squares);
                        }
                    });
                }
            });
        }
        if (frame.omt) { member(out, "unit", std::string_view("omt")); }
    });
}
auto write(json_writer& out, const game_client::interaction_overmap& om) -> void {
    // Overmap squares are absolute in every frame, even under a popup that has the bubble's.
    const auto frame = bubble_frame{.omt = true};
    const auto place = [&](const std::string_view name, const auto& at) {
        member(out, name, absolute(at, frame));
    };
    /// An array for each row of one value for each column, which `square` writes.
    const auto grid = [&](const std::string_view name, const auto& square) {
        out.key(name);
        out.array([&] {
            for (const auto y : std::views::iota(0, om.rows)) {
                out.array([&] {
                    for (const auto x : std::views::iota(0, om.cols)) {
                        const auto at = static_cast<std::size_t>(y * om.cols + x);
                        out.array([&] { square(at); });
                    }
                });
            }
        });
    };
    out.object([&] {
        place("origin", om.origin);
        place("player", om.player);
        member(out, "cols", om.cols);
        member(out, "rows", om.rows);
        grid("cells", [&](const std::size_t at) {
            out.value(om.glyphs[at]);
            out.value(om.foreground[at]);
            out.value(om.background[at]);
        });
        member(out, "legend", om.legend);
        member(out, "cursor_description", om.cursor_description);
        out.key("notes");
        out.array([&] {
            for (const auto& note : om.notes) {
                out.object([&] {
                    place("pos", note.position);
                    member(out, "text", note.text);
                });
            }
        });
        out.key("path");
        out.array([&] {
            for (const auto& step : om.path) { write(out, absolute(step, frame)); }
        });
        member_if(out, "cursor_here", om.cursor_here);
        member_if(out, "cursor_note", om.cursor_note);
        member_if(out, "route_text", om.route_text);
        member_if(out, "notes_title", om.notes_title);
        if (!om.labels.empty()) {
            out.key("labels");
            out.array([&] {
                for (const auto& label : om.labels) {
                    out.object([&] {
                        place("pos", label.position);
                        member(out, "text", label.text);
                        member(out, "foreground", label.foreground);
                        member(out, "background", label.background);
                    });
                }
            });
        }
        if (om.mission_target) { place("mission_target", *om.mission_target); }
        if (!om.tiles.empty()) {
            out.key("tiles");
            out.object([&] {
                grid("cells", [&](const std::size_t at) {
                    const auto& tile = om.tiles[at];
                    out.value(tile.id);
                    out.value(tile.rotation);
                    out.value(tile.subtile);
                });
                member(out, "looks_like", om.looks_like);
            });
        }
    });
}
auto write_canvas(json_writer& out, const game_client::interaction_canvas& canvas) -> void {
    member(out, "cols", canvas.cols);
    out.key("rows");
    out.array([&] {
        for (const auto& row : canvas.rows) {
            out.array([&] {
                for (const auto& run : row) {
                    out.array([&] {
                        out.value(run.text);
                        out.value(run.foreground);
                        out.value(run.background);
                    });
                }
            });
        }
    });
}
auto write(json_writer& out, const game_client::interaction_canvas& canvas) -> void {
    out.object([&] { write_canvas(out, canvas); });
}
auto write(json_writer& out, const readiness& value) -> void {
    out.object([&] {
        member(out, "phase", value.phase);
        member(out, "game_ready", value.game_ready);
        member(out, "accepts_interaction_commands", value.accepts_interaction_commands);
        member(out, "accepts_registered_actions", value.accepts_registered_actions);
    });
}
auto write(json_writer& out, const action& value) -> void {
    out.object([&] {
        member(out, "id", value.id);
        member(out, "name", value.name);
        member(out, "keys", value.keys);
    });
}
auto write(json_writer& out, const arg_shape& shape) -> void {
    const auto of_component = [&](const std::string_view name, const auto& part) {
        out.key(name);
        out.object([&] { member(out, "component_id", part.component_id); });
    };
    out.object([&] {
        if (shape.row) { of_component("row", *shape.row); }
        if (shape.count) {
            out.key("count");
            out.object([&] {
                member_if(out, "min", shape.count->min);
                member_if(out, "max", shape.count->max);
                member_if(out, "default", shape.count->initial);
            });
        }
        if (shape.text) {
            out.key("text");
            out.object([&] {
                member_if(out, "field_id", shape.text->field_id);
                member_if(out, "default", shape.text->initial);
            });
        }
        if (shape.pos) {
            out.key("pos");
            out.object([&] {
                member(out, "unit", shape.pos->unit);
                member_if(out, "component_id", shape.pos->component_id);
            });
        }
        if (shape.pane) { of_component("pane", *shape.pane); }
    });
}
auto write(json_writer& out, const affordance& value) -> void {
    const auto& args = value.args;
    out.object([&] {
        member(out, "id", value.id);
        member(out, "label", value.label);
        member(out, "keys", value.keys);
        member(out, "enabled", value.enabled);
        member_if(out, "description", value.description);
        member_if(out, "denial", value.denial);
        member_if(out, "role", value.role);
        if (args.row || args.count || args.text || args.pos || args.pane) {
            member(out, "args", args);
        }
        member(out, "expect", scope_name(scope_of(value)));
        member_if(out, "holdable", value.holdable);
        member_if(out, "group", value.group);
    });
}
auto write(json_writer& out, const game_client::interaction_column& value) -> void {
    out.object([&] {
        member(out, "key", value.key);
        member(out, "label", value.label);
        member(out, "value", value.value);
        member_if(out, "color", value.color);
    });
}
auto write(json_writer& out, const game_client::interaction_mark& value) -> void {
    out.object([&] {
        member(out, "glyph", value.glyph);
        member_if(out, "color", value.color);
    });
}
/// A row of a `list`.
auto write(json_writer& out, const row& value) -> void {
    out.object([&] {
        member(out, "id", value.id);
        member(out, "label", value.label);
        member(out, "description", value.description);
        member(out, "denial", value.denial);
        member_if(out, "hotkey", value.hotkey);
        member(out, "enabled", value.enabled);
        member(out, "selectable", value.selectable);
        member(out, "selected", value.selected);
        member(out, "columns", value.columns);
        member_if(out, "favorite", value.favorite);
        member_if(out, "color", value.color);
        member_if(out, "key_color", value.key_color);
        member_if(out, "markup", value.markup);
        member_if(out, "parent_id", value.parent_id);
        member_if(out, "nest_color", value.nest_color);
        member_if(out, "mark", value.mark);
        member_if(out, "selected_count", value.selected_count);
        member_if(out, "minimum_count", value.minimum_count);
        // Counts are in the row's native units, up to what it holds.
        member_if(out, "max", value.max);
        member_if(out, "header", value.header);
        member_if(out, "toggled", value.toggled);
        member_if(out, "look", value.look);
        member_if(out, "item", value.item);
        member_if(out, "affordance", value.affordance);
    });
}
/// The rows that go on the wire: a prefix of `rows` of at most `maximum_rows` and
/// `maximum_list_bytes`, whose first row always goes; all of them when `out` takes lists whole.
auto write_rows(json_writer& out, const std::vector<row>& rows) -> void {
    out.array([&] {
        const auto start = out.size();
        const auto most = out.whole_lists ? rows.size() : maximum_rows;
        for (const auto& entry : rows | std::views::take(most)) {
            const auto before = out.size();
            write(out, entry);
            // Each row counts with one comma, which the first does not have.
            if (!out.whole_lists && before != start
                && out.size() - start + 1 > maximum_list_bytes) {
                out.rewind(before);
                break;
            }
        }
    });
}
auto write(json_writer& out, const list_column& value) -> void {
    out.object([&] {
        member(out, "key", value.key);
        member(out, "label", value.label);
    });
}
/// The members of a component that its kind has.
auto write_body(json_writer& out, const list_body& body, const bubble_frame& /*frame*/) -> void {
    member(out, "columns", body.columns);
    out.key("rows");
    write_rows(out, body.rows);
    member(out, "total", body.total);
    if (body.offset != 0) { member(out, "offset", body.offset); }
    member(out, "selection", body.selection);
    member_if(out, "activate", body.activate);
    member_if(out, "filterable", body.filterable);
    member_if(out, "filter", body.filter);
    member_if(out, "empty", body.empty);
    if (body.rows_shown != 0) { member(out, "rows_shown", body.rows_shown); }
}
auto write(json_writer& out, const tab_entry& value) -> void {
    out.object([&] {
        member(out, "id", value.id);
        member(out, "label", value.label);
        member(out, "selected", value.selected);
        member(out, "enabled", value.enabled);
        member_if(out, "denial", value.denial);
        member_if(out, "unread", value.unread);
        member_if(out, "hotkey", value.hotkey);
    });
}
auto write_body(json_writer& out, const tabs_body& body, const bubble_frame& /*frame*/) -> void {
    member(out, "tabs", body.tabs);
    member_if(out, "select", body.select);
}
auto write_body(json_writer& out, const split_body& body, const bubble_frame& /*frame*/) -> void {
    member(out, "relation", body.relation);
    member_if(out, "active", body.active);
}
auto write(json_writer& out, const panel_stat& value) -> void {
    out.object([&] {
        member(out, "key", value.key);
        member(out, "label", value.label);
        member(out, "value", value.value);
        member_if(out, "max", value.max);
        member_if(out, "unit", value.unit);
        member_if(out, "tone", value.tone);
    });
}
auto write_body(json_writer& out, const panel_body& body, const bubble_frame& /*frame*/) -> void {
    member(out, "title", body.title);
    member_if(out, "subtitle", body.subtitle);
    member_if(out, "stats", body.stats);
    member_if(out, "filter", body.filter);
}
auto write(json_writer& out, const form_option& value) -> void {
    out.object([&] {
        member(out, "id", value.id);
        member(out, "label", value.label);
    });
}
auto write(json_writer& out, const form_field& value) -> void {
    // A whole-number field's bounds are whole numbers.
    const auto bound = [&](const std::string_view name, const std::optional<double>& limit) {
        if (!limit) { return; }
        if (value.type == "integer") {
            member(out, name, std::llround(*limit));
        } else {
            member(out, name, *limit);
        }
    };
    out.object([&] {
        member(out, "id", value.id);
        member(out, "label", value.label);
        member_if(out, "description", value.description);
        member(out, "value", value.value);
        member(out, "type", value.type);
        if (value.max_length != -1) { member(out, "max_length", value.max_length); }
        member_if(out, "printable", value.printable);
        member_if(out, "multiline", value.multiline);
        member_if(out, "required", value.required);
        member_if(out, "cursor", value.cursor);
        member_if(out, "options", value.options);
        bound("min", value.min);
        bound("max", value.max);
    });
}
auto write_body(json_writer& out, const form_body& body, const bubble_frame& /*frame*/) -> void {
    member(out, "fields", body.fields);
    member_if(out, "submit", body.submit);
}
auto write_body(json_writer& out, const text_body& body, const bubble_frame& /*frame*/) -> void {
    member(out, "markup", body.markup);
    member_if(out, "tone", body.tone);
    member_if(out, "role", body.role);
}
auto write_point(json_writer& out, const grid_point& value) -> void {
    member(out, "x", value.x);
    member(out, "y", value.y);
}
auto write(json_writer& out, const grid_point& value) -> void {
    out.object([&] { write_point(out, value); });
}
auto write(json_writer& out, const grid_region& value) -> void {
    out.object([&] {
        member(out, "id", value.id);
        member(out, "from", value.from);
        member(out, "to", value.to);
        member_if(out, "label", value.label);
        member_if(out, "selected", value.selected);
    });
}
auto write(json_writer& out, const grid_span& value) -> void {
    out.object([&] {
        member(out, "shape", value.shape);
        member(out, "size", value.size);
        member(out, "from", value.from);
        member(out, "to", value.to);
        member(out, "looks", value.looks);
        member_if(out, "mirror_x", value.mirror_x);
        member_if(out, "mirror_y", value.mirror_y);
        member_if(out, "fill", value.fill);
    });
}
/// A grid's squares of one style, east from `at`.
struct style_run {
    grid_point at;
    std::size_t style = 0;
    int squares = 1;
};
auto write_body(json_writer& out, const grid_body& body, const bubble_frame& /*frame*/) -> void {
    member(out, "cols", body.cols);
    member(out, "rows", body.rows);
    member_if(out, "cursor", body.cursor);
    // Each reason once, as the cells name it by its index: a canvas full of empty squares
    // refuses most of them for the same reason.
    auto refusals = std::vector<std::string>{};
    const auto write_look_of = [&](json_writer& to, const grid_cell& cell) {
        member_if(to, "glyph", cell.glyph);
        member_if(to, "label", cell.label);
        member_if(to, "color", cell.color);
        member_if(to, "affordance", cell.affordance);
        member(to, "enabled", cell.enabled);
        member_if(to, "denial", cell.denial);
        member_if(to, "selected", cell.selected);
        member_if(to, "looks", cell.looks);
        member_if(to, "faded", cell.faded);
        if (!cell.refused.empty()) {
            const auto found = std::ranges::find(refusals, cell.refused);
            member(to, "refused", std::distance(refusals.begin(), found));
            if (found == refusals.end()) { refusals.push_back(cell.refused); }
        }
    };
    if (!body.blank) {
        out.key("cells");
        out.array([&] {
            for (const auto& cell : body.cells) {
                out.object([&] {
                    write_point(out, cell.at);
                    member_if(out, "id", cell.id);
                    write_look_of(out, cell);
                });
            }
        });
    } else {
        // A grid of squares named by place sends each look once, as a style, the blank one
        // first and the others as they first show from the north-west, and each row's squares
        // of one style as a run east; the squares that show the blank cell are left to it.
        auto styles = json_writer{};
        // Each style's index by its text, so a canvas of many looks stays quick.
        auto indexes = std::unordered_map<std::string, std::size_t>{};
        const auto style_of = [&](const grid_cell& cell) {
            auto look = json_writer{};
            look.object([&] { write_look_of(look, cell); });
            const auto [found, added] = indexes.try_emplace(look.take(), indexes.size());
            if (added) { styles.raw(found->first); }
            return found->second;
        };
        member(out, "blank", style_of(*body.blank));
        auto shown =
            body.cells
            | std::views::filter([&](const grid_cell& entry) { return !blank_square(body, entry); })
            | std::views::transform([](const grid_cell& entry) { return &entry; })
            | std::ranges::to<std::vector>();
        std::ranges::sort(shown, [](const grid_cell* a, const grid_cell* b) {
            return std::tie(a->at.y, a->at.x) < std::tie(b->at.y, b->at.x);
        });
        auto runs = std::vector<style_run>{};
        for (const auto* const cell : shown) {
            const auto style = style_of(*cell);
            if (!runs.empty()) {
                auto& last = runs.back();
                if (last.at.y == cell->at.y && last.style == style
                    && last.at.x + last.squares == cell->at.x) {
                    ++last.squares;
                    continue;
                }
            }
            runs.push_back({.at = cell->at, .style = style});
        }
        out.key("styles");
        out.array([&] { out.raw(styles.text()); });
        out.key("cells");
        out.array([&] {
            for (const auto& run : runs) {
                out.object([&] {
                    write_point(out, run.at);
                    member(out, "style", run.style);
                    if (run.squares != 1) { member(out, "n", run.squares); }
                });
            }
        });
    }
    member_if(out, "refusals", refusals);
    member_if(out, "looks", body.looks);
    member_if(out, "role", body.role);
    member_if(out, "drag", body.drag);
    member_if(out, "drag_begin", body.drag_begin);
    member_if(out, "drag_end", body.drag_end);
    if (body.block.x > 0 && body.block.y > 0) { member(out, "block", body.block); }
    member_if(out, "regions", body.regions);
    member_if(out, "region_drag", body.region_drag);
    member_if(out, "secondary", body.secondary);
    member_if(out, "secondary_drag", body.secondary_drag);
    member_if(out, "stamp", body.stamp);
    member_if(out, "span", body.span);
}
auto write(json_writer& out, const item_list& value) -> void {
    out.object([&] {
        member(out, "id", value.id);
        member(out, "label", value.label);
        member(out, "verb", value.verb);
    });
}
auto write(json_writer& out, const waypoint_leg& value) -> void {
    out.object([&] {
        member(out, "to", value.to);
        member(out, "label", value.label);
    });
}
auto write(json_writer& out, const waypoint_plan& value) -> void {
    out.object([&] {
        member(out, "actor", value.actor);
        member(out, "from", value.from);
        member(out, "legs", value.legs);
        member(out, "color_hint", value.color_hint);
        out.key("opacity");
        out.value(value.opacity);
    });
}
auto write_body(json_writer& out, const map_body& body, const bubble_frame& frame) -> void {
    member(out, "mode", body.mode);
    if (body.target) {
        out.key("target");
        write_target(out, *body.target,
                     body.target->coordinate_space == "omt" ? bubble_frame{.omt = true} : frame);
    }
    member_if(out, "overmap", body.overmap);
    member_if(out, "item_lists", body.item_lists);
    member_if(out, "waypoints", body.waypoints);
}
auto write_body(
    json_writer& out, const game_client::interaction_canvas& body, const bubble_frame& /*frame*/)
    -> void {
    write_canvas(out, body);
}
/// Kind-specific members come after the common ones, the children last.
auto write_component(json_writer& out, const component& value, const bubble_frame& frame) -> void {
    const auto kind = component_kind(value);
    out.object([&] {
        member(out, "id", value.id);
        member(out, "kind", kind);
        member_if(out, "label", value.label);
        member_if(out, "affordances", value.affordances);
        member_if(out, "slot", value.slot);
        member_if(out, "collapsed", value.collapsed);
        std::visit([&](const auto& body) { write_body(out, body, frame); }, value.body);
        if (kind == "split") {
            out.key("children");
            out.array([&] {
                for (const auto& child : value.children) { write_component(out, child, frame); }
            });
        } else if (!value.children.empty()) {
            out.key("child");
            write_component(out, value.children.front(), frame);
        }
    });
}
auto write(json_writer& out, const shortcut& value) -> void {
    out.object([&] {
        member(out, "affordance_id", value.affordance_id);
        member(out, "label", value.label);
        member(out, "keys", value.keys);
        member(out, "icon", value.icon);
        member(out, "enabled", value.enabled);
        member_if(out, "glyph", value.glyph);
    });
}
auto write_screen(json_writer& out, const screen_view& view, const bubble_frame& frame) -> void {
    out.object([&] {
        member(out, "screen_id", view.screen_id);
        member(out, "role", view.role);
        member_if(out, "kind", view.kind);
        member_if(out, "title", view.title);
        out.key("root");
        if (view.root) {
            write_component(out, *view.root, frame);
        } else {
            out.value(nullptr);
        }
        member(out, "affordances", view.affordances);
        if (!view.focus_component.empty() || !view.focus_row.empty()) {
            // A grid that names its squares by place names the focused cell so too.
            const auto* const grid =
                view.focus_component.empty()
                    ? nullptr
                    : body_in<grid_body>(view, view.focus_component);
            const auto* const cell = grid && grid->blank ? cell_of(*grid, view.focus_row) : nullptr;
            out.key("focus");
            out.object([&] {
                member_if(out, "component_id", view.focus_component);
                if (!view.focus_row.empty()) {
                    member(out, "row_id", cell ? square_id(cell->at) : view.focus_row);
                }
            });
        }
        if (view.refresh_ms > 0) { member(out, "refresh_ms", view.refresh_ms); }
        member_if(out, "dock", view.dock);
        member_if(out, "shortcuts", view.shortcuts);
        member_if(out, "context", view.context);
    });
}
struct boundary_options {
    /// The receiver keeps the actions it has (`changes::actions_unchanged`).
    bool actions_unchanged = false;
};
auto write_screens(json_writer& out, const boundary_state& state) -> void {
    if (state.written && state.written->of == state.stack) {
        out.raw(state.written->text);
        return;
    }
    // What was captured with the boundary; a state that was not captured reads the live screens.
    const auto live = state.stack ? std::vector<screen_view>{} : interaction_stack(state);
    out.array([&] {
        for (const auto& screen : state.stack ? *state.stack : live) {
            write_screen(out, screen, state.frame);
        }
    });
}
/// The boundary with the `stack` of its screens.
auto write_boundary(
    json_writer& out, const boundary_state& state, const boundary_options& options = {}) -> void {
    out.object([&] {
        member(out, "boundary_id", state.id);
        member(out, "readiness", state.ready);
        if (!options.actions_unchanged) { member(out, "actions", state.actions); }
        out.key("stack");
        write_screens(out, state);
    });
}
auto write(json_writer& out, const changes& delta) -> void {
    out.object([&] {
        member_if(out, "coverage", delta.coverage);
        member_if(out, "view", delta.view);
        if (!delta.cells.empty()) {
            out.key("cells");
            write_event_cells(out, delta.cells);
        }
        member_if(out, "forgotten", delta.forgotten);
        member_if(out, "entities", delta.entities);
        member_if(out, "gone", delta.gone);
        if (delta.avatar) {
            out.key("avatar");
            write_avatar(out, *delta.avatar, {.kept = delta.avatar_kept});
        }
        member_if(out, "environment", delta.environment);
        if (delta.route) {
            member(out, "route", *delta.route);
            if (!delta.route->empty()) { member(out, "route_text", route_text(*delta.route)); }
        }
        if (delta.interaction) {
            out.key("interaction");
            write_boundary(out, *delta.interaction, {.actions_unchanged = delta.actions_unchanged});
        }
    });
}
auto write(json_writer& out, const message_value& line) -> void {
    out.object([&] {
        member(out, "id", std::to_string(line.id));
        member(out, "text", line.text);
        member(out, "kind", line.kind);
        member(out, "color", line.color);
        member(out, "count", line.count);
        member(out, "turn", std::to_string(line.turn));
        member(out, "label", line.label);
    });
}
auto write(json_writer& out, const text_segment& value) -> void {
    out.object([&] {
        member(out, "text", value.text);
        member(out, "color", value.color);
    });
}
/// The members of the `data` of an event of `type` that the presentation `fact` gives.
auto write_fact(json_writer& out, const std::string& type, const presentation_value& fact) -> void {
    if (type == "projectile.moved") {
        member(out, "projectile", fact.id);
        member(out, "path", fact.cells);
        member_if(out, "from", fact.origin);
        member_if(out, "look", fact.appearance);
    } else if (type == "explosion.started") {
        member(out, "explosion", fact.id);
        member_if(out, "at", fact.at);
        member_if(out, "radius", fact.radius);
        member_if(out, "color", fact.color);
        member_if(out, "tile", fact.tile);
    } else if (type == "explosion.blast" || type == "explosion.shrapnel") {
        member(out, "explosion", fact.id);
        member(out, "cells", fact.cells);
        member_if(out, "colors", fact.colors);
    } else if (type == "explosion.ended") {
        member(out, "explosion", fact.id);
    } else if (type == "item.activated") {
        member(out, "at", *fact.at);
        member(out, "look", *fact.appearance);
        member_if(out, "turns", fact.turns);
    } else if (type == "item.thrown") {
        member(out, "projectile", fact.id);
        member(out, "look", *fact.appearance);
        member(out, "by", fact.entity);
        member(out, "from", *fact.origin);
        member(out, "to", *fact.target);
    } else if (type == "item.landed") {
        member(out, "at", *fact.at);
        member(out, "look", *fact.appearance);
        member_if(out, "projectile", fact.id);
    } else if (type == "entity.moved") {
        member(out, "id", fact.entity);
        member(out, "to", *fact.at);
        member(out, "mode", fact.kind);
        member_if(out, "from", fact.origin);
    } else if (type == "entity.gone") {
        member(out, "id", fact.entity);
        member(out, "reason", fact.kind);
    } else if (type == "sound.heard") {
        member(out, "text", fact.text);
        member(out, "volume", *fact.amount);
        member(out, "logged", fact.logged);
        member_if(out, "distance", fact.distance);
        member_if(out, "direction", fact.from);
        member_if(out, "marker", fact.at);
    } else if (type == "projectile.hit") {
        member(out, "projectile", fact.id);
        member(out, "at", *fact.at);
        member_if(out, "entity", fact.entity);
    } else if (type == "entity.damaged") {
        member(out, "id", fact.entity);
        member(out, "amount", *fact.amount);
        member_if(out, "part", fact.part);
    } else if (type == "terrain.changed" || type == "furniture.changed") {
        member(out, "at", *fact.at);
        member(out, "from", *fact.previous);
        member(out, "to", *fact.appearance);
    } else if (type == "field.changed") {
        member(out, "at", *fact.at);
        member(out, "field", fact.field);
        member(out, "intensity", *fact.amount);
    } else if (type == "combat_text.shown") {
        member(out, "at", *fact.at);
        member(out, "segments", fact.segments);
        if (fact.scroll) {
            member(out, "scroll", grid_point{.x = fact.scroll->x, .y = fact.scroll->y});
        }
        member_if(out, "kind", fact.kind);
    } else if (type == "sound.played") {
        member(out, "id", fact.sound->id);
        member(out, "variant", fact.sound->variant);
        member(out, "volume", fact.sound->volume);
        member(out, "stacks", fact.sound->stacks);
        member_if(out, "angle", fact.sound->angle);
        member_if(out, "wait_ms", fact.sound->wait_ms);
    } else if (type == "sound.channel") {
        member(out, "channel", fact.sound->channel);
        member(out, "fade_ms", fact.sound->fade_ms);
        if (!fact.sound->id.empty()) {
            member(out, "id", fact.sound->id);
            member(out, "variant", fact.sound->variant);
            member(out, "volume", fact.sound->volume);
            member(out, "loops", fact.sound->loops);
            member_if(out, "angle", fact.sound->angle);
            member_if(out, "gain", fact.sound->gain);
        }
    } else if (type == "music.changed" && !fact.sound->playlist.empty()) {
        member(out, "playlist", fact.sound->playlist);
        member(out, "volume", fact.sound->volume);
    }
    member_if(out, "group", fact.group);
}
auto write(json_writer& out, const event_value& value) -> void {
    out.object([&] {
        member(out, "sequence", std::to_string(value.sequence));
        member(out, "revision", std::to_string(value.revision));
        member(out, "type", value.type);
        if (value.cause) { member(out, "cause", std::to_string(*value.cause)); }
        member_if(out, "command", value.command);
        member(out, "changes", value.delta);
        if (value.presentation) {
            out.key("data");
            out.object([&] { write_fact(out, value.type, *value.presentation); });
            if (value.presentation->duration_ms != 0) {
                out.key("display");
                out.object([&] { member(out, "duration_ms", value.presentation->duration_ms); });
            }
        } else {
            member_if(out, "data", value.message);
        }
    });
}
/// The text of the object whose members `fill` writes.
template <typename Fill> auto object_text(const Fill& fill) -> std::string {
    auto out = json_writer{};
    out.object([&] { fill(out); });
    return out.take();
}
} // namespace

auto to_wire(const nlohmann::ordered_json& value) -> std::string {
    return value.dump(-1, ' ', false, nlohmann::ordered_json::error_handler_t::replace);
}
auto serialize_clock(const clock_point& at) -> std::string {
    auto out = json_writer{};
    write(out, at);
    return out.take();
}
auto serialize_boundary(const boundary_state& state) -> std::string {
    auto out = json_writer{};
    write_boundary(out, state);
    return out.take();
}
auto serialize_screens(const boundary_state& state) -> std::string {
    auto out = json_writer{};
    write_screens(out, state);
    return out.take();
}
// A panel shows no map, so it needs no frame of one.
auto serialize_screen_view(const screen_view& view) -> std::string {
    auto out = json_writer{};
    out.whole_lists = true;
    write_screen(out, view, bubble_frame{});
    return out.take();
}
auto serialize_overmap(const game_client::interaction_overmap& squares) -> std::string {
    auto out = json_writer{};
    write(out, squares);
    return out.take();
}
auto serialize_rows(const rows_page& page) -> std::string {
    return object_text([&](json_writer& out) {
        member(out, "boundary_id", page.boundary_id);
        member(out, "component_id", page.component_id);
        member(out, "total", page.total);
        out.key("rows");
        write_rows(out, page.rows);
    });
}
auto serialize_command_result(const command_result& value) -> std::string {
    return object_text([&](json_writer& out) {
        member(out, "epoch", value.epoch);
        member(out, "command_id", value.command_id);
        member(out, "stage", stage_name(value.stage));
        member(out, "stage_text", stage_text(value.stage));
        if (value.failure) {
            member(out, "error", error_name(*value.failure));
            member(out, "error_text",
                   value.message.empty() ? error_text(*value.failure) : value.message);
        }
        member_if(out, "at", value.at);
    });
}
auto set_alike_cells(const bool joined) -> void { alike_cells = joined; }
auto least_bytes(const std::vector<cell>& cells) -> std::size_t {
    if (alike_cells) { return cells.size() * std::string_view("[0,0,0],").size(); }
    constexpr auto around = std::string_view(R"({"at":{"dim":"","x":0,"y":0,"z":0},},)").size();
    return std::ranges::
        fold_left(cells, std::size_t{0}, [](const std::size_t sum, const cell& value) {
            return sum + around + shared_texts().of(value.facts).size();
        });
}
auto serialize_cells(const cells_page& page) -> std::string {
    return object_text([&](json_writer& out) {
        member(out, "at", page.at);
        member(out, "cells", page.cells);
        member(out, "forgotten", page.forgotten);
    });
}
auto serialize_event(json_writer& out, const event_value& value) -> void { write(out, value); }
auto serialize_event(const event_value& value) -> std::string {
    auto out = json_writer{};
    write(out, value);
    return out.take();
}
/// A boundary without a captured stack shows the screens open now.
auto reads_open_screens(const public_event& event) -> bool {
    const auto& interaction = event.value().delta.interaction;
    return interaction && !interaction->stack;
}
auto written_batch(const public_event& event) -> std::string_view {
    return reads_open_screens(event) ? std::string_view{} : event.wire();
}
auto serialize_events(const event_batch& batch) -> std::string {
    // A sealed event goes in as the stream serialized it; one that no stream sealed, or that shows
    // the screens open now, is serialized now.
    return object_text([&](json_writer& out) {
        member(out, "epoch", batch.epoch);
        out.key("events");
        out.array([&] {
            for (const auto& event : batch.events) {
                if (const auto sealed = event.element();
                    !sealed.empty() && !reads_open_screens(event)) {
                    out.raw(sealed);
                } else {
                    write(out, event.value());
                }
            }
        });
    });
}
auto serialize_snapshot(const snapshot& value) -> std::expected<snapshot_wire, error> {
    const auto& world = value.value.world;
    // Room for the part envelope: epoch, clock, index and flags.
    const auto budget = maximum_inline_bytes - 1024 - 2 * value.at.epoch.size();
    /// The cells of one part, with commas between them.
    struct group {
        std::string cells = {};
        std::size_t count = 0;
        std::size_t bytes = 0;
    };
    auto groups = std::vector<group>{};
    for (const auto& entry : world.cells) {
        auto cell = json_writer{};
        write(cell, entry.second);
        const auto size = cell.size() + 1;
        if (size > budget) { return std::unexpected(error::resource_limit); }
        if (groups.empty() || groups.back().bytes + size > budget
            || groups.back().count == cells_per_part) {
            groups.emplace_back();
        }
        auto& part = groups.back();
        if (part.count > 0) { part.cells += ','; }
        part.cells += cell.text();
        ++part.count;
        part.bytes += size;
    }
    auto result = snapshot_wire{};
    for (const auto index : std::views::iota(std::size_t{0}, groups.size())) {
        result.parts.push_back(object_text([&](json_writer& out) {
            member(out, "epoch", value.at.epoch);
            member(out, "at", value.at);
            member(out, "index", index);
            member(out, "last", index + 1 == groups.size());
            out.key("cells");
            out.array([&] { out.raw(groups[index].cells); });
        }));
    }
    const auto header = [&](const std::size_t item_bytes) {
        return object_text([&](json_writer& out) {
            member(out, "at", value.at);
            member_if(out, "coverage", world.coverage);
            member_if(out, "view", world.view);
            out.key("interaction");
            write_boundary(out, value.value.interaction);
            if (world.avatar) {
                out.key("avatar");
                write_avatar(out, *world.avatar, {.item_bytes = item_bytes});
            }
            member_if(out, "environment", world.environment);
            if (!world.route.empty()) {
                member(out, "route", world.route);
                member(out, "route_text", route_text(world.route));
            }
            out.key("entities");
            out.array([&] {
                for (const auto& entry : world.entities) { write(out, entry.second); }
            });
            member_if(out, "messages", value.log);
            member(out, "parts", result.parts.size());
        });
    };
    result.header = header(maximum_item_bytes);
    // What else the header holds may leave the rows less than their share.
    if (const auto size = result.header.size(); size > maximum_inline_bytes) {
        const auto excess = size - maximum_inline_bytes;
        result.header = header(excess < maximum_item_bytes ? maximum_item_bytes - excess : 0);
    }
    if (result.header.size() > maximum_inline_bytes) {
        return std::unexpected(error::resource_limit);
    }
    return result;
}
auto serialize_loading(const std::string& epoch, const game_client::loading_progress& progress)
    -> std::string {
    return object_text([&](json_writer& out) {
        member(out, "epoch", epoch);
        if (progress.done) {
            member(out, "done", true);
            return;
        }
        member(out, "title", progress.title);
        member(out, "entries", progress.entries);
        member(out, "index", progress.index);
        if (progress.image) {
            out.key("image");
            out.object([&] {
                member(out, "path", progress.image->path);
                member_if(out, "author", progress.image->author);
            });
        }
    });
}
auto serialize_resync(
    const std::string& epoch, const std::string_view reason, const counter lost_after)
    -> std::string {
    return object_text([&](json_writer& out) {
        member(out, "epoch", epoch);
        member(out, "reason", reason);
        member(out, "lost_after", std::to_string(lost_after));
    });
}
} // namespace engine_client

auto engine_client::look_tint_layer::empty() const -> bool {
    return color.empty() && blend_mode.empty() && !contrast && !saturation && !brightness;
}
