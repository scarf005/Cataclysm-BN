#include "engine_client/server_screen.h"

#include "color.h"
#include "cursesdef.h"
#include "engine_client/calculation.h"
#include "engine_client/engine_client_component.h"
#include "event/record_texts.h"
#include "input.h"
#include "math/point.h"
#include "options.h"
#include "output.h"
#include "popup.h"
#include "string_editor_window.h"
#include "ui_manager.h"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <ranges>
#include <utility>
#include <vector>

namespace engine_client {
using nlohmann::json;

NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(grid_point, x, y)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(
    grid_cell, at, id, glyph, label, color, affordance, selected)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(panel_stat, key, label, value, max)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(row, id, label, hotkey)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(split_body, active, relation)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(tab_entry, id, label, selected)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(tabs_body, tabs, select)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(text_body, markup, tone, role)

namespace {

auto component_of(const json& part) -> component {
    const auto kind = part.at("kind").get<std::string>();
    if (kind == "list") {
        return list(
            {.id = part.at("id"),
             .rows = part.at("rows").get<std::vector<row>>(),
             .selection = part.value("selection", std::string{}),
             .activate = part.at("activate")});
    }
    auto result = component{
        .id = part.at("id"), .affordances = part.value("affordances", std::vector<std::string>{})};
    if (kind == "text") {
        result.body = part.get<text_body>();
    } else if (kind == "tabs") {
        result.body = part.get<tabs_body>();
    } else if (kind == "panel") {
        result.body = panel_body{.stats = part.at("stats").get<std::vector<panel_stat>>()};
    } else if (kind == "split") {
        result.body = part.get<split_body>();
    } else {
        auto body = grid_body{
            .cols = part.at("cols"),
            .rows = part.at("rows"),
            .cells = part.at("cells").get<std::vector<grid_cell>>(),
            .role = part.value("role", std::string{}),
            .secondary = part.at("secondary")};
        if (part.contains("cursor")) { body.cursor = part.at("cursor").get<grid_point>(); }
        if (part.contains("blank")) {
            auto cell = part.at("blank").get<grid_cell>();
            body.blank = cell;
            // The server leaves out the squares that show it. A pick names one by its id.
            const auto listed = body.cells.size();
            for (cell.at.y = 0; cell.at.y < body.rows; ++cell.at.y) {
                for (cell.at.x = 0; cell.at.x < body.cols; ++cell.at.x) {
                    cell.id = square_id(cell.at);
                    if (!std::ranges::contains(
                            body.cells | std::views::take(listed), cell.at, &grid_cell::at)) {
                        body.cells.push_back(cell);
                    }
                }
            }
        }
        result.body = std::move(body);
    }
    for (const auto& child : part.value("children", json::array())) {
        result.children.push_back(component_of(child));
    }
    return result;
}

auto affordance_of(const json& value, const input_context& ctxt) -> affordance {
    auto args = arg_shape{};
    if (value.contains("row_of")) { args.row = row_shape{.component_id = value.at("row_of")}; }
    if (value.contains("count")) {
        const auto& count = value.at("count");
        args.count = count_shape{
            .min = count.at("min").get<std::int64_t>(),
            .max = count.at("max").get<std::int64_t>(),
            .initial = count.at("initial").get<std::int64_t>()};
    }
    return invoke_affordance(
        {.id = value.at("id"),
         .label = value.contains("named")
                    ? ctxt.get_action_name(value.at("named").get<std::string>())
                    : value.value("label", std::string{}),
         .args = std::move(args),
         .role = value.value("role", std::string{})});
}

auto view_of(const json& screen, const input_context& ctxt) -> screen_view {
    auto result = screen_view{
        .kind = screen.at("kind"),
        .title = screen.at("title"),
        .root = component_of(screen.at("root")),
        .refresh_ms = screen.value("refresh_ms", 0)};
    for (const auto& value : screen.at("affordances")) {
        result.affordances.push_back(affordance_of(value, ctxt));
    }
    if (screen.contains("focus")) {
        const auto& focus = screen.at("focus");
        result.focus_component = focus.at(0);
        if (focus.at(1).is_string()) { result.focus_row = focus.at(1); }
    }
    return result;
}

/// What the player does next; nullopt for something that is not for the server.
auto read_act(input_context& ctxt, const int refresh_ms) -> std::optional<json> {
    const auto action = refresh_ms > 0 ? ctxt.handle_input(refresh_ms) : ctxt.handle_input();
    const auto& event = ctxt.get_raw_input();
    if (const auto call = invoked(event)) {
        auto act = json{{"action", call->affordance_id}, {"activates", call->activates}};
        if (call->args.row) { act["row"] = *call->args.row; }
        if (call->args.count) { act["count"] = *call->args.count; }
        return act;
    }
    // The help was shown, or an event that is no key.
    if (action == "HELP_KEYBINDINGS" || (action == "ANY_INPUT" && event.sequence.empty())) {
        return std::nullopt;
    }
    return json{{"action", action}};
}

/// What the player says to a question that the server asks over its screen: the text of an editor,
/// or yes, no or neither.
auto answer_to(const json& ask) -> json {
    if (ask.contains("edit")) {
        const auto window = [] { return catacurses::newwin(TERMY / 2, TERMX / 2, point_zero); };
        auto editor = string_editor_window(window, ask.at("edit").get<std::string>());
        const auto [is_done, text] = editor.query_string();
        return {{"action", "EDITED"}, {"done", is_done}, {"text", text}};
    }
    const auto question = ask.at("question").get<std::string>();
    if (!ask.value("cancel", false)) {
        return {{"action", query_yn("%s", question) ? "YES" : "NO"}};
    }
    const auto& allowed =
        get_option<bool>("FORCE_CAPITAL_YN")
            ? input_context::disallow_lower_case
            : input_context::allow_all_keys;
    const auto result =
        query_popup()
            .context("YESNOQUIT")
            .message("%s", question)
            .option("YES", allowed)
            .option("NO", allowed)
            .allow_cancel(true)
            .default_color(c_light_red)
            .query();
    return {{"action", result.action}};
}

/// The keys of the screen in `answer`, which are those of the actions that work on it.
auto context_of(const json& answer) -> input_context {
    auto ctxt = input_context(answer.at("context").get<std::string>());
    for (const auto& action : answer.at("actions")) {
        ctxt.register_action(action.get<std::string>());
    }
    ctxt.register_action("HELP_KEYBINDINGS");
    return ctxt;
}

} // namespace
} // namespace engine_client

