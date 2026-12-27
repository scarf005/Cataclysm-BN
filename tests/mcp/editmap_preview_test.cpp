#include "avatar.h"
#include "cata_utility.h"
#include "catalua/catalua_impl.h"
#include "catalua_sol.h"
#include "catch/catch.hpp"
#include "client_screen_support.h"
#include "clzones.h"
#include "coordinates.h"
#include "editmap.h"
#include "engine_client/calculation.h"
#include "game.h"
#include "init.h"
#include "map/map.h"
#include "mapgen/mapgen_async.h"
#include "overmap/overmap.h"
#include "overmap/overmapbuffer.h"
#include "overmap/overmapbuffer_registry.h"
#include "state_helpers.h"
#include "type_id.h"
#include "world.h"

#include <algorithm>
#include <functional>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

namespace {

using namespace client_screen_test;

/// The rows of the preview menu.
constexpr auto regenerate = size_t{0};
constexpr auto apply = size_t{2};
constexpr auto change_overmap = size_t{3};

constexpr auto zone_prefix = "preview ";
const auto placed_extra = string_id<map_extra>("mx_test_path_cost");

/// The map editor on the square of the player. A Lua hook leaves an extra and a numbered zone for
/// each map that the editor makes there, through the calls that mapgen makes.
class previewed_square {
public:
    /// Takes the place of the player, so clear the state first.
    previewed_square() {
        overmaps().delete_extra(omt);
        clear_zones();
        auto hooks = state_.lua.create_table();
        hooks[1] = [this](const sol::table& /*params*/) {
            const auto corner = project_to<coords::ms>(omt);
            push_deferred_autonote({.dim = dim, .omt_pos = omt, .extra_id = placed_extra.str()});
            defer_zone_add(zone_prefix + std::to_string(++made), zone_type_id("NO_AUTO_PICKUP"),
                           your_fac, false, true, corner, corner);
        };
        hooks_["on_mapgen_postprocess"] = hooks;
    }
    previewed_square(const previewed_square&) = delete;
    auto operator=(const previewed_square&) -> previewed_square& = delete;
    ~previewed_square() {
        hooks_["on_mapgen_postprocess"] = previous_;
        overmaps().ter_set(omt, terrain_);
        overmaps().delete_extra(omt);
        clear_zones();
        clear_all_state();
    }

    /// Open the preview of the first terrain in the list, choose `rows` in it, and leave the
    /// editor. The preview is cancelled unless the last row ends it.
    auto preview(const std::vector<size_t>& rows) const -> void {
        using step = std::function<auto(const snapshot_t&)->input_event>;
        const auto escape = [](const snapshot_t&) {
            return input_event(KEY_ESCAPE, input_event_t::keyboard);
        };
        auto steps = std::vector<step>{
            [](const snapshot_t&) { return run_action("EDIT_OVERMAP"); },
            [](const snapshot_t& snapshot) {
                CHECK(snapshot.context == "EDIT_MAPGEN");
                const auto terrain = std::ranges::
                    find_if(snapshot.choices, &game_client::interaction_choice::enabled);
                REQUIRE(terrain != snapshot.choices.end());
                return choose(snapshot, terrain->id);
            }};
        for (const auto row : rows) {
            steps.push_back([row](const snapshot_t& snapshot) {
                CHECK(snapshot.context == "MAPGEN_PREVIEW");
                REQUIRE(row < snapshot.choices.size());
                return choose(snapshot, snapshot.choices[row].id);
            });
        }
        // The message about the changed terrain.
        if (!rows.empty() && rows.back() == change_overmap) { steps.push_back(escape); }
        if (rows.empty() || (rows.back() != apply && rows.back() != change_overmap)) {
            steps.push_back([](const snapshot_t& snapshot) {
                CHECK(snapshot.context == "MAPGEN_PREVIEW");
                return cancel(snapshot);
            });
        }
        steps.push_back([](const snapshot_t& snapshot) {
            CHECK(snapshot.context == "EDIT_MAPGEN");
            return cancel(snapshot);
        });
        steps.push_back([](const snapshot_t&) { return run_action("QUIT"); });

        const auto screen = screen_guard{};
        auto reads = size_t{0};
        open_stack(
            [] {
                auto edit = editmap{};
                edit.edit();
            },
            [&](const snapshot_t& snapshot, const screen_view&) {
                REQUIRE(reads < steps.size());
                return steps[reads++](snapshot);
            });
        CHECK(reads == steps.size());
    }

