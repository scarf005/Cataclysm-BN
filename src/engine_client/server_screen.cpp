#include "engine_client/server_screen.h"

#include "color.h"
#include "cursesdef.h"
#include "engine_client/calculation.h"
#include "engine_client/engine_client_component.h"
#include "engine_client/engine_client_panels.h"
#include "event/record_texts.h"
#include "event/records.h"
#include "game/save_progress.h"
#include "input.h"
#include "math/point.h"
#include "options.h"
#include "output.h"
#include "popup.h"
#include "string_editor_window.h"
#include "translations.h"
#include "ui_manager.h"

#include <algorithm>
#include <map>
#include <optional>
#include <utility>
#include <vector>

namespace engine_client {
using nlohmann::json;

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
    } else {
        result.body = part.get<split_body>();
    }
    for (const auto& child : part.value("children", json::array())) {
        result.children.push_back(component_of(child));
    }
    return result;
}

auto affordance_of(const json& value) -> affordance {
    auto args = arg_shape{};
    if (value.contains("row_of")) { args.row = row_shape{.component_id = value.at("row_of")}; }
    return invoke_affordance(
        {.id = value.at("id"),
         .label = value.at("label"),
         .args = std::move(args),
         .role = value.value("role", std::string{})});
}

auto view_of(const json& screen) -> screen_view {
    auto result = screen_view{
        .kind = screen.at("kind"),
        .title = screen.at("title"),
        .root = component_of(screen.at("root"))};
    for (const auto& value : screen.at("affordances")) {
        result.affordances.push_back(affordance_of(value));
    }
    if (screen.contains("focus")) {
        const auto& focus = screen.at("focus");
        result.focus_component = focus.at(0);
        if (focus.at(1).is_string()) { result.focus_row = focus.at(1); }
    }
    return result;
}

/// What the player does next; nullopt for something that is not for the server.
auto read_act(input_context& ctxt) -> std::optional<json> {
    const auto action = ctxt.handle_input();
    const auto& event = ctxt.get_raw_input();
    if (const auto call = invoked(event)) {
        auto act = json{{"action", call->affordance_id}, {"activates", call->activates}};
        if (call->args.row) { act["row"] = *call->args.row; }
        return act;
    }
    // The help was shown, or an event that is no key.
    if (action == "HELP_KEYBINDINGS" || (action == "ANY_INPUT" && event.sequence.empty())) {
        return std::nullopt;
    }
    return json{{"action", action}};
}

/// The texts that the player typed and the server did not take, by the page they were typed on. The
/// next editor of that page offers its text again.
auto unsent() -> std::map<std::string, std::string>& {
    static auto texts = std::map<std::string, std::string>{};
    return texts;
}

/// The page that `answer` shows: its title, which names the character, and the row in focus.
auto page_of(const json& answer) -> std::string {
    const auto& screen = answer.at("screen");
    return json{screen.at("title"), screen.value("focus", json())}.dump();
}

