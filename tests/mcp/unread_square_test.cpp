#include "avatar.h"
#include "calendar.h"
#include "cata_utility.h"
#include "catalua.h"
#include "catalua/catalua_impl.h"
#include "catalua_sol.h"
#include "catch/catch.hpp"
#include "client_screen_support.h"
#include "coordinates.h"
#include "debug.h"
#include "engine_client/calculation.h"
#include "engine_client/engine_client_session.h"
#include "engine_client/game_session.h"
#include "fluid_grid.h"
#include "fresh_world.h"
#include "game.h"
#include "game/gamemode.h"
#include "game/save_progress.h"
#include "game_client/client_input.h"
#include "game_client/client_memory.h"
#include "init.h"
#include "input.h"
#include "map/map.h"
#include "map/mapbuffer.h"
#include "map/mapbuffer_registry.h"
#include "map/submap.h"
#include "map/submap_load_manager.h"
#include "map/unread_land.h"
#include "mcp/mcp_engine_server.h"
#include "mcp/mcp_session.h"
#include "messages.h"
#include "overmap/overmap.h"
#include "overmap/overmapbuffer.h"
#include "state_helpers.h"
#include "thread_pool.h"
#include "utils/string_formatter.h"
#include "world.h"
#include "worldfactory.h"

#include <algorithm>
#include <chrono>
#include <future>
#include <map>
#include <optional>
#include <sqlite3.h>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>

namespace {

using namespace client_screen_test;

/// Every row of the saved map.
using rows = std::map<std::string, std::string>;

/// A saved character in a fresh world, with a plumbed tank of 10 L far from the game, on the second
/// of two squares that a pipe joins.
struct far_tank {
    far_tank() {
        // Squares are not stored while mapgen is off.
        disable_mapgen = false;
        g->u.set_save_id("unread_land");
        near = get_avatar().abs_omt_pos() + point_rel_omt(30, 0);
        far = near + point_east;
        auto& overmaps = get_overmapbuffer(dimension_id());
        for (const auto& pos : {near, far}) {
            overmaps.ter_set(pos, oter_id("field"));
            squares().generate_omt(pos, {});
        }
        auto* const sm = squares().lookup_submap_in_memory(project_to<coords::sm>(far));
        REQUIRE(sm != nullptr);
        sm->set_furn(point_sm_ms(3, 3), furn_id("f_standing_tank_plumbed"));
        fluid_grid::load(get_map());
        REQUIRE(fluid_grid::add_grid_connection(near, far));
        REQUIRE(fluid_grid::add_liquid_charges(near, itype_id("water"), 40) == 40);
        save_and_leave();
        REQUIRE(
            sqlite3_open((g->get_active_world()->info->folder_path() + "/map.sqlite3").c_str(),
                         &database)
            == SQLITE_OK);
        CAPTURE(far, near, get_avatar().abs_omt_pos());
        REQUIRE_FALSE(row(far).empty());
    }
    far_tank(const far_tank&) = delete;
    auto operator=(const far_tank&) -> far_tank& = delete;
    ~far_tank() {
        sqlite3_close(database);
        unread_land::new_game();
        // Held out squares of this world must not stay for the next one.
        squares().unload_omt(near);
        squares().unload_omt(far);
        clear_all_state();
        disable_mapgen = mapgen_was_off;
    }

    static auto squares() -> mapbuffer& { return MAPBUFFER_REGISTRY.get(dimension_id()); }

    /// Save, and drop the far squares, so that they have to be read again.
    auto save_and_leave() const -> void {
        REQUIRE(g->save(false));
        squares().unload_omt(near);
        squares().unload_omt(far);
    }

    /// As quickload does. The server answers every later read of `lost` with an error.
    static auto load_last_save(const std::optional<tripoint_abs_omt> lost = std::nullopt) -> void {
        submap_loader.drain_lazy_loads();
        g->get_active_world()->reopen();
        MAPBUFFER_REGISTRY.for_each([](const dimension_id&, mapbuffer& buffer) { buffer.clear(); });
        get_overmapbuffer(dimension_id()).clear();
        g->setup(false);
        if (lost) { lend(*lost); }
        REQUIRE(g->load(save_t::from_save_id("unread_land")));
        fluid_grid::load(get_map());
    }

    /// A square that is lent is not lent again, so a loan that is kept makes its reads fail.
    static auto lend(const tripoint_abs_omt& pos) -> void {
        REQUIRE(g->get_active_world()->borrow_map_omt({}, pos, [](JsonIn& jsin) {
            jsin.skip_value();
        }));
    }

    static auto give_back(const tripoint_abs_omt& pos) -> void {
        g->get_active_world()->give_back_map_omt({}, pos, {});
    }

