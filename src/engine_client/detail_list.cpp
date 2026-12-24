#include "engine_client/detail_list.h"

#include "color.h"
#include "cursesdef.h"
#include "input.h"
#include "math/point.h"
#include "output.h"
#include "translations.h"
#include "ui_manager.h"
#include "utils/string_formatter.h"

#include <algorithm>
#include <iterator>
#include <utility>

namespace {

namespace ec = engine_client;

/// The width a client's text is folded to: wide enough that a line only breaks where the text does.
constexpr auto client_text_width = 1000;
/// The top border, the title and the line below it.
constexpr auto header_height = 3;

struct windows {
    catacurses::window list;
    catacurses::window info;
    int list_width = 0;
    int info_width = 0;
    int rows = 0;
    int info_rows = 0;
};

struct state {
    detail_list::view shown;
    int cursor = 0;
    int list_top = 0;
    int info_top = 0;
    int info_lines = 0;
};

auto draw_frame(const catacurses::window& w) -> void {
    wborder(w, LINE_XOXO, LINE_XOXO, LINE_OXOX, LINE_OXOX, LINE_OXXO, LINE_OOXX, LINE_XXOO,
            LINE_XOOX);
}

auto place_windows(windows& parts, ui_adaptor& ui) -> void {
    const auto spare_width = std::max(0, TERMX - FULL_SCREEN_WIDTH);
    const auto spare_height = std::max(0, TERMY - FULL_SCREEN_HEIGHT);
    const auto corner = point(spare_width / 4, spare_height / 6);
    const auto width = FULL_SCREEN_WIDTH + spare_width / 2;
    const auto height = FULL_SCREEN_HEIGHT + spare_height * 2 / 3;
    parts.list_width = width / 2;
    parts.info_width = width - parts.list_width;
    parts.rows = height - header_height - 1;
    parts.info_rows = height - 2;
    parts.list = catacurses::newwin(height, parts.list_width, corner);
    parts.info = catacurses::newwin(height, parts.info_width, corner + point(parts.list_width, 0));
    ui.position(corner, point(width, height));
}

auto draw_list(const windows& parts, state& now) -> void {
    const auto& w = parts.list;
    const auto count = static_cast<int>(now.shown.rows.size());
    werase(w);
    draw_frame(w);
    mvwhline(w, point(1, header_height - 1), LINE_OXOX, parts.list_width - 2);
    mvwaddch(w, point(0, header_height - 1), LINE_XXXO);
    mvwaddch(w, point(parts.list_width - 1, header_height - 1), LINE_XOXX);
    auto heading = now.shown.stats.empty() ? now.shown.title : std::string{};
    for (const auto& stat : now.shown.stats) {
        heading += (heading.empty() ? "" : "  ") + stat.label + " " + stat.value;
    }
    trim_and_print(w, point(2, 1), parts.list_width - 3, c_light_gray, heading);

    calcStartPos(now.list_top, now.cursor, parts.rows, count);
    for (auto line = 0; line < std::min(parts.rows, count - now.list_top); ++line) {
        const auto index = now.list_top + line;
        const auto& row = now.shown.rows[index];
        const auto color =
            !row.enabled ? c_dark_gray
            : row.color.empty()
                ? c_light_gray
                : color_from_string(row.color);
        const auto text = row.mark ? row.mark->glyph + " " + row.label : row.label;
        trim_and_print(w, point(1, header_height + line), parts.list_width - 3,
                       index == now.cursor ? hilite(color) : color, text);
    }
    draw_scrollbar(w, now.cursor, parts.rows, count, point(0, header_height));
    wnoutrefresh(w);
}

auto draw_info(const windows& parts, const detail_list::details& facts, state& now) -> void {
    const auto& w = parts.info;
    const auto width = std::max(1, parts.info_width - 3);
    const auto lines = foldstring(facts.text, width);
    now.info_lines = static_cast<int>(lines.size());
    now.info_top = std::clamp(now.info_top, 0, std::max(0, now.info_lines - parts.info_rows));
    werase(w);
    for (auto line = 0; line < std::min(parts.info_rows, now.info_lines - now.info_top); ++line) {
        const auto& text = lines[now.info_top + line];
        const auto at = point(2, 1 + line);
        if (text == "--") {
            mvwhline(w, at, LINE_OXOX, width);
        } else {
            trim_and_print(w, at, width, c_light_gray, text);
        }
    }
    draw_frame(w);
    trim_and_print(
        w, point_east, width, c_light_gray, string_format("<%s> %s", facts.title, facts.subtitle));
    if (now.info_lines > parts.info_rows) {
        scrollbar()
            .offset_x(parts.info_width - 1)
            .offset_y(1)
            .content_size(now.info_lines)
            .viewport_pos(now.info_top)
            .viewport_size(parts.info_rows)
            .apply(w);
    }
    wnoutrefresh(w);
}

auto client_view(const detail_list::options& opts, const state& now) -> ec::screen_view {
    const auto id = [&](const std::string& part) { return opts.kind + ":" + part; };
    auto rows = now.shown.rows;
    const auto focus = rows.empty() ? std::string{} : rows[now.cursor].id;
    // The glyph is for the terminal; a client gets the same fact as a column.
    for (auto& row : rows) { row.mark.reset(); }
    auto parts = ec::children_of(ec::list({
        .id = id("items"),
        .rows = std::move(rows),
        .selection = "single",
        .activate = id("pick"),
    }));
    if (!focus.empty()) {
        auto facts = opts.describe(now.cursor, client_text_width);
        parts.push_back(ec::panel({
            .id = id("info"),
            .title = std::move(facts.title),
            .subtitle = std::move(facts.subtitle),
            .child = ec::
                component{.id = id("text"), .body = ec::text_body{.markup = std::move(facts.text)}},
        }));
    }
    return {
        .title = now.shown.title,
        .root = ec::panel({
            .id = opts.kind,
            .stats = now.shown.stats,
            .child = ec::split({
                .id = id("parts"),
                .relation = "detail",
                .active = id("items"),
                .children = std::move(parts),
            }),
        }),
        .affordances = {ec::invoke_affordance({
            .id = id("pick"),
            .label = _("Select"),
            .args = {.row = ec::row_shape{.component_id = id("items")}},
            .role = "select",
        })},
        .focus_component = id("items"),
        .focus_row = focus,
    };
}

/// The action to run for an input. A client moves the cursor to an entry, and Enter on it picks it.
auto read_action(input_context& ctxt, const detail_list::options& opts, state& now) -> std::string {
    auto action = std::string{ctxt.handle_input()};
    const auto call = ec::invoked(ctxt.get_raw_input());
    if (!call || call->affordance_id != opts.kind + ":pick" || !call->args.row) { return action; }
    const auto found = std::ranges::find(now.shown.rows, *call->args.row, &ec::row::id);
    if (found == now.shown.rows.end()) { return {}; }
    now.cursor = static_cast<int>(std::ranges::distance(now.shown.rows.begin(), found));
    now.info_top = 0;
    return call->activates ? "CONFIRM" : "";
}

} // namespace