    auto has_extra() const -> bool { return overmaps().extra(omt) == placed_extra; }
    auto zones() const -> std::vector<std::string> {
        auto names = std::vector<std::string>{};
        for (const auto& zone : zone_manager::get_manager().get_zones()) {
            const auto name = zone.get().get_name();
            if (name.starts_with(zone_prefix)) { names.push_back(name); }
        }
        return names;
    }

    /// How many maps the editor made.
    int made = 0;

private:
    auto overmaps() const -> overmapbuffer& { return get_overmapbuffer(dim); }
    static auto clear_zones() -> void {
        auto& zones = zone_manager::get_manager();
        for (;;) {
            auto all = zones.get_zones();
            const auto found = std::ranges::find_if(all, [](const auto& zone) {
                return zone.get().get_name().starts_with(zone_prefix);
            });
            if (found == all.end()) { return; }
            zones.remove(found->get());
        }
    }

    const dimension_id dim = get_map().get_bound_dimension();
    const tripoint_abs_omt omt = get_avatar().abs_omt_pos();
    const oter_id terrain_ = overmaps().ter(omt);
    cata::lua_state& state_ = *DynamicDataLoader::get_instance().lua;
    sol::table hooks_ = state_.lua["game"]["hooks"].get<sol::table>();
    sol::object previous_ = hooks_["on_mapgen_postprocess"].get<sol::object>();
};

} // namespace

/// A preview in the map editor is no part of the world until it is applied. Leaves the preview in
/// each way. Only the map that was applied may leave its extra and its zone, also when another one
/// was made before it, and nothing may wait for the next map job.
TEST_CASE("only an applied map preview leaves extras and zones", "[editmap][mapgen][extras]") {
    clear_all_state();
    auto square = previewed_square{};
    auto expected = std::vector<std::string>{};

    SECTION("cancelled") {
        square.preview({});
        CHECK(square.made == 1);
    }
    SECTION("only the terrain changed") {
        square.preview({change_overmap});
        CHECK(square.made == 1);
    }
    SECTION("made again and cancelled") {
        square.preview({regenerate});
        CHECK(square.made == 2);
    }
    SECTION("applied") {
        square.preview({apply});
        CHECK(square.made == 1);
        expected = {"preview 1"};
    }
    SECTION("made again and applied") {
        square.preview({regenerate, apply});
        CHECK(square.made == 2);
        expected = {"preview 2"};
    }

    CHECK(square.has_extra() == !expected.empty());
    CHECK(square.zones() == expected);
    publish_deferred_mapgen();
    CHECK(square.has_extra() == !expected.empty());
    CHECK(square.zones() == expected);
}

/// Applying or changing overmap terrain from a mapgen preview must update the overmap store so the
/// world stays saveable when the chosen terrain differs from the original one.
TEST_CASE("applied map preview updates overmap store and saves", "[editmap][overmap_store][save]") {
    clear_all_state();
    const auto row = GENERATE(apply, change_overmap);
    auto square = previewed_square{};
    const auto dim = get_map().get_bound_dimension();
    const auto omt = get_avatar().abs_omt_pos();
    auto& omb = get_overmapbuffer(dim);
    omb.ter_set(omt, oter_id("forest"));
    const auto before = omb.ter(omt);
    square.preview({row});
    const auto chosen = omb.ter(omt);
    REQUIRE(chosen != before);

    const auto om_local = project_remain<coords::om>(omt);
    const auto params = nlohmann::json{
        {"dimension", dim.str()},
        {"overmap", {om_local.quotient.x(), om_local.quotient.y()}},
        {"at", {om_local.remainder_tripoint.x(), om_local.remainder_tripoint.y(),
                om_local.remainder_tripoint.z()}}};
    const auto stored = g->get_active_world()
                            ->request("overmaps.terrain", params)
                            .result.at("id")
                            .get<std::string>();
    CHECK(stored == chosen.id().str());
    CHECK(g->save(false));
}