    auto run(const std::string& sql) const -> void {
        REQUIRE(sqlite3_exec(database, sql.c_str(), nullptr, nullptr, nullptr) == SQLITE_OK);
    }

    static auto row_of(const tripoint_abs_omt& pos) -> std::string {
        return string_format("path LIKE '%%/%d.%d.%d.map'", pos.x(), pos.y(), pos.z());
    }

    auto saved() const -> rows {
        auto result = rows{};
        const auto take = [](void* into, int, char** values, char**) {
            (*static_cast<rows*>(into))[values[0]] = values[1];
            return 0;
        };
        REQUIRE(sqlite3_exec(database, "SELECT path, hex(data) FROM files", take, &result, nullptr)
                == SQLITE_OK);
        return result;
    }

    auto row(const tripoint_abs_omt& pos, const std::string& suffix = "") const -> std::string {
        const auto end = string_format("/%d.%d.%d.map", pos.x(), pos.y(), pos.z()) + suffix;
        for (const auto& [path, data] : saved()) {
            if (path.ends_with(end)) { return data; }
        }
        return {};
    }

    /// The pipes ask for the far square.
    auto water() const -> int { return fluid_grid::liquid_charges_at(near, itype_id("water")); }

    /// A worker reads the far square, as for a square at the edge of what is loaded.
    auto read_on_worker() const -> void {
        get_thread_pool().submit_returning([this] { return squares().preload_omt(far); }).get();
    }

    const bool mapgen_was_off = disable_mapgen;
    format_world place = format_world(save_format::V2_COMPRESSED_SQLITE3);
    tripoint_abs_omt near;
    tripoint_abs_omt far;
    sqlite3* database = nullptr;
};

/// `game::handle_action` and the game mode are private.
struct action_member {
    using type = auto (game::*)() -> bool;
    friend auto native_member(action_member) -> type;
};
struct mode_member {
    using type = std::unique_ptr<special_game> game::*;
    friend auto native_member(mode_member) -> type;
};
template <typename Tag, typename Tag::type Member> struct native_test_member {
    friend auto native_member(Tag /*tag*/) -> typename Tag::type { return Member; }
};
template struct native_test_member<action_member, &game::handle_action>;
template struct native_test_member<mode_member, &game::gamemode>;

/// The player takes `action`, then presses `key` in the menu that opens.
auto take_action(const std::string& action, const int key) -> void {
    auto& mode = g.get()->*native_member(mode_member{});
    if (!mode) { mode = std::make_unique<special_game>(); }
    const auto screen = screen_guard{};
    auto reads = 0;
    game_client::memory::set_input_provider([&](const int /*timeout*/) {
        if (reads++ != 0) { return input_event(key, input_event_t::keyboard); }
        auto command = game_client::input_command{};
        command.action = action;
        return event_of(command);
    });
    const auto reset = on_out_of_scope([] { game_client::memory::set_input_provider({}); });
    (g.get()->*native_member(action_member{}))();
    REQUIRE(reads >= 2);
}

} // namespace

/// A tank that is not there has no room, so the pipes would cut their liquid to what is left.
TEST_CASE("a far tank on an unreadable square keeps its liquid", "[unread][save][fluid]") {
    clear_all_state();
    const auto world = far_tank{};
    far_tank::load_last_save();
    far_tank::lend(world.far);

    capture_debugmsg_during([&] { world.water(); });
    CHECK(unread_land::stands_on());
    const auto before = world.saved();
    CHECK_FALSE(g->save(false));
    CHECK(world.saved() == before);

    far_tank::load_last_save();
    CHECK_FALSE(unread_land::stands_on());
    CHECK(world.water() == 40);
}

/// Travel and a death open a save of their own.
TEST_CASE("nothing is saved after a square fails during a load", "[unread][save]") {
    clear_all_state();
    const auto world = far_tank{};
    const auto home = get_avatar().abs_omt_pos();
    capture_debugmsg_during([&] { far_tank::load_last_save(home); });
    REQUIRE(unread_land::stands_on());

    const auto before = world.saved();
    CHECK_FALSE(g->save(false));
    CHECK_THROWS(g->get_active_world()->start_save_tx());
    capture_debugmsg_during([&] {
        CHECK_FALSE(g->travel_to_dimension(
            dimension_id("unread_other"), world_type_id("default"), std::nullopt,
            player_reality_bubble_origin()));
    });
    CHECK(world.saved() == before);
    // The blank under the player goes with the game that stood on it.
    far_tank::load_last_save();
}

TEST_CASE("a save that is open when a square fails is not committed", "[unread][save]") {
    clear_all_state();
    const auto world = far_tank{};
    far_tank::load_last_save();
    const auto before = world.saved();
    auto* const active = g->get_active_world();

    active->start_save_tx();
    REQUIRE(active->write_map_omt({}, world.near, [](std::ostream& out) { out << "[]"; }));
    far_tank::lend(world.far);
    capture_debugmsg_during([&] { world.water(); });
    CHECK_THROWS(active->commit_save_tx());

    CHECK(world.saved() == before);
}

