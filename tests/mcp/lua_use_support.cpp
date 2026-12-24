#include "mcp/lua_use_support.h"

#include "avatar.h"
#include "calendar.h"
#include "catch/catch.hpp"
#include "debug.h"
#include "engine_client/message_feed.h"
#include "game_client/client_memory.h"
#include "input.h"
#include "item.h"
#include "itype.h"
#include "iuse.h"
#include "json.h"
#include "mcp/client_screen_support.h"
#include "messages.h"
#include "state_helpers.h"
#include "type_id.h"

#include <algorithm>
#include <memory>
#include <ranges>
#include <sstream>
#include <utility>

namespace {

auto load_copy(const std::string& id, const std::string& name, const std::string& json)
    -> std::unique_ptr<iuse_actor> {
    // In a list, as in a file of a mod. The text of an object is lost if nothing follows it.
    auto stream = std::istringstream("[" + json + "]");
    auto jsin = JsonIn(stream, "data/mods/some_mod/items.json");
    auto copy = itype_id(id)->get_use(name)->get_actor_ptr()->clone();
    jsin.start_array();
    copy->load(jsin.get_object());
    return copy;
}

} // namespace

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
        const auto key = reads < opts.keys.size() ? static_cast<int>(opts.keys[reads]) : KEY_ESCAPE;
        REQUIRE(++reads < opts.keys.size() + 10);
        return input_event(key, input_event_t::keyboard);
    });
    const auto used = opts.it.type->invoke(opts.who, opts.it, opts.who.bub_pos(), opts.name);
    game_client::memory::set_input_provider({});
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
