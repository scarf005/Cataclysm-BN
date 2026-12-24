#include "engine_client/detail_list.h"

#include "input.h"
#include "translations.h"

#include <algorithm>
#include <utility>

namespace {

namespace ec = engine_client;

auto view_of(const detail_list::options& opts, const detail_list::view& shown, const int cursor)
    -> ec::screen_view {
    const auto id = [&](const std::string& part) { return opts.kind + ":" + part; };
    auto facts = opts.describe(cursor);
    return {
        .title = shown.title,
        .root = ec::panel(
            {.id = opts.kind,
             .stats = shown.stats,
             .child = ec::split(
                 {.id = id("parts"),
                  .relation = "detail",
                  .active = id("items"),
                  .children = ec::children_of(
                      ec::list({.id = id("items"),
                                .rows = shown.rows,
                                .selection = "single",
                                .activate = id("pick")}),
                      ec::panel(
                          {.id = id("info"),
                           .title = std::move(facts.title),
                           .subtitle = std::move(facts.subtitle),
                           .child =
                               ec::component{
                                   .id = id("text"),
                                   .body = ec::text_body{.markup = std::move(facts.text)}}}))})}),
        .affordances = {ec::invoke_affordance(
            {.id = id("pick"),
             .label = _("Select"),
             .args = {.row = ec::row_shape{.component_id = id("items")}},
             .role = "select"})},
        .focus_component = id("items"),
        .focus_row = shown.rows[cursor].id,
    };
}

} // namespace

auto detail_list::show(const options& opts) -> void {
    auto shown = opts.read();
    auto cursor = 0;
    auto ctxt = input_context(opts.keys);
    ctxt.register_updown();
    ctxt.register_action("CONFIRM");
    ctxt.register_action("QUIT");
    ctxt.register_action("HELP_KEYBINDINGS");
    const auto screen = ec::screen_scope(
        ctxt, opts.kind,
        {.role = opts.role,
         .view = [&](const ec::boundary_state&) { return view_of(opts, shown, cursor); }});

    while (!shown.rows.empty()) {
        const auto count = static_cast<int>(shown.rows.size());
        cursor = std::min(cursor, count - 1);
        auto action = std::string{ctxt.handle_input()};
        // A client moves the cursor to an entry, and Enter on it picks it.
        const auto call = ec::invoked(ctxt.get_raw_input());
        if (call && call->affordance_id == opts.kind + ":pick" && call->args.row) {
            const auto found = std::ranges::find(shown.rows, *call->args.row, &ec::row::id);
            if (found == shown.rows.end()) { continue; }
            cursor = static_cast<int>(std::ranges::distance(shown.rows.begin(), found));
            action = call->activates ? "CONFIRM" : "";
        }
        if (action == "QUIT") { return; }
        if (action == "UP") { cursor = (cursor + count - 1) % count; }
        if (action == "DOWN") { cursor = (cursor + 1) % count; }
        if (action == "CONFIRM") {
            if (opts.pick(cursor)) { return; }
            shown = opts.read();
        }
    }
}