TEST_CASE("a square that fails once is read again", "[unread][save][thread_pool]") {
    clear_all_state();
    if (get_thread_pool().num_workers() == 0) { return; }
    const auto world = far_tank{};
    far_tank::load_last_save();
    far_tank::lend(world.far);
    capture_debugmsg_during([&] { world.read_on_worker(); });
    CHECK_FALSE(unread_land::stands_on());
    far_tank::give_back(world.far);

    CHECK(world.water() == 40);
    CHECK_FALSE(unread_land::stands_on());
    CHECK(g->save(false));
}

TEST_CASE("a square that nobody stands on stops no save", "[unread][save][thread_pool]") {
    clear_all_state();
    if (get_thread_pool().num_workers() == 0) { return; }
    const auto world = far_tank{};
    far_tank::load_last_save();
    const auto before = world.row(world.far);
    far_tank::lend(world.far);
    capture_debugmsg_during([&] { world.read_on_worker(); });

    CHECK_FALSE(unread_land::stands_on());
    CHECK(g->save(false));
    CHECK(world.row(world.far) == before);
}

/// What exp-server cannot unpack it calls damaged, which is BN's case: new land, and the old row is
/// kept under another name.
TEST_CASE("a square with an unknown compression is damaged, not held out", "[unread][save]") {
    clear_all_state();
    // The table stores text, so a number becomes a name too.
    const auto compression = GENERATE(std::string("'zstd'"), std::string("5"));
    CAPTURE(compression);
    const auto world = far_tank{};
    far_tank::load_last_save();
    const auto old = world.row(world.far);
    world.run(
        "UPDATE files SET compression = " + compression + " WHERE " + far_tank::row_of(world.far));

    const auto said = capture_debugmsg_during([&] {
        far_tank::squares().lookup_submap(project_to<coords::sm>(world.far));
        far_tank::squares().generate_omt(world.far, {});
    });

    CHECK(said.find("unknown compression") != std::string::npos);
    CHECK_FALSE(unread_land::stands_on());
    REQUIRE(g->save(false));
    CHECK(world.row(world.far) != old);
    CHECK(world.row(world.far, ".unreadable") == old);
}

/// A message draws the game, which reads squares, and the read of a square holds its lock. Shown
/// under that lock, what world::parse says would stop the game.
TEST_CASE("a damaged square is told with no lock held", "[unread][save]") {
    clear_all_state();
    const auto world = far_tank{};
    far_tank::load_last_save();
    world.run("UPDATE files SET compression = 'zstd' WHERE " + far_tank::row_of(world.far));

    // Outside the watcher: the future waits for its thread, which waits for the lock.
    auto again = std::future<bool>{};
    auto told = 0;
    auto unlocked = false;
    calculation::watch_messages([&](const std::string&) {
        if (++told > 1) { return; }
        again = std::async(std::launch::async, [&] {
            return far_tank::squares().preload_omt(world.far);
        });
        unlocked = again.wait_for(std::chrono::seconds(10)) == std::future_status::ready;
    });
    const auto said = capture_debugmsg_during([&] { far_tank::squares().preload_omt(world.far); });
    calculation::watch_messages({});

    CHECK(said.find("unknown compression") != std::string::npos);
    CHECK(told == 1);
    CHECK(unlocked);
}

/// The messages are shown by a destructor, so what one of them throws must end neither the game nor
/// the other messages.
TEST_CASE("a held message that throws keeps the others", "[unread]") {
    auto told = 0;
    calculation::watch_messages([&](const std::string&) {
        if (++told == 1) { throw std::runtime_error("no screen"); }
    });
    capture_debugmsg_during([] {
        const auto held = calculation::held_messages{};
        calculation::tell_error("first");
        calculation::tell_error("second");
    });
    calculation::watch_messages({});

    CHECK(told == 2);
}

/// exp-server does not set an overmap aside, as a new one would lose the explored map. The overmap
/// fails to load and is not written, and no square is held out for it.
/// This needs the store that sets aside only a square without a document, so that an overmap row
/// of the wrong type stays an error.
TEST_CASE("an overmap that cannot be read stops no save", "[unread][save]") {
    clear_all_state();
    const auto world = far_tank{};
    const auto far_off = point_abs_om(7, 7);
    get_overmapbuffer(dimension_id()).get(far_off);
    REQUIRE(g->save(false));
    far_tank::load_last_save();
    const auto old = world.saved().at("o.7.7");
    world.run("UPDATE files SET compression = X'00' WHERE path = 'o.7.7'");

    capture_debugmsg_during([&] {
        CHECK(get_overmapbuffer(dimension_id()).get(far_off).failed_to_load());
    });

    CHECK_FALSE(unread_land::stands_on());
    CHECK(g->save(false));
    CHECK(world.saved().at("o.7.7") == old);
}

