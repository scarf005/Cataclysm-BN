#include "engine_client/engine_client_panels.h"

#include "avatar.h"
#include "engine_client/engine_client_state.h"
#include "mcp/mcp_session.h"
#include "messages.h"
#include "translations.h"

#include <algorithm>
#include <type_traits>
#include <variant>

namespace engine_client {

namespace {

/// The component with nothing on it that runs an affordance.
auto make_passive(component& value) -> void {
    value.affordances.clear();
    std::visit(
        [](auto& body) {
            using body_t = std::decay_t<decltype(body)>;
            if constexpr (std::is_same_v<body_t, list_body>) {
                body.activate.clear();
                body.filterable = false;
            } else if constexpr (std::is_same_v<body_t, tabs_body>) {
                body.select.clear();
            } else if constexpr (std::is_same_v<body_t, form_body>) {
                body.submit.clear();
            } else if constexpr (std::is_same_v<body_t, grid_body>) {
                std::ranges::for_each(body.cells, [](auto& cell) { cell.affordance.clear(); });
                body.drag.clear();
                body.drag_begin.clear();
                body.drag_end.clear();
            }
        },
        value.body);
    std::ranges::for_each(value.children, make_passive);
}

} // namespace

auto panel_wire(const panel_request& request) -> std::expected<std::string, error> {
    if (request.panel == "diary") { return diary_panel(request); }
    return panel_view(request).transform(serialize_screen_view);
}

auto show_panel(const std::string& panel) -> void {
    const auto wire = panel_wire({.panel = panel});
    if (wire) { return bn::mcp::open_panel(*wire); }
    add_msg(_("This screen cannot be shown: %s"), error_text(wire.error()));
}

auto panel_view(const panel_request& request) -> std::expected<screen_view, error> {
    if (request.panel == "scores") { return score_panel(request.row); }
    if (request.panel == "morale") {
        auto view = get_avatar().morale_panel();
        view.screen_id = "panel:morale";
        view.role = "screen";
        return view;
    }
    if (request.panel != "character") { return std::unexpected(error::validation_failed); }
    auto view = character_display::passive_sheet(get_avatar(), request.row);
    view.kind = "character_sheet";
    view.screen_id = "panel:" + request.panel;
    view.role = "screen";
    view.affordances.clear();
    view.denials.clear();
    view.shortcuts.clear();
    if (view.root) { make_passive(*view.root); }
    return view;
}

} // namespace engine_client