auto server_screen::run(const std::string& family, const nlohmann::json& input)
    -> std::expected<nlohmann::json, std::string> {
    namespace ec = engine_client;
    auto answer = calculation::ask(family + ".start/1", input);
    if (!answer) { return answer; }
    try {
        records::put_words(*answer);
        const auto game = answer->at("game");
        auto ctxt = ec::context_of(*answer);
        auto view = ec::view_of(answer->at("screen"), ctxt);
        const auto scope = ec::screen_scope(
            ctxt, view.kind,
            {.role = "screen", .view = [&](const ec::boundary_state&) { return view; }});
        auto step = 0;
        while (true) {
            ui_manager::redraw();
            auto act =
                answer->contains("ask")
                    ? std::optional(ec::answer_to(answer->at("ask")))
                    : ec::read_act(ctxt, view.refresh_ms);
            if (!act) { continue; }
            act->update({{"game", game}, {"step", ++step}});
            answer = calculation::ask(family + ".act/1", *act);
            if (!answer) { return answer; }
            if (answer->contains("result")) { return answer->at("result"); }
            records::put_words(*answer);
            ctxt = ec::context_of(*answer);
            view = ec::view_of(answer->at("screen"), ctxt);
        }
    } catch (const nlohmann::json::exception& error) {
        return std::unexpected(std::string("wrong answer: ") + error.what());
    }
}