TEST_CASE("a load hook cannot save beside a blank", "[unread][save][lua]") {
    clear_all_state();
    const auto world = far_tank{};
    const auto home = get_avatar().abs_omt_pos();
    auto& lua = DynamicDataLoader::get_instance().lua->lua;
    auto hooks = sol::table(lua["game"]["hooks"]["on_game_load"]);
    const auto count = hooks.size();
    lua.script(
        "game.add_hook('on_game_load', function() _G.unread_saved = gdebug.save_game() end)");
    const auto before = world.saved();

    capture_debugmsg_during([&] { far_tank::load_last_save(home); });

    CHECK(lua["unread_saved"] == false);
    CHECK(world.saved() == before);
    hooks[count + 1] = sol::lua_nil;
    far_tank::load_last_save();
}

TEST_CASE("the loads are left out without a save", "[unread][save]") {
    clear_all_state();
    auto result = unread_land::way_out::load;
    const auto screen = screen_guard{};
    open_stack([&] { result = unread_land::ask_way_out(false); },
               [](const snapshot_t&, const engine_client::screen_view&) -> input_event {
                   return input_event('q', input_event_t::keyboard);
               });
    CHECK(result == unread_land::way_out::quit);
}

/// A client, a mod and a removed dimension ask for a save too, and none of them shows the menu.
TEST_CASE("a save that is refused says why", "[unread][save][mcp]") {
    clear_all_state();
    const auto world = far_tank{};
    far_tank::load_last_save();
    far_tank::lend(world.far);
    capture_debugmsg_during([&] { world.water(); });
    REQUIRE(unread_land::stands_on());
    const auto running = game_session::running();
    const auto restore = on_out_of_scope([&] { game_session::set_running(running); });
    game_session::set_running(true);
    save_progress::mark_changed();
    const auto told = [] {
        const auto feed = Messages::feed_since({});
        return std::ranges::count(feed, unread_land::why_no_save(), &Messages::feed_entry::text);
    };
    Messages::clear_messages();

    SECTION("bn.save") {
        auto context = input_context{"YESNO"};
        const auto scope = game_client::input_context_scope{context, "YESNO"};
        const auto interaction = game_client::interaction_scope{
            context, [] {
                return game_client::interaction_snapshot{
                    .kind = game_client::interaction_kind::choices,
                    .allow_cancel = true,
                    .choices = {{.id = "choice:yes", .label = "Yes"}},
                };
            }};
        context.register_action("YES");
        game_client::begin_input_boundary();
        auto authority = engine_client::session{};
        REQUIRE(authority.publish_boundary());
        auto server = bn::mcp::engine_server{
            {.submit = [](const auto&) { return true; },
             .has_input = [] { return false; },
             .save = bn::mcp::ask_save},
            {.authority = &authority}};
        auto in = std::istringstream{
            R"({"jsonrpc":"2.0","method":"bn.hello","params":{"versions":["0.3"],)"
            R"("client":{"name":"test","version":"1"}},"id":1})"
            "\n"
            R"({"jsonrpc":"2.0","method":"bn.save","params":{},"id":2})"
            "\n"};
        auto out = std::ostringstream{};
        auto err = std::ostringstream{};
        server.pump_until_input({.in = in, .out = out, .err = err});
        CHECK(out.str().find(R"("id":2,"result":{"saves":false})") != std::string::npos);
    }
    SECTION("the save of the game") { CHECK_FALSE(g->save(false)); }

    CHECK(told() == 1);
}

/// The player asks for a save beside an unread square and picks each entry of the menu.
TEST_CASE("a save that is asked for beside an unread square offers a way out", "[unread][save]") {
    clear_all_state();
    const auto [action, key] = GENERATE(
        table<std::string, int>({{"save", 'l'}, {"save", 'q'}, {"quicksave", 'g'}}));
    CAPTURE(action, key);
    const auto world = far_tank{};
    far_tank::load_last_save();
    far_tank::lend(world.far);
    capture_debugmsg_during([&] { world.water(); });
    REQUIRE(unread_land::stands_on());
    const auto before = world.saved();
    const auto old_quit = g->uquit;
    const auto restore = on_out_of_scope([&] { g->uquit = old_quit; });

    capture_debugmsg_during([&] { take_action(action, key); });

    CHECK(world.saved() == before);
    CHECK(g->uquit == (key == 'q' ? QUIT_NOSAVED : old_quit));
    CHECK(unread_land::stands_on() == (key == 'q' || key == 'g'));
    if (key == 'l') { CHECK(world.water() == 40); }
}
