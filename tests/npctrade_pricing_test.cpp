#include "avatar.h"
#include "calendar.h"
#include "cata_utility.h"
#include "catch/catch.hpp"
#include "item.h"
#include "map/map.h"
#include "npc.h"
#include "npctrade.h"
#include "player_helpers.h"
#include "state_helpers.h"
#include "vehicle/vehicle.h"

#include <string>
#include <vector>

// https://github.com/cataclysmbn/Cataclysm-BN/issues/6986
TEST_CASE("low_price_materials_not_free", "[npc][trade][pricing]") {
    SECTION("Materials with low per-unit prices should not be traded for free") {
        clear_all_state();

        // Test items that have very low per-unit prices
        auto test_items = std::vector<std::pair<std::string, int>>{
            {"solder_wire", 200},      // 50 cent / 200 = 0.25 cent per unit
            {"material_quicklime", 50} // 10 cent / 50 = 0.2 cent per unit
        };

        for (const auto& [name, amount] : test_items) {
            SECTION("Testing " + name) {
                // Create item with default stack size
                auto test_material = item{name, calendar::turn, amount};

                // Get the price for trade purposes
                auto price = test_material.price(true);

                // The total price should be positive
                CHECK(price > 0);

                // Create item_pricing to test the per-unit pricing logic
                const auto pricing = item_pricing{{&test_material}, price, 1};

                // The per-unit price should not be zero
                CHECK(pricing.price > 0);

                // Verify that even a single unit has a positive price
                item single_unit(name, calendar::turn, 1);
                auto single_price = single_unit.price(true);

                // Even a single unit should have a minimum price of 1 cent
                CHECK(single_price > 0);
            }
        }
    }
}

/// Checks that an item in vehicle cargo next to you and a follower is offered only once (#3024).
/// You and the follower share a faction, so both own the item. The test puts a test glass pane
/// on a one-tile seat vehicle east of you and puts the follower east of the seat. Then it builds
/// the trade lists and expects the pane on your side and not on the follower's side.
TEST_CASE("lists_shared_vehicle_cargo_only_on_your_side", "[npc][trade]") {
    clear_all_state();
    const auto cleanup = on_out_of_scope([]() { clear_all_state(); });
    auto& you = get_avatar();
    auto& here = get_map();
    const auto seat = you.bub_pos() + tripoint_east;
    auto* const veh = here.add_vehicle(vproto_id("test_seat_tile"), seat, 0_degrees, 0, 0);
    REQUIRE(veh != nullptr);
    const auto cargo = veh->part_with_feature(0, "CARGO", false);
    REQUIRE(cargo >= 0);
    auto pane = item::spawn("test_glass_pane", calendar::turn);
    pane->set_owner(you);
    auto* const pane_ptr = &*pane;
    REQUIRE_FALSE(veh->add_item(cargo, std::move(pane)));
    auto& follower = spawn_npc(seat + tripoint_east, "test_talker");
    follower.set_fac(faction_id("your_followers"));
    follower.set_attitude(NPCATT_FOLLOW);

    auto state = npc_trading::trade_state{};
    npc_trading::setup_trade_state(state, 0, follower);
    const auto lists_pane = [&](const std::vector<item_pricing>& list) {
        return std::ranges::count_if(list, [&](const item_pricing& ip) {
            return ip.locs.front() == pane_ptr;
        });
    };
    CHECK(lists_pane(state.yours) == 1);
    CHECK(lists_pane(state.theirs) == 0);
}

/// Checks that you own every item you buy from a stack (#5012).
/// A trader gives each bought item to you. If one of them keeps the trader as owner,
/// the trader later calls it stolen. The test gives a trader 3 test glass panes that the trader
/// owns, buys all 3 and expects you to own each pane.
TEST_CASE("makes_every_bought_item_of_a_stack_yours", "[npc][trade]") {
    clear_all_state();
    const auto cleanup = on_out_of_scope([]() { clear_all_state(); });
    auto& you = get_avatar();
    auto& trader = spawn_npc(you.bub_pos() + tripoint_east, "test_talker");
    auto panes = std::vector<item*>{};
    for (auto i = 0; i < 3; i++) {
        auto pane = item::spawn("test_glass_pane", calendar::turn);
        pane->set_owner(trader);
        panes.push_back(&trader.i_add(std::move(pane)));
    }
    const auto owned_by_you = [&](const item* it) { return it->is_owned_by(you); };
    REQUIRE(std::ranges::none_of(panes, owned_by_you));

    auto stuff = std::vector{item_pricing{panes, 100, 3}};
    stuff.front().selected = true;
    stuff.front().u_has = 3;
    npc_trading::transfer_items(stuff, trader, you, true);

    CHECK(std::ranges::count_if(panes, owned_by_you) == 3);
}
