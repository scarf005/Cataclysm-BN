#include "active_tile_data.h"
#include "active_tile_data_def.h"
#include "avatar.h"
#include "cached_options.h"
#include "cata_utility.h"
#include "catch/catch.hpp"
#include "client_screen_support.h"
#include "engine_client/message_feed.h"
#include "game.h"
#include "game/gamemode.h"
#include "iexamine.h"
#include "init.h"
#include "loading_ui.h"
#include "map/map.h"
#include "map_helpers.h"
#include "messages.h"
#include "overmap/overmapbuffer.h"
#include "player_helpers.h"
#include "state_helpers.h"
#include "utils/path_info.h"
#include "world.h"
#include "worldfactory.h"

#include <algorithm>
#include <filesystem>
#include <memory>
#include <string>
#include <system_error>

namespace {

using namespace client_screen_test;
namespace fs = std::filesystem;

/// The end of a game needs a game mode, which is private and which only a played turn makes.
struct mode_member {
    using type = std::unique_ptr<special_game> game::*;
    friend auto native_member(mode_member) -> type;
};
template <typename Tag, typename Tag::type Member> struct native_test_member {
    friend auto native_member(Tag /*tag*/) -> typename Tag::type { return Member; }
};
template struct native_test_member<mode_member, &game::gamemode>;

} // namespace

/// When the world cannot be saved and the player gives up, the character is still alive in the
/// last save, but a memorial was written. A save that is already open makes the save fail here.
TEST_CASE("a death that is not saved gets no memorial", "[save][death]") {
    clear_all_state();
    g->place_player_overmap(tripoint_abs_omt::zero());
    const auto old_memorials = PATH_INFO::memorialdir();
    const auto memorials = fs::absolute(PATH_INFO::user_dir() + "failed_save_test/");
    const auto old_quit = g->uquit;
    const auto cleanup = on_out_of_scope([&] {
        PATH_INFO::set_memorialdir(old_memorials);
        auto error = std::error_code{};
        fs::remove_all(memorials, error);
        // The end of a game unloads the data and clears every map.
        g->uquit = old_quit;
        auto ui = loading_ui(false);
        init::load_world_modfiles(ui, g->get_active_world(), SAVE_ARTIFACTS);
        get_active_overmapbuffer().clear();
        new_avatar();
        g->release_active_load_regions();
        g->m = map(g_mapsize);
        g->load_map(g->m.get_abs_sub());
        clear_all_state();
    });
    fs::create_directories(memorials);
    PATH_INFO::set_memorialdir(memorials.string());
    auto& mode = g.get()->*native_member(mode_member{});
    if (!mode) { mode = std::make_unique<special_game>(); }

    const auto screen = screen_guard{};
    g->get_active_world()->start_save_tx();
    g->uquit = QUIT_DIED;
    auto refused = false;
    open_stack(
        [] { g->cleanup_at_end(); },
        [&](const snapshot_t&, const screen_view& top) -> input_event {
            if (std::ranges::contains(top.affordances, "NO", &engine_client::affordance::id)) {
                refused = true;
                return run_action("NO");
            }
            return input_event(KEY_ESCAPE, input_event_t::keyboard);
        });
    CHECK(refused);
    CHECK(std::ranges::none_of(fs::recursive_directory_iterator(memorials), [](const auto& entry) {
        return entry.path().extension() == ".txt";
    }));
}

/// Stepping through a portal said so before it was known whether the travel works. A save that is
/// open refuses the travel here; the second section goes to a place in the same dimension.
TEST_CASE("a portal tells of the step only after the travel", "[iexamine][dimension]") {
    const auto cleanup = on_out_of_scope([] { clear_all_state(); });
    clear_all_state();
    auto& here = get_map();
    auto& you = get_avatar();
    const auto at = you.bub_pos() + tripoint_rel_ms::east();
    here.furn_set(at, furn_str_id("t_dimensional_portal"));
    auto* const portal = active_tiles::furn_at<portal_tile>(bub_to_abs(at));
    REQUIRE(portal != nullptr);
    portal->linked = true;
    portal->dynamic_special = overmap_special_id();
    portal->target_pos = you.abs_pos() + tripoint_rel_ms(3, 0, 0);
    const auto start = you.abs_pos();
    const auto told = [] {
        return std::ranges::contains(
            Messages::feed_since({}), "You step through the portal.", &Messages::feed_entry::text);
    };
    Messages::clear_messages();

    const auto screen = screen_guard{};
    const auto examine = [&] {
        open_stack([&] { iexamine::portal(you, at); },
                   [](const snapshot_t&, const screen_view&) { return run_action("YES"); });
    };
    SECTION("refused") {
        portal->target_dim_id = dimension_id("pocket_dimension");
        g->get_active_world()->start_save_tx();
        const auto end_save = on_out_of_scope([] { g->get_active_world()->rollback_save_tx(); });
        examine();
        CHECK(you.abs_pos() == start);
        CHECK_FALSE(told());
    }
    SECTION("done") {
        portal->target_dim_id = here.get_bound_dimension();
        examine();
        CHECK(you.abs_pos() == start + tripoint_rel_ms(3, 0, 0));
        CHECK(told());
    }
}
