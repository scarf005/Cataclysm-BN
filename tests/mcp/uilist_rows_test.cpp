#include "catch/catch.hpp"
#include "client_screen_support.h"
#include "input.h"
#include "ui.h"

#include <string>
#include <vector>

using namespace client_screen_test;

namespace {

constexpr auto select_row = "bn:select:list:choices";

/// Notes on which entries its key was pressed.
struct noting_callback: uilist_callback {
    auto follows_cursor() const -> bool override { return true; }
    auto keys() const -> std::vector<uilist_key> override {
        return {{.key = 'k', .name = "Note", .of_entry = true}};
    }
    auto key(const input_context&, const input_event& event, const int entry, uilist*)
        -> bool override {
        if (event.get_first_input() != 'k') { return false; }
        noted.push_back(entry);
        return true;
    }

    std::vector<int> noted;
};

/// An input that names the row itself. The contract refuses a row that is off, so only a client
/// whose list is out of date sends it.
auto late_event(const std::string& target, const std::string& row) -> input_event {
    auto event = press('k');
    event.interaction->target_id = target;
    event.interaction->arguments->row = row;
    return event;
}

} // namespace

/// Two rows have the same name and value, and one is off. A key works on the row the client names,
/// and the client moves the highlight only where the native cursor can go.
TEST_CASE("a list key takes the named one of two equal rows", "[screens][mcp][uilist_rows]") {
    const auto highlights_disabled = GENERATE(false, true);
    CAPTURE(highlights_disabled);
    // A list cannot be made in test mode, which the guard ends.
    const auto guard = screen_guard{};
    auto callback = noting_callback{};
    auto menu = uilist{};
    menu.hilight_disabled = highlights_disabled;
    menu.callback = &callback;
    menu.addentry(7, true, 0, "same");
    menu.addentry(7, true, 0, "same");
    menu.addentry(8, false, 0, "off");
    auto step = 0;
    open_stack([&] { menu.query(); },
               [&](const snapshot_t&, const screen_view& top) {
                   const auto key = key_id('k');
                   switch (step++) {
                       case 0:
                           return invoke_event(top, select_row, {.row = "entry:7#1"});
                       case 1:
                           CHECK(menu.selected == 1);
                           return invoke_event(top, key, {.row = "entry:7"});
                       case 2:
                           CHECK(menu.selected == 0);
                           return invoke_event(top, key, {.row = "entry:7#1"});
                       case 3:
                           return late_event(select_row, "entry:8");
                       case 4:
                           CHECK(menu.selected == (highlights_disabled ? 2 : 1));
                           return late_event(key, "entry:8");
                       default:
                           return invoke_event(top, "bn:choose:list:choices", {.row = "entry:7#1"});
                   }
               });
    CHECK(step == 6);
    CHECK(menu.ret == 7);
    CHECK(menu.selected == 1);
    CHECK(callback.noted == (highlights_disabled ? std::vector{0, 1, 2} : std::vector{0, 1}));
}
