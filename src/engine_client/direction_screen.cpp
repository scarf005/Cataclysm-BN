#include "engine_client/direction_screen.h"

#include "coordinates.h"
#include "input.h"
#include "translations.h"

#include <algorithm>
#include <optional>
#include <ranges>
#include <utility>
#include <vector>

namespace direction_screen {

namespace ec = engine_client;

namespace {

/// The direction a registered action of a direction prompt picks; nullopt for any other action.
auto direction_of(const input_context& ctxt, const std::string& action)
    -> std::optional<tripoint_rel_ms> {
    if (action == "pause") {
        return tripoint_rel_ms::zero();
    } else if (action == "LEVEL_UP") {
        return tripoint_rel_ms::above();
    } else if (action == "LEVEL_DOWN") {
        return tripoint_rel_ms::below();
    }
    return ctxt.get_direction(action);
}

struct direction_face {
    std::string glyph;
    std::string label;
};

auto face_of(const tripoint_rel_ms& dir) -> direction_face {
    if (dir.z() != 0) {
        return dir.z() > 0
                 ? direction_face{.glyph = "<", .label = _("Above")}
                 : direction_face{.glyph = ">", .label = _("Below")};
    }
    // Row by row from the north west.
    const auto faces = std::vector<direction_face>{
        {.glyph = "↖", .label = _("North West")},         {.glyph = "↑", .label = _("North")},
        {.glyph = "↗", .label = _("North East")},         {.glyph = "←", .label = _("West")},
        {.glyph = "•", .label = _("Directly below you")}, {.glyph = "→", .label = _("East")},
        {.glyph = "↙", .label = _("South West")},         {.glyph = "↓", .label = _("South")},
        {.glyph = "↘", .label = _("South East")},
    };
    return faces[(dir.y() + 1) * 3 + dir.x() + 1];
}

auto view_of(const input_context& ctxt, const std::string& prompt) -> ec::screen_view {
    auto pad = ec::grid_body{.cols = 3, .rows = 3};
    // Off the avatar, whose surroundings are what the player picks among.
    auto result = ec::screen_view{.dock = "cursor"};
    for (const auto& action : ctxt.get_registered_actions_copy()) {
        const auto dir = direction_of(ctxt, action);
        if (!dir) { continue; }
        const auto face = face_of(*dir);
        // Up and down stand in a row under the compass: a column beside it would not fit a narrow
        // window.
        auto at = ec::grid_point{.x = dir->x() + 1, .y = dir->y() + 1};
        if (dir->z() != 0) {
            at = {.x = dir->z() > 0 ? 0 : 2, .y = 3};
            pad.rows = 4;
        }
        pad.cells.push_back(
            {.at = at,
             .id = action,
             .glyph = face.glyph,
             .label = face.label,
             .affordance = action});
        // Named by the direction, not by what the map does with the key. No button of its own: the
        // pad is where it is clicked.
        result.affordances.push_back(
            {.id = action,
             .label = face.label,
             .role = "navigate",
             .runs = ec::invoke_kind::action,
             .covers = action,
             .target = action});
    }
    result.root = ec::split(
        {.id = "split:root",
         .children = {
             {.id = "text:message", .body = ec::text_body{.markup = prompt, .role = "prompt"}},
             {.id = "direction:pad", .body = std::move(pad)},
         }});
    return result;
}

} // namespace

auto scope_of(const input_context& ctxt, std::string prompt) -> ec::screen_scope {
    return ec::screen_scope(
        ctxt, "direction", {.view = [&ctxt, prompt = std::move(prompt)](const ec::boundary_state&) {
            return view_of(ctxt, prompt);
        }});
}

} // namespace direction_screen
