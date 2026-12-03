#include "engine_client/overmap_screen.h"

#include "activity_actor_definitions.h"
#include "all_enum_values.h"
#include "avatar.h"
#include "cached_options.h"
#include "calendar.h"
#include "cata_utility.h"
#include "catacharset.h"
#include "clzones.h"
#include "color.h"
#include "coordinates.h"
#include "cursesdef.h"
#include "distribution_grid.h"
#include "engine_client/engine_client_component.h"
#include "engine_client/engine_client_contract.h"
#include "engine_client/map_perception.h"
#include "engine_client/protocol_engine.h"
#include "enums.h"
#include "game.h"
#include "game_client/client_interaction.h"
#include "game_constants.h"
#include "hash_utils.h"
#include "input.h"
#include "int_id.h"
#include "line.h"
#include "map/map.h"
#include "map/mapbuffer.h"
#include "map_iterator.h"
#include "math/presentation_rng.h"
#include "mission.h"
#include "mongroup.h"
#include "npc.h"
#include "options.h"
#include "output.h"
#include "overmap/note_label_utils.h"
#include "overmap/omdata.h"
#include "overmap/overmap.h"
#include "overmap/overmap_label.h"
#include "overmap/overmap_label_note.h"
#include "overmap/overmap_special.h"
#include "overmap/overmap_types.h"
#include "overmap/overmap_ui.h"
#include "overmap/overmapbuffer.h"
#include "player_activity.h"
#include "regional_settings.h"
#include "string_formatter.h"
#include "string_id.h"
#include "string_utils.h"
#include "translations.h"
#include "type_id.h"
#include "ui.h"
#include "uistate.h"
#include "units.h"
#include "vehicle/vehicle.h"
#include "vehicle/vehicle_part.h"
#include "vehicle/vpart_position.h"
#include "weather/weather.h"
#include "weather/weather_gen.h"
#include "world_type.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <list>
#include <map>
#include <memory>
#include <optional>
#include <ranges>
#include <set>
#include <string>
#include <tuple>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace ec = engine_client;

namespace {
const auto GROUP_FOREST = mongroup_id("GROUP_FOREST");
const auto GROUP_NEMESIS = mongroup_id("GROUP_NEMESIS");
const auto trait_DEBUG_NIGHTVISION = trait_id("DEBUG_NIGHTVISION");
} // namespace