auto detail_list::show(const options& opts) -> void {
    auto now = state{.shown = opts.read()};
    if (now.shown.rows.empty()) { return; }
    auto parts = windows{};
    auto ui = ui_adaptor{};
    ui.on_screen_resize([&](ui_adaptor& self) { place_windows(parts, self); });
    ui.mark_resize();

    auto ctxt = input_context(opts.keys);
    ctxt.register_updown();
    ctxt.register_action("PAGE_UP", to_translation("Fast scroll up"));
    ctxt.register_action("PAGE_DOWN", to_translation("Fast scroll down"));
    ctxt.register_action("CONFIRM");
    ctxt.register_action("QUIT");
    ctxt.register_action("HELP_KEYBINDINGS");

    ui.on_redraw([&](const ui_adaptor&) {
        draw_list(parts, now);
        draw_info(parts, opts.describe(now.cursor, std::max(1, parts.info_width - 3)), now);
    });
    const auto screen = ec::screen_scope(
        ctxt, opts.kind,
        {.role = opts.role,
         .view = [&](const ec::boundary_state&) { return client_view(opts, now); }});

    while (true) {
        ui_manager::redraw();
        const auto action = read_action(ctxt, opts, now);
        const auto count = static_cast<int>(now.shown.rows.size());
        if (action == "QUIT") { return; }
        if (action == "UP" || action == "DOWN") {
            now.cursor = (now.cursor + (action == "UP" ? count - 1 : 1)) % count;
            now.info_top = 0;
        } else if (action == "PAGE_UP") {
            now.info_top -= parts.info_rows - 2;
        } else if (action == "PAGE_DOWN") {
            now.info_top += parts.info_rows - 2;
        } else if (action == "CONFIRM") {
            if (opts.pick(now.cursor)) { return; }
            now.shown = opts.read();
            if (now.shown.rows.empty()) { return; }
            now.cursor = std::min(now.cursor, static_cast<int>(now.shown.rows.size()) - 1);
        }
    }
}