/// What the player says to a question that the server asks over its screen: the text of an editor,
/// or yes, no or neither.
auto answer_to(const json& ask, const std::string& page) -> json {
    if (ask.contains("edit")) {
        const auto given = ask.at("edit").get<std::string>();
        const auto kept = unsent()[page];
        const auto initial =
            kept.empty() ? given
            : kept.starts_with(given)
                ? kept
                : given + "\n" + kept;
        const auto window = [] { return catacurses::newwin(TERMY / 2, TERMX / 2, point_zero); };
        auto editor = string_editor_window(window, initial);
        const auto [is_done, text] = editor.query_string();
        unsent()[page] = text == given ? std::string{} : text;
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
/// Only the next act of the screen the player saw may change the diary. Reading the
/// map, scores or morale never changes that screen or waits for an answer to its questions.
auto diary_panel(const panel_request& request) -> std::expected<std::string, error> {
    struct cursor {
        std::string id;
        std::uint64_t game = 0;
        std::uint64_t step = 0;
        std::vector<affordance> offered;
    };
    static auto current = cursor{};
    auto input = json::object();
    const auto start = [](std::size_t selected) {
        auto page = records::diary_input();
        page["opening"] = calculation::opening();
        page["selected"] = selected;
        return calculation::ask("diary.start/1", page);
    };
    const auto& action = request.action;
    if (!action.empty()) {
        if (current.id != request.screen_id
            || !std::ranges::contains(current.offered, action, &affordance::id)) {
            return std::unexpected(error::validation_failed);
        }
        if (action == "NEW_PAGE") { input = records::diary_input(); }
        input.update({{"game", current.game}, {"step", current.step + 1}, {"action", action}});
        if (!request.row.empty()) {
            input.update({{"row", request.row}, {"activates", request.activates}});
        }
        if (request.text) { input.update({{"text", *request.text}, {"done", request.done}}); }
    }
    auto answer = action.empty() ? start(0) : calculation::ask("diary.act/1", input);
    if (answer && answer->contains("result")) {
        const auto& result = answer->at("result");
        if (!result.value("export", false)) { return std::unexpected(error::validation_failed); }
        records::export_current_diary();
        answer = start(result.at("selected").get<std::size_t>());
    }
    if (!answer) { return std::unexpected(error::validation_failed); }
    if (action == "NEW_PAGE" || action == "YES" || (action == "EDITED" && request.done)) {
        save_progress::mark_changed();
    }
    records::put_words(*answer);
    if (answer->contains("game")) {
        current.game = answer->at("game");
        current.step = 0;
    } else {
        ++current.step;
    }
    auto view = view_of(answer->at("screen"));
    view.role = "screen";
    view.screen_id =
        "panel:diary:" + std::to_string(current.game) + ":" + std::to_string(current.step);
    const auto offer = [&](const std::string& id, const std::string& label) {
        view.affordances.push_back(invoke_affordance(
            {.id = id,
             .label = label,
             .keys = key_names(inp_mngr.get_input_for_action(
                 id, answer->contains("ask") ? "YESNOQUIT" : "DIARY"))}));
    };
    if (answer->contains("ask")) {
        view.affordances.clear();
        const auto& ask = answer->at("ask");
        if (ask.contains("edit")) {
            offer("EDITED", _("Save"));
            offer("QUIT", _("Cancel"));
        } else {
            offer("YES", _("Yes"));
            offer("NO", _("No"));
            if (ask.value("cancel", false)) { offer("QUIT", _("Cancel")); }
        }
    } else {
        const auto ctxt = input_context("DIARY");
        for (const auto* id : {"NEW_PAGE", "DELETE PAGE", "EXPORT_DIARY", "CONFIRM"}) {
            if (!view.focus_row.empty() || std::string_view(id) == "NEW_PAGE"
                || std::string_view(id) == "EXPORT_DIARY") {
                offer(id,
                      std::string_view(id) == "CONFIRM" ? _("Edit page") : ctxt.get_action_name(id));
            }
        }
    }
    current.id = view.screen_id;
    current.offered = view.affordances;
    auto wire = serialize_screen_view(view);
    if (answer->contains("ask")) {
        auto with_prompt = json::parse(wire);
        with_prompt["ask"] = answer->at("ask");
        return with_prompt.dump();
    }
    return wire;
}

auto score_panel(const std::string& tab) -> std::expected<screen_view, error> {
    auto input = records::scores_input();
    if (!tab.empty()) { input["tab"] = tab; }
    auto answer = calculation::ask("scores.view/1", input);
    if (!answer) { return std::unexpected(error::validation_failed); }
    records::put_words(*answer);
    auto view = view_of(answer->at("screen"));
    view.screen_id = "panel:scores";
    view.role = "screen";
    return view;
}
} // namespace engine_client

auto server_screen::run(const std::string& family, const nlohmann::json& input)
    -> std::expected<nlohmann::json, std::string> {
    namespace ec = engine_client;
    auto start = input;
    start["opening"] = calculation::opening();
    auto answer = calculation::ask(family + ".start/1", start);
    if (!answer) { return answer; }
    try {
        records::put_words(*answer);
        const auto game = answer->at("game");
        auto ctxt = ec::context_of(*answer);
        auto view = ec::view_of(answer->at("screen"));
        const auto scope = ec::screen_scope(
            ctxt, view.kind,
            {.role = "screen", .view = [&](const ec::boundary_state&) { return view; }});
        auto step = 0;
        while (true) {
            ui_manager::redraw();
            const auto asked =
                answer->contains("ask") ? std::optional(ec::page_of(*answer)) : std::nullopt;
            auto act =
                asked ? std::optional(ec::answer_to(answer->at("ask"), *asked)) : ec::read_act(ctxt);
            if (!act) { continue; }
            act->update({{"game", game}, {"step", ++step}});
            answer = calculation::ask(family + ".act/1", *act);
            // The act may hold a text that the player typed. The same step is safe to repeat.
            while (!answer
                   && query_yn(_("The server did not answer: %s\nTry again?"), answer.error())) {
                answer = calculation::ask(family + ".act/1", *act);
            }
            if (!answer) { return answer; }
            if (asked && !answer->contains("ask")) { ec::unsent().erase(*asked); }
            if (answer->contains("result")) { return answer->at("result"); }
            records::put_words(*answer);
            ctxt = ec::context_of(*answer);
            view = ec::view_of(answer->at("screen"));
        }
    } catch (const nlohmann::json::exception& error) {
        return std::unexpected(std::string("wrong answer: ") + error.what());
    }
}