namespace overmap_ui {

auto omt_tile_at(const tripoint_abs_omt& omp) -> omt_tile {
    auto oter_at = [](const tripoint_abs_omt& p) {
        const auto& cur_ter = ACTIVE_OVERMAP_BUFFER.ter(p);

        if (!uistate.overmap_show_forest_trails
            && is_ot_match("forest_trail", cur_ter, ot_match_type::type)) {
            return oter_id("forest");
        }

        return cur_ter;
    };

    const auto& ot = *oter_at(omp);
    const auto& ot_type = *ot.get_type_id();
    auto result = omt_tile{.id = ot.get_type_id().str()};
    if (ot_type.has_connections()) {
        // Connected terrain: the tile depends on which of the four neighbours it connects to.
        const oter_type_id neighborhood[4] =
            {oter_at(omp + point_south)->get_type_id(), oter_at(omp + point_east)->get_type_id(),
             oter_at(omp + point_west)->get_type_id(), oter_at(omp + point_north)->get_type_id()};
        auto connections = uint8_t{0};
        for (int i = 0; i < 4; ++i) {
            if (ot_type.connects_to(neighborhood[i])) { connections |= 1 << i; }
        }
        const auto shape = map_perception::orient(connections);
        result.rotation = shape.rotation;
        result.subtile = shape.subtile;
    } else {
        // Regular, nonlinear terrain only needs a rotation.
        ot.get_rotation_and_subtile(result.rotation, result.subtile);
    }
    return result;
}

auto omt_tile_shown(const tripoint_abs_omt& omp, const bool seen, const regional_settings& region)
    -> omt_tile {
    if (!seen) { return {.id = "unknown_terrain"}; }
    auto result = omt_tile_at(omp);
    // The region may show its default terrain as another one.
    if (!region.display_oter.is_empty() && result.id == region.default_oter.str()) {
        result.id = region.display_oter.str();
    }
    return result;
}

/// A label the window prints over the square it names.
struct map_label {
    tripoint_abs_omt at;
    std::string text;
};

/// The cities near `center` that the player has seen and has not labelled in a note, on its level.
static auto city_labels_near(const tripoint_abs_omt& center, const int sm_radius)
    -> std::vector<map_label> {
    auto labels = std::vector<map_label>{};
    for (const auto& element :
         ACTIVE_OVERMAP_BUFFER.get_cities_near(project_to<coords::sm>(center), sm_radius)) {
        const auto label_pos =
            tripoint_abs_omt(project_to<coords::omt>(element.abs_sm_pos.xy()), center.z());
        if (ACTIVE_OVERMAP_BUFFER.seen(label_pos) && !has_player_label(label_pos)) {
            labels.push_back({label_pos, element.city->name});
        }
    }
    return labels;
}

/// The label of a square the player has seen.
static auto seen_map_label_text(const tripoint_abs_omt& pos) -> std::optional<std::string> {
    return ACTIVE_OVERMAP_BUFFER.seen(pos) ? get_map_label_text(pos) : std::nullopt;
}

/// The note line the native window prints in its corner.
struct corner_note_line {
    nc_color color;
    /// Empty when the note has no text after its symbol and color.
    std::string text;
};

/// The corner line of the note on `at`; none when the square has no note or only a label.
static auto corner_note(const tripoint_abs_omt& at) -> std::optional<corner_note_line> {
    const auto& note_text = ACTIVE_OVERMAP_BUFFER.note(at);
    if (note_text.empty() || overmap_label_note::is_label_only(note_text)) { return std::nullopt; }
    const auto [symbol, color, pos] = get_note_display_info(note_text);
    return corner_note_line{
        .color = color,
        .text = pos == std::string::npos
                  ? std::string()
                  : note_label_utils::strip_label_commands(note_text.substr(pos)),
    };
}

struct corner_line {
    nc_color color;
    std::string text;
};

/// What the window's corner box says of the cursor square beside its note: the danger of the
/// square and who and what stands on it. The native window prints them in its corner box and the
/// engine client publishes the same lines in its legend.
static auto corner_facts_of(
    const tripoint_abs_omt& center, const bool has_debug_vision,
    const std::vector<shared_ptr_fast<npc>>& npcs_near_player) -> std::vector<corner_line> {
    auto lines = std::vector<corner_line>{};
    if (uistate.overmap_show_map_notes && corner_note(center)
        && ACTIVE_OVERMAP_BUFFER.is_marked_dangerous(center)) {
        lines.push_back({c_red, _("DANGEROUS AREA!")});
    }
    if (has_debug_vision || ACTIVE_OVERMAP_BUFFER.seen(center)) {
        for (const auto& npc : npcs_near_player) {
            if (!npc->marked_for_death && npc->abs_omt_pos() == center) {
                lines.push_back({npc->basic_symbol_color(), npc->name});
            }
        }
    }
    for (auto& v : ACTIVE_OVERMAP_BUFFER.get_vehicle(center)) {
        lines.push_back({c_white, v.name});
    }
    return lines;
}

/// What an overmap square shows: its glyph and its colour.
struct square_glyph {
    std::string symbol = " ";
    nc_color color = c_black;
};

struct cell_view_options {
    tripoint_abs_omt center;
    bool blink = true;
    bool show_explored = true;
    /// The squares a debug trait lets the player see are the player's own. A read that must create
    /// no overmap leaves it off.
    bool debug_vision = true;
    draw_data_t data;
    grids_draw_data* grids = nullptr;
    /// Whether one of several NPCs on a square gives it its color by chance, as the window does. A
    /// read that must draw no random number takes the first.
    bool random_npc_colors = true;
    /// Whether the squares show what the overmap editor is placing: only the screen that edits
    /// does.
    bool previews = true;
};

/// What decides the glyph of each square around `center`: what the player knows and the screen's
/// toggles. The native window and the engine client read the same facts through it.
struct cell_view {
    explicit cell_view(const cell_view_options& opts);
    /// The glyph and colour of the square as the overmap window draws it.
    auto glyph_at(const tripoint_abs_omt& omp) -> square_glyph;

    cell_view_options options;
    avatar& player_character = get_avatar();
    // Target of current mission
    tripoint_abs_omt target = player_character.get_active_mission_target();
    bool has_target = target != overmap::invalid_tripoint;
    // Debug vision allows seeing everything
    bool has_debug_vision =
        options.debug_vision && player_character.has_trait(trait_DEBUG_NIGHTVISION);
    // sight_points is hoisted for speed reasons.
    int sight_points =
        !has_debug_vision
            ? player_character.overmap_sight_range(g->light_level(player_character.bub_pos().z()))
            : 100;
    bool viewing_weather =
        (uistate.overmap_debug_weather || uistate.overmap_visible_weather)
        && options.center.z() >= 0;
    // Whether showing hordes is currently enabled
    bool showhordes = uistate.overmap_show_hordes;
    oter_id forest = oter_str_id("forest").id();

    // Cache display_oter substitution for this dimension's region settings.
    // When a region defines display_oter, tiles that are the default terrain (e.g., "field")
    // render using the display_oter's symbol/color/name instead. The actual tile ID is unchanged.
    const regional_settings& active_region = ACTIVE_OVERMAP_BUFFER.get_settings(options.center);
    oter_id default_oter_id = active_region.default_oter.id();
    bool has_display_oter = !active_region.display_oter.is_empty();
    oter_id display_oter_render_id =
        has_display_oter ? active_region.display_oter.id() : oter_str_id::NULL_ID().id();

    std::string sZoneName;
    tripoint_abs_omt tripointZone = tripoint_abs_omt(-1, -1, -1);

    // If we're debugging monster groups, find the monster group we've selected
    const mongroup* mgroup = nullptr;
    std::vector<mongroup*> mgroups;

