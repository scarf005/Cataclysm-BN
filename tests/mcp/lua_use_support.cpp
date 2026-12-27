#include "mcp/lua_use_support.h"

#include "avatar.h"
#include "calendar.h"
#include "catch/catch.hpp"
#include "character.h"
#include "debug.h"
#include "engine_client/engine_client_component.h"
#include "engine_client/message_feed.h"
#include "game_client/client_memory.h"
#include "input.h"
#include "item.h"
#include "itype.h"
#include "iuse.h"
#include "json.h"
#include "mcp/client_screen_support.h"
#include "mcp/lua_use_copy.h"
#include "messages.h"
#include "player.h"
#include "state_helpers.h"
#include "type_id.h"

#include <algorithm>
#include <iterator>
#include <memory>
#include <ranges>
#include <sstream>
#include <utility>
#include <variant>

auto lua_use_test::only_use(const std::string& id) -> const iuse_actor& {
    const auto& actions = itype_id(id)->use_methods;
    REQUIRE(actions.size() == 1);
    const auto* actor = actions.begin()->second.get_actor_ptr();
    REQUIRE(actor);
    return *actor;
}

auto lua_use_test::load_copy(
    const std::string& id, const std::string& name, const std::string& json)
    -> std::unique_ptr<iuse_actor> {
    // In a list, as in a file of a mod. The text of an object is lost if nothing follows it.
    auto stream = std::istringstream("[" + json + "]");
    auto jsin = JsonIn(stream, "data/mods/some_mod/items.json");
    auto copy = itype_id(id)->get_use(name)->get_actor_ptr()->clone();
    jsin.start_array();
    copy->load(jsin.get_object());
    return copy;
}

namespace {

using client_screen_test::snapshot_t;

/// The first entry whose text contains this. With `enabled`, only one that can be chosen.
auto entry_with(const snapshot_t& shown, const std::string& text, const bool enabled)
    -> const game_client::interaction_choice& {
    CAPTURE(text, shown.title, shown.message);
    const auto found = std::ranges::find_if(shown.choices, [&](const auto& choice) {
        return choice.label.contains(text) && (choice.enabled || !enabled);
    });
    REQUIRE(found != shown.choices.end());
    return *found;
}

auto run_option(const std::string& action) -> lua_use_test::answer {
    return [action](const snapshot_t& shown) {
        CAPTURE(action, shown.title, shown.message);
        const auto found =
            std::ranges::find(shown.choices, action, &game_client::interaction_choice::action_id);
        REQUIRE(found != shown.choices.end());
        return client_screen_test::choose(shown, found->id);
    };
}

/// The row of an item in the menu of items that is open.
auto item_row(const engine_client::screen_view& screen, const lua_use_test::listed_item& wanted)
    -> engine_client::row {
    CAPTURE(wanted.id, wanted.category, screen.kind);
    REQUIRE(screen.kind == "inventory");
    REQUIRE(screen.root.has_value());
    const auto* const list = engine_client::find_component(*screen.root, "inventory:items");
    REQUIRE(list != nullptr);
    auto heading = std::string{};
    for (const auto& row : std::get<engine_client::list_body>(list->body).rows) {
        if (row.header) { heading = row.id.substr(0, row.id.find('#')); }
        const auto is_wanted = row.id.substr(0, row.id.find('#')) == "item:" + wanted.id;
        if (is_wanted && (wanted.category.empty() || heading == "category:" + wanted.category)) {
            return row;
        }
    }
    FAIL("the menu does not list the item");
    return {};
}

} // namespace

auto lua_use_test::act(const std::string& id) -> answer {
    return [id](const snapshot_t&) { return client_screen_test::run_action(id); };
}

auto lua_use_test::yes() -> answer { return run_option("YES"); }
auto lua_use_test::no() -> answer { return run_option("NO"); }

auto lua_use_test::pick(const std::string& text) -> answer {
    return [text](const snapshot_t& shown) {
        return client_screen_test::choose(shown, entry_with(shown, text, true).id);
    };
}

auto lua_use_test::see_refused(const std::string& text) -> answer {
    return [text](const snapshot_t& shown) {
        CHECK_FALSE(entry_with(shown, text, false).enabled);
        return client_screen_test::run_action("QUIT");
    };
}

auto lua_use_test::type_in(const std::string& text) -> answer {
    return [text](const snapshot_t& shown) {
        REQUIRE(shown.field);
        return client_screen_test::operate(
            shown,
            {.operation = game_client::interaction_operation::fill,
             .target = shown.field->id,
             .value = text});
    };
}

auto lua_use_test::take(const listed_item& wanted, std::vector<answer> then)
    -> std::vector<answer> {
    const auto focus = [wanted](const snapshot_t&) {
        const auto screen = client_screen_test::top_screen_now();
        return client_screen_test::
            invoke_event(screen, "inventory:select", {.row = item_row(screen, wanted).id});
    };
    const auto confirm = [wanted](const snapshot_t&) {
        const auto screen = client_screen_test::top_screen_now();
        REQUIRE(screen.focus_row == item_row(screen, wanted).id);
        return client_screen_test::run_action("CONFIRM");
    };
    auto answers = std::vector<answer>{focus, confirm};
    std::ranges::move(then, std::back_inserter(answers));
    return answers;
}

auto lua_use_test::see_denied(const listed_item& wanted, const std::string& reason) -> answer {
    return [wanted, reason](const snapshot_t&) {
        const auto row = item_row(client_screen_test::top_screen_now(), wanted);
        CHECK_FALSE(row.enabled);
        CHECK(row.denial == reason);
        return client_screen_test::run_action("QUIT");
    };
}

auto lua_use_test::start_state() -> avatar& {
    clear_all_state();
    Messages::clear_messages();
    return get_avatar();
}

auto lua_use_test::give(Character& who, const std::string& id) -> item& {
    auto det = item::spawn(itype_id(id), calendar::turn, item::default_charges_tag{});
    auto& it = *det;
    who.i_add(std::move(det));
    return it;
}

auto lua_use_test::use(const use_options& opts) -> int {
    const auto screen = client_screen_test::screen_guard{};
    auto reads = std::size_t{0};
    game_client::memory::set_input_provider([&](const int /*timeout*/) {
        REQUIRE(reads < opts.answers.size() + 10);
        const auto next = reads++;
        return next < opts.answers.size()
                 ? opts.answers[next](game_client::current_interaction())
                 : input_event(KEY_ESCAPE, input_event_t::keyboard);
    });
    const auto used = opts.it.type->invoke(opts.who, opts.it, opts.who.bub_pos(), opts.name);
    game_client::memory::set_input_provider({});
    CHECK(reads >= opts.answers.size());
    if (opts.who.is_npc()) { CHECK(reads == 0); }
    return used;
}

auto lua_use_test::said(const std::string& part) -> bool {
    return std::ranges::any_of(Messages::feed_since({}), [&](const auto& entry) {
        return entry.text.contains(part);
    });
}

auto lua_use_test::load_use(const std::string& id, const std::string& name, const std::string& json)
    -> void {
    load_copy(id, name, json);
}

auto lua_use_test::check_use(
    const std::string& id, const std::string& name, const std::string& json) -> std::string {
    const auto copy = load_copy(id, name, json);
    return capture_debugmsg_during([&] { copy->finalize(itype_id(id)); });
}