    // A small LRU cache: most oter_id's occur in clumps like forests of swamps.
    // This cache helps avoid much more costly lookups in the full hashmap.
    static constexpr size_t cache_size = 8; // used below to calculate the next index
    std::array<std::pair<oter_id, oter_t const*>, cache_size> cache{{}};
    size_t cache_next = 0;

    // For use with place_special: cache the color and symbol of each submap
    // and record the bounds to optimize lookups below
    std::unordered_map<point_rel_omt, std::pair<std::string, nc_color>> special_cache;
    point_rel_omt s_begin;
    point_rel_omt s_end;

    // Cache NPCs since time to draw them is linear (per seen tile) with their count
    struct npc_coloring {
        nc_color color;
        size_t count;
    };
    std::unordered_set<tripoint_abs_omt> npc_path_route;
    std::unordered_map<point_abs_omt, int> player_path_route;
    std::unordered_map<tripoint_abs_omt, npc_coloring> npc_color;
    std::vector<shared_ptr_fast<npc>> npcs_near_player = ACTIVE_OVERMAP_BUFFER.get_npcs_near_player(
        sight_points);
    tripoint_abs_omt pl_pos = player_character.abs_omt_pos();

    /// The glyph and colour of the terrain `cur_ter` on the square `omp`.
    auto terrain_glyph(const oter_id& cur_ter, const tripoint_abs_omt& omp) -> square_glyph;
};

cell_view::cell_view(const cell_view_options& opts): options(opts) {
    const auto& center = options.center;
    const auto& data = options.data;
    const auto blink = options.blink;
    const auto& zones = zone_manager::get_manager();

    if (data.iZoneIndex != -1) {
        const auto& zone = zones.get_zones()[data.iZoneIndex].get();
        sZoneName = zone.get_name();
        // TODO: fix point types
        tripointZone = project_to<coords::omt>(tripoint_abs_ms(zone.get_center_point()));
    }

    if (uistate.overmap_debug_mongroup) {
        mgroups = ACTIVE_OVERMAP_BUFFER.monsters_at(center);
        for (const auto& mgp : mgroups) {
            mgroup = mgp;
            if (mgp->horde) { break; }
        }
    }

    if (options.previews && blink && uistate.place_special) {
        for (const overmap_special_terrain& s_ter : uistate.place_special->preview_terrains()) {
            // Preview should only yield the terrains on the zero z-level
            assert(s_ter.p.z() == 0);

            // TODO: fix point types
            const auto rp = point_rel_omt(
                om_direction::rotate(s_ter.p.xy(), uistate.omedit_rotation));
            const auto oter = s_ter.terrain->get_rotated(uistate.omedit_rotation);

            special_cache.insert(
                std::make_pair(rp, std::make_pair(oter->get_symbol(), oter->get_color())));

            s_begin.x() = std::min(s_begin.x(), rp.x());
            s_begin.y() = std::min(s_begin.y(), rp.y());
            s_end.x() = std::max(s_end.x(), rp.x());
            s_end.y() = std::max(s_end.y(), rp.y());
        }
    }

    // Remembers the color of the NPC on a square; of several, one by chance, or the first.
    const auto note_npc = [&](const tripoint_abs_omt& pos, const npc& np) {
        const auto iter = npc_color.find(pos);
        const auto np_color = np.basic_symbol_color();
        if (iter == npc_color.end()) {
            npc_color[pos] = {np_color, 1};
        } else {
            iter->second.count++;
            // Randomly change to new NPC's color
            if (iter->second.color != np_color && options.random_npc_colors
                && one_in(iter->second.count)) {
                iter->second.color = np_color;
            }
        }
    };
    if (blink) {
        // get seen NPCs
        for (const auto& np : npcs_near_player) {
            if (np->bub_pos().z() != center.z()) { continue; }

            const auto pos = np->abs_omt_pos();
            if (has_debug_vision || ACTIVE_OVERMAP_BUFFER.seen(pos)) { note_npc(pos, *np); }
        }
        std::vector<npc*> followers;
        // get friendly followers
        for (auto& elem : g->get_follower_list()) {
            auto npc_to_get = ACTIVE_OVERMAP_BUFFER.find_npc(elem);
            if (!npc_to_get) { continue; }
            auto* npc_to_add = npc_to_get.get();
            followers.push_back(npc_to_add);
        }
        // get all traveling NPCs for the debug menu to show pathfinding routes.
        if (g->debug_pathfinding) {
            for (auto& elem : ACTIVE_OVERMAP_BUFFER.get_npcs_near_player(200)) {
                if (!elem) { continue; }
                auto* npc_to_add = elem.get();
                if (npc_to_add->mission == NPC_MISSION_TRAVELLING
                    && !npc_to_add->omt_path.empty()) {
                    for (auto& elem : npc_to_add->omt_path) { npc_path_route.insert(elem); }
                }
            }
        }
        for (auto& elem : player_character.omt_path) { player_path_route[elem.xy()] = elem.z(); }
        for (const auto& np : followers) {
            if (np->bub_pos().z() != center.z()) { continue; }
            note_npc(np->abs_omt_pos(), *np);
        }
    }
}

auto cell_view::terrain_glyph(const oter_id& cur_ter, const tripoint_abs_omt& omp) -> square_glyph {
    // First see if we have the oter_t cached
    const auto* info = static_cast<const oter_t*>(nullptr);
    for (const auto& c : cache) {
        if (c.first == cur_ter) {
            info = c.second;
            break;
        }
    }
    // Nope, look in the hash map next
    if (!info) {
        info = &cur_ter.obj();
        cache[cache_next] = std::make_pair(cur_ter, info);
        cache_next = (cache_next + 1) % cache_size;
    }
    const auto explored = options.show_explored && ACTIVE_OVERMAP_BUFFER.is_explored(omp);
    return {.symbol = info->get_symbol(uistate.overmap_show_land_use_codes),
            .color = explored ? c_dark_gray : info->get_color(uistate.overmap_show_land_use_codes)};
}

auto cell_view::glyph_at(const tripoint_abs_omt& omp) -> square_glyph {
    const auto& center = options.center;
    const auto& data = options.data;
    const auto blink = options.blink;
    const auto omp_sky = tripoint_abs_omt(omp.xy(), OVERMAP_HEIGHT);
    auto cur_ter = oter_id(oter_str_id::NULL_ID());
    auto glyph = square_glyph{};
    auto& ter_color = glyph.color;
    auto& ter_sym = glyph.symbol;

    const auto see = has_debug_vision || ACTIVE_OVERMAP_BUFFER.seen(omp);
    if (see) {
        // Only load terrain if we can actually see it
        cur_ter = ACTIVE_OVERMAP_BUFFER.ter(omp);
    }

    // Whether the location is within player line-of-sight; only asked where it decides a glyph
    const auto los = [&]() { return see && player_character.overmap_los(omp, sight_points); };
    const auto los_sky = [&]() { return player_character.overmap_los(omp_sky, sight_points * 2); };

    const auto is_npc_path = npc_path_route.contains(omp);
    const auto is_player_path = player_path_route.contains(omp.xy());
    const auto player_path_z = is_player_path ? player_path_route[omp.xy()] : 0;

    if (blink && omp == pl_pos) {
        // Display player pos, should always be visible
        ter_color = player_character.symbol_color();
        ter_sym = "@";
    } else if (viewing_weather && (uistate.overmap_debug_weather || los_sky())) {
        const auto type = get_weather_at_point(omp_sky.xy());
        ter_color = type->map_color;
        ter_sym = type->get_symbol();
    } else if (data.debug_scent && get_scent_glyph(omp, ter_color, ter_sym)) {
        // get_scent_glyph has changed ter_color and ter_sym if omp has a scent
    } else if (blink && has_target && omp.xy() == target.xy()) {
        // Mission target, display always, player should know where it is anyway.
        ter_color = c_red;
        ter_sym = "*";
        if (target.z() > center.z()) {
            ter_sym = "^";
        } else if (target.z() < center.z()) {
            ter_sym = "v";
        }
    } else if (blink && uistate.overmap_show_map_notes && ACTIVE_OVERMAP_BUFFER.has_note(omp)
               && !get_map_label_text(omp).has_value()) {
        // Display notes in all situations, even when not seen
        std::tie(ter_sym, ter_color, std::ignore) = get_note_display_info(
            ACTIVE_OVERMAP_BUFFER.note(omp));
    } else if (!see) {
        // All cases above ignore the seen-status,
        ter_color = c_dark_gray;
        ter_sym = "#";
        // All cases below assume that see is true.
    } else if (blink && npc_color.contains(omp)) {
        // Visible NPCs are cached already
        ter_color = npc_color[omp].color;
        ter_sym = "@";
    } else if (blink && is_player_path) {
        ter_color = c_blue;
        if (player_path_z == omp.z()) {
            ter_sym = "!";
        } else if (player_path_z > omp.z()) {
            ter_sym = "^";
        } else {
            ter_sym = "v";
        }
    } else if (blink && is_npc_path) {
        ter_color = c_red;
        ter_sym = "!";
    } else if (blink && ACTIVE_OVERMAP_BUFFER.is_path(omp)) {
        ter_color = c_light_blue;
        ter_sym = "!";
    } else if (blink && uistate.overmap_highlighted_omts.contains(omp)) {
        ter_color = c_pink;
        ter_sym = "&";
    } else if (blink && showhordes && los()
               && ACTIVE_OVERMAP_BUFFER.get_horde_size(omp) >= HORDE_VISIBILITY_SIZE) {
        // Display Hordes only when within player line-of-sight
        ter_color = c_green;
        ter_sym = ACTIVE_OVERMAP_BUFFER.get_horde_size(omp) > HORDE_VISIBILITY_SIZE * 2 ? "Z" : "z";
    } else if (blink && ACTIVE_OVERMAP_BUFFER.has_vehicle(omp)) {
        // Display Vehicles only when player can see the location
        ter_color = c_cyan;
        ter_sym = "c";
    } else if (!sZoneName.empty() && tripointZone.xy() == omp.xy()) {
        ter_color = c_yellow;
        ter_sym = "Z";
    } else if (!uistate.overmap_show_forest_trails && cur_ter
               && is_ot_match("forest_trail", cur_ter, ot_match_type::type)) {
        // If forest trails shouldn't be displayed, and this is a forest trail, then
        // instead render it like a forest.
        const auto shown = terrain_glyph(forest, omp);
        ter_sym = shown.symbol;
        ter_color = shown.color;
    } else {
        // Nothing special, but is visible to the player.
        // Substitute display_oter when rendering the region's default terrain.
        const oter_id render_ter =
            (has_display_oter && cur_ter == default_oter_id) ? display_oter_render_id : cur_ter;
        const auto shown = terrain_glyph(render_ter, omp);
        ter_sym = shown.symbol;
        ter_color = shown.color;
    }

    // Are we debugging monster groups?
    if (blink && uistate.overmap_debug_mongroup) {
        // Check if this tile is the target of the currently selected group

        // Convert to position within overmap
        const auto proj = project_remain<coords::om>(omp);
        if (mgroup && project_to<coords::om>(mgroup->target.xy()) == proj.quotient) {
            ter_color = c_red;
            ter_sym = "x";
        } else {
            const auto& groups = ACTIVE_OVERMAP_BUFFER.monsters_at(omp);
            for (auto& mgp : groups) {
                if (mgp->type == GROUP_FOREST) {
                    // Don't flood the map with forest creatures.
                    continue;
                }
                if (mgp->type == GROUP_NEMESIS) {
                    // Nemesis horde shows as &
                    ter_sym = "&";
                    ter_color = c_red;
                    break;
                }
                if (mgp->horde) {
                    // Hordes show as +
                    ter_sym = "+";
                    break;
                } else {
                    // Regular groups show as -
                    ter_sym = "-";
                }
            }
            // Set the color only if we encountered an eligible group.
            if (ter_sym == "+" || ter_sym == "-") {
                if (los()) {
                    ter_color = c_light_blue;
                } else {
                    ter_color = c_blue;
                }
            }
        }
    }

    // Are we debugging distribution grids?
    if (blink && data.debug_grids && options.grids != nullptr) {
        auto ch = grid_glyph(*options.grids, omp, true);
        if (ch.has_value()) {
            ter_sym = *ch;
            ter_color = c_light_blue_yellow;
        } else {
            ch = grid_glyph(*options.grids, omp, false);
            if (ch.has_value()) {
                ter_sym = *ch;
                ter_color = c_light_blue;
            }
        }
    }

    // Preview for place_terrain or place_special
    if (options.previews && (uistate.place_terrain || uistate.place_special)) {
        if (blink && uistate.place_terrain && omp.xy() == center.xy()) {
            ter_color = uistate.place_terrain->get_color();
            ter_sym = uistate.place_terrain->get_symbol();
        } else if (blink && uistate.place_special) {
            const auto from_center = omp.xy() - center.xy();
            if (from_center.x() >= s_begin.x() && from_center.x() <= s_end.x()
                && from_center.y() >= s_begin.y() && from_center.y() <= s_end.y()) {
                const auto sm = special_cache.find(from_center);

                if (sm != special_cache.end()) {
                    ter_color = sm->second.second;
                    ter_sym = sm->second.first;
                }
            }
        }
        // Highlight areas that already have been generated
        // TODO: fix point types
        if (ACTIVE_MAPBUFFER.lookup_submap(project_to<coords::sm>(omp))) {
            ter_color = red_background(ter_color);
        }
    }
    return glyph;
}

/// the full description.
static auto seen_description(const tripoint_abs_omt& center) -> std::string {
    const auto cur_oter_id = ACTIVE_OVERMAP_BUFFER.ter(center);
    const auto& region = ACTIVE_OVERMAP_BUFFER.get_settings(center);
    const auto has_display = !region.display_oter.is_empty();
    return has_display && cur_oter_id == region.default_oter.id()
             ? region.display_oter.id().obj().get_name()
             : ACTIVE_OVERMAP_BUFFER.get_description_at(project_to<coords::sm>(center));
}

/// One monster group the debug view puts on a square, as the lines the sidebar prints for it.
struct group_facts {
    std::string species;
    std::string monsters;
    /// Interest, behaviour and target; empty for a group that is no horde.
    std::vector<std::string> horde;
};

struct weather_facts {
    bool visible = false;
    /// `# Weather unknown` while the weather cannot be seen.
    std::string text;
    nc_color color = c_dark_gray;
};

struct sidebar_facts_options {
    tripoint_abs_omt center;
    tripoint_abs_omt orig;
    bool has_debug_vision = false;
    int sight_points = 0;
    /// The active mission's target, when it has one.
    std::optional<tripoint_abs_omt> target;
    bool debug_editor = false;
};

/// What the sidebar says besides the description of the cursor square, composed from the model.
/// The native sidebar prints these lines with its own layout and colours, and the engine client
/// publishes the same text, so that the two cannot say different things.
struct sidebar_facts {
    bool seen = false;
    std::vector<group_facts> groups;
    std::optional<weather_facts> weather;
    std::vector<std::string> debug;
    /// The distance to the active mission's target, and whether it is above or below.
    std::vector<std::string> mission;
    /// The active missions whose target is the cursor square.
    std::vector<std::string> mission_names;
    std::string dimension;
    std::string level;
};

static auto sidebar_facts_of(const sidebar_facts_options& opts) -> sidebar_facts {
    const auto& center = opts.center;
    auto& you = get_avatar();
    auto facts = sidebar_facts{.seen = opts.has_debug_vision || ACTIVE_OVERMAP_BUFFER.seen(center)};
    if (facts.seen && uistate.overmap_debug_mongroup) {
        for (const auto* const group : ACTIVE_OVERMAP_BUFFER.monsters_at(center)) {
            auto shown = group_facts{
                .species = string_format("Species: %s", group->type.c_str()),
                .monsters =
                    string_format("# monsters: %d", group->population + group->monsters.size()),
            };
            if (group->horde) {
                shown.horde =
                    {string_format("Interest: %d", group->interest),
                     string_format("Behaviour: %s", group->horde_behaviour),
                     string_format("Target: %s", group->target.to_string())};
            }
            facts.groups.push_back(std::move(shown));
        }
    }
    if (uistate.overmap_debug_weather || uistate.overmap_visible_weather) {
        const auto visible =
            center.z() >= 0
            && (uistate.overmap_debug_weather
                || you.overmap_los(
                    tripoint_abs_omt(center.xy(), OVERMAP_HEIGHT), opts.sight_points * 2));
        facts.weather =
            visible
                ? weather_facts{.visible = true,
                                .text = get_weather_at_point(center.xy())->name.translated(),
                                .color = get_weather_at_point(center.xy())->color}
                : weather_facts{.text = _("# Weather unknown")};
    }
    if (opts.debug_editor && facts.seen) {
        const auto& oter = ACTIVE_OVERMAP_BUFFER.ter(center).obj();
        facts.debug.push_back(
            string_format(_("oter: %s (rot %d)"), oter.id.str(), oter.get_rotation()));
        facts.debug.push_back(string_format(_("oter_type: %s"), oter.get_type_id().str()));
        for (const auto dir : all_enum_values<cube_direction>()) {
            if (const auto* const join = ACTIVE_OVERMAP_BUFFER.join_used_at({center, dir})) {
                facts.debug.push_back(
                    string_format(_("join %s: %s"), io::enum_to_string(dir), *join));
            }
        }
        if (const auto* const args = ACTIVE_OVERMAP_BUFFER.mapgen_args(center)) {
            if (*args) {
                for (const auto& [name, value] : (**args).map) {
                    facts.debug.push_back(string_format("%s = %s", name, value.get_string()));
                }
            } else {
                facts.debug.push_back(_("args not yet set"));
            }
        }
    }
    if (opts.target) {
        facts.mission.push_back(_("Distance to active mission:"));
        facts.mission.push_back(string_format(_("%d tiles"), rl_dist(center, *opts.target)));
        const auto above_below = opts.target->z() - opts.orig.z();
        if (above_below > 0) { facts.mission.push_back(_("Above us")); }
        if (above_below < 0) { facts.mission.push_back(_("Below us")); }
    }
    for (const auto& mission : you.get_active_missions()) {
        if (mission->get_target() == center) { facts.mission_names.push_back(mission->name()); }
    }
    if (const auto* const dim = g->get_current_dimension_info()) {
        facts.dimension =
            dim->display_name.empty()
                ? (dim->world_type.is_valid()
                       ? dim->world_type.obj().name.translated()
                       : dim->id.str())
                : dim->display_name;
    }
    facts.level = string_format(_("LEVEL %i, %s"), center.z(), fmt_omt_coords(center));
    return facts;
}

/// The squares around the cursor that the screen publishes: more than a terminal shows, so that a
/// client of any size crops its own view.
constexpr auto published_cols = 61;
constexpr auto published_rows = 37;
/// The world is far smaller than this; the bounds only keep the arithmetic safe.
constexpr auto cursor_bound = 1 << 24;
constexpr auto map_id = "map:overmap";

static auto position_of(const tripoint_abs_omt& at) -> game_client::interaction_position {
    return {.x = at.x(), .y = at.y(), .z = at.z()};
}

/// What the note on `at` says: the text after its symbol and color, else its label.
static auto note_text(const tripoint_abs_omt& at) -> std::string {
    if (const auto line = corner_note(at); line && !line->text.empty()) { return line->text; }
    const auto label = overmap_label_note::extract_label(ACTIVE_OVERMAP_BUFFER.note(at));
    return label.value_or("");
}

struct squares_options {
    tripoint_abs_omt origin;
    int cols = 0;
    int rows = 0;
    bool tiles = false;
};

/// The squares of one level as the player knows them, read from the model: nothing is drawn.
static auto squares_of(const squares_options& opts, cell_view& view)
    -> game_client::interaction_overmap {
    auto om = game_client::interaction_overmap{
        .origin = position_of(opts.origin),
        .cols = opts.cols,
        .rows = opts.rows,
        .player = position_of(get_player_character().abs_omt_pos()),
    };
    const auto& region = ACTIVE_OVERMAP_BUFFER.get_settings(view.options.center);
    for (const auto y : std::views::iota(0, opts.rows)) {
        for (const auto x : std::views::iota(0, opts.cols)) {
            const auto omp = opts.origin + point(x, y);
            const auto [symbol, color] = view.glyph_at(omp);
            const auto [foreground, background] = curses_indexes(color);
            om.glyphs.push_back(symbol);
            om.foreground.push_back(foreground);
            om.background.push_back(background);
            if (ACTIVE_OVERMAP_BUFFER.has_note(omp)) {
                om.notes.push_back({position_of(omp), note_text(omp)});
            }
            if (!opts.tiles) { continue; }
            const auto tile = omt_tile_shown(
                omp, view.has_debug_vision || ACTIVE_OVERMAP_BUFFER.seen(omp), region);
            om.tiles.push_back(
                {.id = tile.id,
                 .rotation = tile.rotation,
                 .subtile = map_perception::multitile_key(tile.subtile)});
            if (!om.looks_like.contains(tile.id)) {
                const auto type = oter_type_str_id(tile.id);
                om.looks_like[tile.id] =
                    type.is_valid() ? type->looks_like : std::vector<std::string>{};
            }
        }
    }
    for (const auto& step : get_avatar().omt_path) { om.path.push_back(position_of(step)); }
    return om;
}

auto known_squares(const tripoint_abs_omt& min, const tripoint_abs_omt& max, const bool tiles)
    -> game_client::interaction_overmap {
    // The region settings come from the player's overmap on the rect's level, so that no overmap is
    // made for a square the player has never seen.
    auto view = cell_view({
        .center = tripoint_abs_omt(get_player_character().abs_omt_pos().xy(), min.z()),
        .debug_vision = false,
        .random_npc_colors = false,
        .previews = false,
    });
    return squares_of(
        {.origin = min,
         .cols = max.x() - min.x() + 1,
         .rows = max.y() - min.y() + 1,
         .tiles = tiles},
        view);
}

/// The labels the window prints over the squares of the published window around `center`.
static auto labels_of(const tripoint_abs_omt& center, const game_client::interaction_overmap& om)
    -> std::vector<game_client::interaction_overmap_label> {
    const auto [foreground, background] = curses_indexes(i_yellow);
    auto labels = std::vector<game_client::interaction_overmap_label>{};
    const auto push = [&](const map_label& label) {
        labels.push_back(
            {.position = position_of(label.at),
             .text = label.text,
             .foreground = foreground,
             .background = background});
    };
    const auto in_window = [&](const tripoint_abs_omt& at) {
        return at.x() >= om.origin.x && at.x() < om.origin.x + om.cols && at.y() >= om.origin.y
            && at.y() < om.origin.y + om.rows;
    };
    for (const auto& label : city_labels_near(center, std::max(om.cols, om.rows))) {
        if (in_window(label.at)) { push(label); }
    }
    for (const auto y : std::views::iota(0, om.rows)) {
        for (const auto x : std::views::iota(0, om.cols)) {
            const auto at = tripoint_abs_omt(om.origin.x + x, om.origin.y + y, center.z());
            if (const auto text = seen_map_label_text(at)) { push({at, *text}); }
        }
    }
    return labels;
}

/// What the sidebar says besides the description of the cursor square, one line each: the facts the
/// native sidebar and corner box print, in the order they are printed.
static auto legend_of(const screen_state& state, const cell_view& view)
    -> std::vector<std::string> {
    const auto plain = [](std::string text) {
        return text.starts_with("# ") ? text.substr(2) : text;
    };
    const auto facts = sidebar_facts_of({
        .center = state.center,
        .orig = state.orig,
        .has_debug_vision = view.has_debug_vision,
        .sight_points = view.sight_points,
        .target = view.has_target ? std::optional(view.target) : std::nullopt,
        .debug_editor = state.data.debug_editor,
    });
    auto lines = std::vector<std::string>{};
    for (const auto& group : facts.groups) {
        lines.push_back(group.species);
        lines.push_back(group.monsters);
        std::ranges::copy(group.horde, std::back_inserter(lines));
    }
    if (facts.weather) { lines.push_back(plain(facts.weather->text)); }
    for (const auto* const rows : {&facts.debug, &facts.mission, &facts.mission_names}) {
        std::ranges::copy(*rows, std::back_inserter(lines));
    }
    for (const auto& line :
         corner_facts_of(state.center, view.has_debug_vision, view.npcs_near_player)) {
        lines.push_back(line.text);
    }
    if (!facts.dimension.empty()) { lines.push_back(facts.dimension); }
    lines.push_back(facts.level);
    return lines;
}

/// The overmap screen of a client: the squares around the cursor, what is known of the cursor
/// square, the toggles and the actions of the context.
auto screen_of(const screen_state& state) -> ec::screen_view {
    const auto& center = state.center;
    const auto player = get_player_character().abs_omt_pos();
    auto view = cell_view({
        .center = center,
        .blink = uistate.overmap_show_overlays,
        .show_explored = state.show_explored,
        .data = state.data,
        .grids = &state.grids,
        .random_npc_colors = false,
    });
    auto om = squares_of(
        {.origin = center - point(published_cols / 2, published_rows / 2),
         .cols = published_cols,
         .rows = published_rows,
         .tiles = game_client::overmap_tiles()},
        view);
    const auto seen = view.has_debug_vision || ACTIVE_OVERMAP_BUFFER.seen(center);
    om.cursor_description = seen ? remove_color_tags(seen_description(center)) : [] {
        const auto unexplored = std::string(_("# Unexplored"));
        return unexplored.starts_with("# ") ? unexplored.substr(2) : unexplored;
    }();
    if (center == player) { om.cursor_here = _("You are here."); }
    if (const auto note = uistate.overmap_show_map_notes ? corner_note(center) : std::nullopt;
        note && !note->text.empty()) {
        //~ The note on the overmap square under the cursor; %s is its text.
        om.cursor_note = string_format(_("Note: %s"), note->text);
    }
    if (const auto steps = om.path.size(); steps > 0) {
        om.route_text = string_format(
            //~ The planned overmap travel route; %d is its length in overmap squares.
            vgettext("Route of %d square.", "Route of %d squares.", steps),
            static_cast<int>(steps));
    }
    om.legend = legend_of(state, view);
    if (center.z() == 0 && uistate.overmap_show_city_labels) { om.labels = labels_of(center, om); }
    if (view.has_target && view.options.blink) { om.mission_target = position_of(view.target); }
    om.notes_title = state.ictxt.get_action_name("LIST_NOTES");

    const auto& ictxt = state.ictxt;
    const auto switched = [](const bool on) { return on ? _("On") : _("Off"); };
    const auto is_on = [&](const std::string& action) {
        const auto& you = get_avatar();
        if (action == "TOGGLE_MAP_NOTES") { return uistate.overmap_show_map_notes; }
        if (action == "TOGGLE_BLINKING") { return uistate.overmap_blinking; }
        if (action == "TOGGLE_OVERLAYS") {
            return uistate.overmap_show_overlays || uistate.overmap_blinking;
        }
        if (action == "TOGGLE_LAND_USE_CODES") { return uistate.overmap_show_land_use_codes; }
        if (action == "TOGGLE_CITY_LABELS") { return uistate.overmap_show_city_labels; }
        if (action == "TOGGLE_HORDES") { return uistate.overmap_show_hordes; }
        if (action == "TOGGLE_EXPLORED") { return ACTIVE_OVERMAP_BUFFER.is_explored(center); }
        if (action == "TOGGLE_MARK_PATH") { return ACTIVE_OVERMAP_BUFFER.is_path(center); }
        if (action == "TOGGLE_FAST_SCROLL") { return state.fast_scroll; }
        if (action == "TOGGLE_FOREST_TRAILS") { return uistate.overmap_show_forest_trails; }
        if (action == "TOGGLE_OVERMAP_WEATHER") { return uistate.overmap_visible_weather; }
        if (action == "TOGGLE_DEFAULT_0") { return uistate.overmap_default_0; }
        return you.custom_waypoint != nullptr;
    };
    constexpr auto toggles = std::array{
        "TOGGLE_MAP_NOTES",      "TOGGLE_BLINKING",        "TOGGLE_OVERLAYS",
        "TOGGLE_LAND_USE_CODES", "TOGGLE_CITY_LABELS",     "TOGGLE_HORDES",
        "TOGGLE_EXPLORED",       "TOGGLE_MARK_PATH",       "TOGGLE_FAST_SCROLL",
        "TOGGLE_FOREST_TRAILS",  "TOGGLE_OVERMAP_WEATHER", "TOGGLE_DEFAULT_0",
        "SET_CUSTOM_WAYPOINT",
    };
    auto stats =
        toggles | std::views::transform([&](const std::string_view action) {
            const auto id = std::string(action);
            const auto on = is_on(id);
            return ec::panel_stat{
                .key = id,
                .label = ictxt.get_action_name(id),
                .value = switched(on),
                .tone = on ? "good" : ""};
        })
        | std::ranges::to<std::vector>();

    auto map = ec::component{
        .id = map_id,
        .affordances = {cursor_id, "CHOOSE_DESTINATION"},
        .body = ec::map_body{
            .mode = "overmap",
            .target =
                game_client::interaction_target{
                    .coordinate_space = "omt",
                    .source = position_of(player),
                    .cursor = position_of(center),
                    .minimum_position =
                        game_client::interaction_position{
                            .x = -cursor_bound, .y = -cursor_bound, .z = -OVERMAP_DEPTH},
                    .maximum_position =
                        game_client::interaction_position{
                            .x = cursor_bound, .y = cursor_bound, .z = OVERMAP_HEIGHT},
                    .range = 2 * cursor_bound,
                    .distance_metric = "square",
                },
            .overmap = std::move(om),
        }};
    return {
        .title = _("Overmap"),
        .root = ec::split(
            {.id = "overmap",
             .children = ec::children_of(
                 std::move(map), ec::panel({.id = "overmap:toggles", .stats = std::move(stats)}))}),
        .affordances = {ec::invoke_affordance(
            {.id = cursor_id,
             .label = ictxt.get_action_name("SELECT"),
             .args = {.pos = ec::pos_shape{.unit = "overmap", .component_id = map_id}}})},
        .focus_component = map_id,
    };
}

} // namespace overmap_ui
